#include "test_dropped_mesh_tasks.h"
#include "../../engine/voxel_engine.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/voxel_mesher.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_format_gd.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/io/log.h"
#include "../../util/math/box3i.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/mutex.h"
#include "../../util/thread/thread.h"
#include <algorithm>
#include <atomic>
#include <thread>

// Fork patch: blocks in range of a viewer get a mesh, even if one of their tasks was dropped for being too far from
// viewers

namespace zylann::voxel::tests {

namespace {

enum TerrainType { //
	TERRAIN_FIXED_LOD,
	TERRAIN_OCTREE,
	TERRAIN_CLIPBOX
};

const int BLOCK_SIZE = 16;
const Vector3 NEAR_POSITION(15, 15, 15);
const Vector3 AWAY_POSITION(10000, 8, 8);

// Makes nothing, unless a value is set. Counts generated blocks.
class CountingGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		++count;
		if (value != 0) {
			input.voxel_buffer.fill(value, VoxelBuffer::CHANNEL_TYPE);
		}
		return Result();
	}

	int get_used_channels_mask() const override {
		return 1 << VoxelBuffer::CHANNEL_TYPE;
	}

	std::atomic_uint32_t count = { 0 };
	std::atomic_uint32_t value = { 0 };
};

// Makes a triangle if the voxel in the middle or the voxel next to the middle of the +X side is not 0, otherwise an
// empty mesh. Can also make it only if the +X side is a surface, where the voxel in the middle is not 0 but the one
// next to the side is. Can also count all voxels that are not 0, and make the triangle if there are any. Counts meshes.
class CountingMesher : public VoxelMesher {
public:
	CountingMesher() {
		set_padding(1, 1);
	}

	void build(Output &output, const Input &input) override {
		++count;
		const Vector3i center = input.voxels.get_size() / 2;
		const Vector3i neighbor(input.voxels.get_size().x - 1, center.y, center.z);
		const bool is_center_filled = input.voxels.get_voxel(center, VoxelBuffer::CHANNEL_TYPE) != 0;
		const bool is_neighbor_filled = input.voxels.get_voxel(neighbor, VoxelBuffer::CHANNEL_TYPE) != 0;
		bool is_visible = only_surfaces ? (is_center_filled && !is_neighbor_filled)
										: (is_center_filled || (check_neighbor && is_neighbor_filled));
		if (count_filled_voxels) {
			unsigned int filled_count = 0;
			Box3i(Vector3i(), input.voxels.get_size()).for_each_cell([&input, &filled_count](const Vector3i position) {
				filled_count += input.voxels.get_voxel(position, VoxelBuffer::CHANNEL_TYPE) != 0;
			});
			filled_voxel_count += filled_count;
			is_visible = filled_count > 0;
		}
		if (is_visible) {
			PackedVector3Array vertices;
			vertices.push_back(Vector3(0, 0, 0));
			vertices.push_back(Vector3(1, 0, 0));
			vertices.push_back(Vector3(0, 1, 0));
			PackedInt32Array indices;
			indices.push_back(0);
			indices.push_back(1);
			indices.push_back(2);
			Output::Surface surface;
			surface.arrays.resize(Mesh::ARRAY_MAX);
			surface.arrays[Mesh::ARRAY_VERTEX] = vertices;
			surface.arrays[Mesh::ARRAY_INDEX] = indices;
			output.surfaces.push_back(surface);
		}
	}

	int get_used_channels_mask() const override {
		return 1 << VoxelBuffer::CHANNEL_TYPE;
	}

	std::atomic_uint32_t count = { 0 };
	std::atomic_bool check_neighbor = { false };
	std::atomic_bool only_surfaces = { false };
	std::atomic_bool count_filled_voxels = { false };
	std::atomic_uint64_t filled_voxel_count = { 0 };
};

class DroppedMeshTester;

// Remembers which blocks of voxels were loaded in one of the LODs, and if any of them was loaded again
class CountingStream : public VoxelStreamMemory {
public:
	void load_voxel_block(VoxelQueryData &query_data) override {
		if (query_data.lod_index == counted_lod_index) {
			MutexLock mlock(_mutex);
			if (!_loaded_positions.insert(query_data.position_in_blocks).second) {
				loaded_again = true;
			}
		}
		VoxelStreamMemory::load_voxel_block(query_data);
	}

	uint8_t counted_lod_index = 0;
	std::atomic_bool loaded_again = { false };

private:
	StdUnorderedSet<Vector3i> _loaded_positions;
	Mutex _mutex;
};

// Runs queued tasks when the terrain checks if it can use the stream after it removed all blocks, which it does while
// it restarts
class InterruptingStream : public VoxelStreamMemory {
public:
	bool is_runnable() const override {
		if (std::this_thread::get_id() == _main_thread && tester_to_run != nullptr) {
			run_tasks_after_reset();
		}
		return VoxelStreamMemory::is_runnable();
	}

	// Set to run all queued tasks once
	mutable DroppedMeshTester *tester_to_run = nullptr;

private:
	void run_tasks_after_reset() const;

	const std::thread::id _main_thread = std::this_thread::get_id();
};

// Supports the cases that matter when blocks are loaded while some are not saved
class FullLoadStream : public VoxelStreamMemory {
public:
	void save_voxel_block(VoxelQueryData &query_data) override {
		if (fail_saves) {
			query_data.result = RESULT_ERROR;
			return;
		}
		VoxelStreamMemory::save_voxel_block(query_data);
	}

	void load_voxel_block(VoxelQueryData &query_data) override {
		if (load_old_blocks) {
			old_content->load_voxel_block(query_data);
		} else {
			VoxelStreamMemory::load_voxel_block(query_data);
		}
	}

	void load_all_blocks(FullLoadingResult &result) override {
		if (old_content.is_valid()) {
			old_content->load_all_blocks(result);
		} else {
			VoxelStreamMemory::load_all_blocks(result);
		}
	}

	std::atomic_bool fail_saves = { false };
	// If set, all blocks are loaded from it. This gives the result of a load that runs before pending saves, without
	// depending on the order in which threads pick tasks.
	Ref<VoxelStreamMemory> old_content;
	// Also uses `old_content` to load single blocks. Only change it when no block is loading.
	std::atomic_bool load_old_blocks = { false };
};

// Occupies a thread until it is released
class BlockerTask : public IThreadedTask {
public:
	struct State {
		std::atomic_uint32_t started_count = { 0 };
		std::atomic_bool released = { false };
	};

	BlockerTask(std::shared_ptr<State> state) : _state(state) {}

	void run(ThreadedTaskContext &ctx) override {
		++_state->started_count;
		while (!_state->released) {
			Thread::sleep_usec(500);
		}
	}

private:
	std::shared_ptr<State> _state;
};

// Terrain and viewer added in the same frame, while threads are busy
class DroppedMeshTester {
public:
	DroppedMeshTester(
			SceneTree &tree,
			const TerrainType type,
			const Box3i bounds_in_blocks,
			const unsigned int view_distance,
			const Vector3 viewer_position,
			// Only for `VoxelLodTerrain`
			const unsigned int lod_count = 1,
			const Ref<VoxelStream> stream = Ref<VoxelStream>()
	) :
			_bounds_in_blocks(bounds_in_blocks) {
		generator = Ref<CountingGenerator>(memnew(CountingGenerator));
		mesher = Ref<CountingMesher>(memnew(CountingMesher));

		VoxelEngine &engine = VoxelEngine::get_singleton();
		// Tasks know that there is no viewer
		engine.sync_viewers_task_priority_data();
		block_threads();

		const Box3i bounds(bounds_in_blocks.position * BLOCK_SIZE, bounds_in_blocks.size * BLOCK_SIZE);
		if (type == TERRAIN_FIXED_LOD) {
			VoxelTerrain *terrain = memnew(VoxelTerrain);
			terrain->set_bounds(bounds);
			_terrain = terrain;
		} else {
			_lod_terrain = memnew(VoxelLodTerrain);
			_lod_terrain->set_streaming_system(
					type == TERRAIN_OCTREE ? VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE
										   : VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX
			);
			_lod_terrain->set_lod_count(lod_count);
			_lod_terrain->set_view_distance(view_distance);
			// So requests are sent before `process` returns
			_lod_terrain->set_threaded_update_enabled(false);
			_lod_terrain->set_voxel_bounds(bounds);
			_terrain = _lod_terrain;
		}
		_terrain->set_stream(stream);
		_terrain->set_generator(generator);
		_terrain->set_mesher(mesher);
		tree.get_root()->add_child(_terrain);

		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ view_distance, view_distance });
		engine.set_viewer_requires_visuals(_viewer_id, true);
		engine.set_viewer_position(_viewer_id, viewer_position);
	}

	void destroy_terrain() {
		if (_terrain != nullptr) {
			_terrain->get_parent()->remove_child(_terrain);
			memdelete(_terrain);
			_terrain = nullptr;
			_lod_terrain = nullptr;
		}
	}

	~DroppedMeshTester() {
		release_threads();
		wait_until_idle();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		if (_has_second_viewer) {
			remove_second_viewer();
		}
		destroy_terrain();
	}

	void process_terrain() {
		if (_terrain == nullptr) {
			return;
		}
		_terrain->notification(Node::NOTIFICATION_PROCESS);
	}

	void process() {
		process_terrain();
		VoxelEngine::get_singleton().process();
	}

	void set_viewer_position(const Vector3 position) {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, position);
	}

	// Without meshes, the viewer still loads voxels
	void set_viewer_requires_meshes(const bool enabled) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		engine.set_viewer_requires_visuals(_viewer_id, enabled);
		engine.set_viewer_requires_collisions(_viewer_id, enabled);
	}

	void add_second_viewer(const Vector3 position, const unsigned int view_distance) {
		ZN_TEST_ASSERT(!_has_second_viewer);
		VoxelEngine &engine = VoxelEngine::get_singleton();
		_second_viewer_id = engine.add_viewer();
		_has_second_viewer = true;
		engine.set_viewer_distances(_second_viewer_id, VoxelEngine::Viewer::Distances{ view_distance, view_distance });
		engine.set_viewer_requires_visuals(_second_viewer_id, true);
		engine.set_viewer_position(_second_viewer_id, position);
	}

	void set_second_viewer_position(const Vector3 position) {
		ZN_TEST_ASSERT(_has_second_viewer);
		VoxelEngine::get_singleton().set_viewer_position(_second_viewer_id, position);
	}

	void remove_second_viewer() {
		ZN_TEST_ASSERT(_has_second_viewer);
		VoxelEngine::get_singleton().remove_viewer(_second_viewer_id);
		_has_second_viewer = false;
	}

	void remesh_all_blocks() {
		_terrain->remesh_all_blocks();
	}

	void change_mesher() {
		mesher = Ref<CountingMesher>(memnew(CountingMesher));
		_terrain->set_mesher(mesher);
	}

	// Also removes all blocks
	void change_generator() {
		generator = Ref<CountingGenerator>(memnew(CountingGenerator));
		_terrain->set_generator(generator);
	}

	// These also remove all blocks

	void restart_stream() {
		_terrain->restart_stream();
	}

	// Changes a channel that is not used, because blocks of different formats can't be meshed together
	void change_format() {
		Ref<zylann::voxel::godot::VoxelFormat> format;
		format.instantiate();
		format->set_channel_depth(
				zylann::voxel::godot::VoxelBuffer::CHANNEL_DATA7, zylann::voxel::godot::VoxelBuffer::DEPTH_16_BIT
		);
		_terrain->set_format(format);
	}

	void set_stream(const Ref<VoxelStream> stream) {
		_terrain->set_stream(stream);
	}

	void remove_generator() {
		_terrain->set_generator(Ref<VoxelGenerator>());
	}

	// Only for `VoxelTerrain`. Fills blocks that are not loaded, like multiplayer clients do when they receive them.
	void set_missing_blocks(const uint64_t value) {
		VoxelTerrain *terrain = Object::cast_to<VoxelTerrain>(_terrain);
		ZN_TEST_ASSERT(terrain != nullptr);
		_bounds_in_blocks.for_each_cell([this, terrain, value](const Vector3i position) {
			if (get_data().has_block(position, 0)) {
				return;
			}
			std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels->create(Vector3iUtil::create(BLOCK_SIZE));
			voxels->fill(value, VoxelBuffer::CHANNEL_TYPE);
			ZN_TEST_ASSERT(terrain->try_set_block_data(position, voxels));
		});
	}

	// Only for `VoxelLodTerrain`
	void set_threaded_update_enabled(const bool enabled) {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->set_threaded_update_enabled(enabled);
	}

	// Only for `VoxelLodTerrain`
	bool has_update_task() const {
		ZN_TEST_ASSERT_V(_lod_terrain != nullptr, false);
		return _lod_terrain->has_update_task();
	}

	VoxelLodTerrain &get_lod_terrain() {
		return *_lod_terrain;
	}

	// Only for `VoxelLodTerrain`
	void change_streaming_system() {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->set_streaming_system(
				_lod_terrain->get_streaming_system() == VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX
						? VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE
						: VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX
		);
	}

	// Only for `VoxelLodTerrain`. Affects a single block per LOD.
	void edit_block(const Vector3i position) {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		const Vector3i center = position * BLOCK_SIZE + Vector3iUtil::create(BLOCK_SIZE / 2);
		_lod_terrain->post_edit_area(Box3i(center, Vector3i(1, 1, 1)), true);
	}

	// Only for `VoxelLodTerrain`. Updates meshes of all blocks, as if a modifier changed.
	void update_generated_area() {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->post_edit_modifiers(
				Box3i(_bounds_in_blocks.position * BLOCK_SIZE, _bounds_in_blocks.size * BLOCK_SIZE)
		);
	}

	unsigned int get_block_count() const {
		return Vector3iUtil::get_volume_u64(_bounds_in_blocks.size);
	}

	bool is_meshed(const int lod_index = 0) const {
		const AABB aabb(_bounds_in_blocks.position * BLOCK_SIZE, _bounds_in_blocks.size * BLOCK_SIZE);
		if (_lod_terrain != nullptr) {
			return _lod_terrain->call("is_area_meshed", aabb, lod_index);
		}
		return _terrain->call("is_area_meshed", aabb);
	}

	// Gets positions of blocks that have a mesh that is not empty
	StdVector<Vector3i> get_visible_blocks(const int lod_index) const {
		StdVector<Vector3i> positions;
		if (_lod_terrain == nullptr) {
			Object::cast_to<VoxelTerrain>(_terrain)->get_meshed_block_positions(positions);
			return positions;
		}
		_lod_terrain->get_meshed_block_positions_at_lod(lod_index, positions);
		return positions;
	}

	// Only for `VoxelLodTerrain`
	void set_lod_distance(const float distance) {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->set_lod_distance(distance);
	}

	void set_bounds(const Box3i bounds_in_blocks) {
		_bounds_in_blocks = bounds_in_blocks;
		const Box3i bounds(bounds_in_blocks.position * BLOCK_SIZE, bounds_in_blocks.size * BLOCK_SIZE);
		if (_lod_terrain != nullptr) {
			_lod_terrain->set_voxel_bounds(bounds);
		} else {
			Object::cast_to<VoxelTerrain>(_terrain)->set_bounds(bounds);
		}
	}

	// Only for `VoxelLodTerrain`. The terrain can round its bounds differently.
	void set_lod_count(const unsigned int lod_count) {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->set_lod_count(lod_count);
		_bounds_in_blocks = _lod_terrain->get_voxel_bounds().downscaled(BLOCK_SIZE);
	}

	// `VoxelLodTerrain` can round its bounds differently
	void set_mesh_block_size(const unsigned int mesh_block_size) {
		if (_lod_terrain == nullptr) {
			Object::cast_to<VoxelTerrain>(_terrain)->set_mesh_block_size(mesh_block_size);
			return;
		}
		_lod_terrain->set_mesh_block_size(mesh_block_size);
		_bounds_in_blocks = _lod_terrain->get_voxel_bounds().downscaled(BLOCK_SIZE);
	}

	// Only for `VoxelLodTerrain`
	void set_full_load_mode_enabled(const bool enabled) {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->set_full_load_mode_enabled(enabled);
	}

	// The block must be loaded
	void edit_voxel(const Vector3i position, const uint64_t value) {
		ZN_TEST_ASSERT(_terrain->get_storage().try_set_voxel(value, position, VoxelBuffer::CHANNEL_TYPE));
		const Box3i box(position, Vector3i(1, 1, 1));
		if (_lod_terrain != nullptr) {
			_lod_terrain->post_edit_area(box, true);
		} else {
			Object::cast_to<VoxelTerrain>(_terrain)->post_edit_area(box, true);
		}
	}

	// Only for `VoxelTerrain`
	void set_light_enabled(const bool enabled) {
		ZN_TEST_ASSERT(_lod_terrain == nullptr);
		Object::cast_to<VoxelTerrain>(_terrain)->set_light_enabled(enabled);
	}

	// Only for `VoxelLodTerrain`
	void set_loading_test_hook(const VoxelLodTerrainUpdateData::LoadingTestHook hook) {
		ZN_TEST_ASSERT(_lod_terrain != nullptr);
		_lod_terrain->set_loading_test_hook(hook);
	}

	uint64_t get_voxel(const Vector3i position) const {
		return get_data().get_voxel(position, VoxelBuffer::CHANNEL_TYPE, VoxelSingleValue()).i;
	}

	// Gets a voxel of a LOD from a position in LOD 0. Returns 0 if it is not loaded.
	uint64_t get_voxel_at_lod(const Vector3i position, const unsigned int lod_index) const {
		const Vector3i lod_position = position >> lod_index;
		const Vector3i block_position = math::floordiv(lod_position, BLOCK_SIZE);
		uint64_t value = 0;
		get_data().for_each_block_at_lod_r(
				[&value, lod_position, block_position](const Vector3i bpos, const VoxelDataBlock &block) {
					if (bpos == block_position && block.has_voxels()) {
						value = block.get_voxels_const().get_voxel(
								lod_position - block_position * BLOCK_SIZE, VoxelBuffer::CHANNEL_TYPE
						);
					}
				},
				lod_index
		);
		return value;
	}

	void save_modified_blocks() {
		_terrain->call("save_modified_blocks");
	}

	Box3i get_bounds_in_blocks() const {
		return _bounds_in_blocks;
	}

	const VoxelData &get_data() const {
		return _terrain->get_storage();
	}

	// For bounds that are a multiple of the size of blocks of the last LOD
	unsigned int get_block_count_in_lods(const unsigned int lod_count) const {
		unsigned int count = 0;
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			count += get_block_count() >> (3 * lod_index);
		}
		return count;
	}

	// Tells if the voxels of all blocks inside the bounds are loaded, and none outside
	bool are_only_bounds_loaded(const unsigned int lod_count) const {
		const VoxelData &data = get_data();
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			if (!data.has_all_blocks_in_area_unbound(_bounds_in_blocks.downscaled(1 << lod_index), lod_index)) {
				return false;
			}
		}
		return data.get_block_count() == get_block_count_in_lods(lod_count);
	}

	// Tells if the voxels of a block are loaded anywhere in an area
	bool has_loaded_blocks(const Box3i area_in_blocks, const unsigned int lod_index) const {
		const VoxelData &data = get_data();
		bool found = false;
		area_in_blocks.for_each_cell([&data, lod_index, &found](const Vector3i position) {
			found = found || data.has_block(position, lod_index);
		});
		return found;
	}

	void block_threads() {
		ZN_TEST_ASSERT(_blocker == nullptr);
		_blocker = make_shared_instance<BlockerTask::State>();
		const unsigned int count = VoxelEngine::get_singleton().get_thread_count();
		StdVector<IThreadedTask *> tasks;
		for (unsigned int i = 0; i < count; ++i) {
			tasks.push_back(ZN_NEW(BlockerTask(_blocker)));
		}
		VoxelEngine::get_singleton().push_async_tasks(to_span(tasks));
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && _blocker->started_count < count; ++i) {
			if (i % 100 == 99) {
				// Wake up threads again, in case one is still sleeping
				std::shared_ptr<BlockerTask::State> state = make_shared_instance<BlockerTask::State>();
				state->released = true;
				VoxelEngine::get_singleton().push_async_task(ZN_NEW(BlockerTask(state)));
			}
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(_blocker->started_count == count);
	}

	void release_threads() {
		if (_blocker != nullptr) {
			_blocker->released = true;
			_blocker = nullptr;
		}
	}

	// Runs or drops all tasks, depending on where they think viewers are. Results are not applied.
	void run_tasks() {
		// Threads look for tasks to drop at most every 200 ms. Waiting longer than that makes sure they do it.
		Thread::sleep_usec(300'000);
		release_threads();
		const auto is_done = []() {
			const VoxelEngine::Stats::ThreadPoolStats stats = VoxelEngine::get_singleton().get_stats().general;
			return stats.tasks == 0 && stats.active_threads == 0;
		};
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !is_done(); ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(is_done());
	}

	static bool is_idle() {
		const VoxelEngine::Stats stats = VoxelEngine::get_singleton().get_stats();
		return stats.meshing_tasks == 0 && stats.streaming_tasks == 0 && stats.generation_tasks == 0 &&
				stats.main_thread_tasks == 0;
	}

	// Until nothing is requested for several updates
	void wait_until_idle() {
		unsigned int idle_updates = 0;
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && idle_updates < 10; ++i) {
			process();
			if (is_idle()) {
				++idle_updates;
			} else {
				idle_updates = 0;
				Thread::sleep_usec(1000);
			}
		}
		ZN_TEST_ASSERT(idle_updates == 10);
	}

	Ref<CountingGenerator> generator;
	Ref<CountingMesher> mesher;

private:
	static constexpr unsigned int MAX_WAIT_MSEC = 10'000;

	VoxelNode *_terrain = nullptr;
	// Null if it is a `VoxelTerrain`
	VoxelLodTerrain *_lod_terrain = nullptr;
	Box3i _bounds_in_blocks;
	ViewerID _viewer_id;
	ViewerID _second_viewer_id;
	bool _has_second_viewer = false;
	std::shared_ptr<BlockerTask::State> _blocker;
};

const Box3i BOUNDS_IN_BLOCKS(Vector3i(), Vector3iUtil::create(4));
const unsigned int VIEW_DISTANCE = 128;
// See `FAR_VIEW_DISTANCE`
const Vector3 PARENT_LOD_POSITION(440, 8, 8);

void InterruptingStream::run_tasks_after_reset() const {
	DroppedMeshTester &tester = *tester_to_run;
	// Otherwise the main thread can be running the update itself
	if (tester.get_data().get_block_count() == 0) {
		tester_to_run = nullptr;
		tester.run_tasks();
	}
}

// Returns null if there is no scene tree. It is the case in module builds, which run tests before the main loop exists.
SceneTree *get_scene_tree() {
#if defined(ZN_GODOT)
	SceneTree *tree = Object::cast_to<SceneTree>(OS::get_singleton()->get_main_loop());
#elif defined(ZN_GODOT_EXTENSION)
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
#endif
	if (tree == nullptr) {
		ZN_PRINT_VERBOSE("Skipping test because it needs a scene tree");
	}
	return tree;
}

void test_viewer_in_first_frame(SceneTree &tree, const TerrainType type) {
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION);
	// `VoxelLodTerrain` only requests meshes in its second update
	tester.process_terrain();
	tester.process_terrain();
	// The engine was not processed since the viewer was added
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
}

void test_viewer_comes_back(SceneTree &tree, const TerrainType type) {
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	const unsigned int mesh_count = tester.mesher->count;

	tester.block_threads();
	tester.remesh_all_blocks();
	tester.process_terrain();
	// Tasks see the viewer move, but the terrain does not
	tester.set_viewer_position(AWAY_POSITION);
	VoxelEngine::get_singleton().sync_viewers_task_priority_data();
	tester.run_tasks();

	tester.set_viewer_position(NEAR_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	// Each block was updated, once
	ZN_TEST_ASSERT(tester.mesher->count == mesh_count + tester.get_block_count());
}

void test_reload(SceneTree &tree, const TerrainType type) {
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION);

	// Leave while waiting for the first voxels, then for the first meshes
	for (unsigned int update_count = 1; update_count <= 2; ++update_count) {
		if (update_count > 1) {
			tester.block_threads();
			tester.set_viewer_position(NEAR_POSITION);
		}
		for (unsigned int i = 0; i < update_count; ++i) {
			tester.process();
		}
		tester.set_viewer_position(AWAY_POSITION);
		tester.process();
		tester.run_tasks();
		// Nothing is requested while the viewer is away
		tester.wait_until_idle();
		ZN_TEST_ASSERT(!tester.is_meshed());
	}

	tester.set_viewer_position(NEAR_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
}

void test_mesher_change(SceneTree &tree, const TerrainType type, const unsigned int lod_count) {
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, 512, NEAR_POSITION, lod_count);
	const unsigned int lod0_block_count = tester.get_block_count();
	const Vector3i edited_block(1, 1, 1);

	// Change it while waiting for the first meshes, so blocks are not visible yet
	tester.process_terrain();
	tester.process_terrain();
	ZN_TEST_ASSERT(VoxelEngine::get_singleton().get_stats().meshing_tasks >= int(lod0_block_count));
	Ref<CountingMesher> old_mesher = tester.mesher;
	tester.change_mesher();
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(old_mesher->count == 0);
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		ZN_TEST_ASSERT(tester.is_meshed(lod_index));
	}

	unsigned int mesh_count = tester.mesher->count;
	tester.edit_block(edited_block);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	ZN_TEST_ASSERT(tester.mesher->count == mesh_count + 1);

	// Change it while visible blocks are updated
	tester.block_threads();
	tester.remesh_all_blocks();
	tester.process_terrain();
	old_mesher = tester.mesher;
	mesh_count = old_mesher->count;
	tester.change_mesher();
	// Before the new requests are sent
	tester.edit_block(edited_block);
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(old_mesher->count == mesh_count);
	ZN_TEST_ASSERT(tester.is_meshed());
	// Each visible block was updated, once
	ZN_TEST_ASSERT(tester.mesher->count == lod0_block_count);

	tester.edit_block(edited_block);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	ZN_TEST_ASSERT(tester.mesher->count == lod0_block_count + 1);
}

// Voxels are updated while blocks wait for their first mesh, then the mesher changes. These blocks are not active yet.
void test_mesher_change_after_update(SceneTree &tree, const TerrainType type, const unsigned int lod_count) {
	for (const bool update_all : { false, true }) {
		DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, 512, NEAR_POSITION, lod_count);
		tester.process_terrain();
		tester.process_terrain();
		ZN_TEST_ASSERT(VoxelEngine::get_singleton().get_stats().meshing_tasks >= int(tester.get_block_count()));
		if (update_all) {
			tester.remesh_all_blocks();
		} else {
			tester.edit_block(Vector3i(1, 1, 1));
		}
		tester.process_terrain();

		Ref<CountingMesher> old_mesher = tester.mesher;
		tester.change_mesher();
		tester.run_tasks();
		tester.wait_until_idle();
		ZN_TEST_ASSERT(old_mesher->count == 0);
		unsigned int block_count = 0;
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			ZN_TEST_ASSERT(tester.is_meshed(lod_index));
			block_count += tester.get_block_count() >> (3 * lod_index);
		}
		// Once each
		ZN_TEST_ASSERT(tester.mesher->count == block_count);
	}
}

} // namespace

void test_dropped_mesh_tasks_viewer_in_first_frame_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_in_first_frame(*tree, TERRAIN_FIXED_LOD);
	}
}

void test_dropped_mesh_tasks_viewer_in_first_frame_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_in_first_frame(*tree, TERRAIN_OCTREE);
	}
}

void test_dropped_mesh_tasks_viewer_in_first_frame_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_in_first_frame(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_viewer_comes_back_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_comes_back(*tree, TERRAIN_FIXED_LOD);
	}
}

void test_dropped_mesh_tasks_viewer_comes_back_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_comes_back(*tree, TERRAIN_OCTREE);
	}
}

void test_dropped_mesh_tasks_viewer_comes_back_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_comes_back(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_reload() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	test_reload(*tree, TERRAIN_FIXED_LOD);
	test_reload(*tree, TERRAIN_OCTREE);
	test_reload(*tree, TERRAIN_CLIPBOX);
}

// Changing the mesher drops the tasks of the previous one
void test_dropped_mesh_tasks_mesher_change_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesher_change(*tree, TERRAIN_OCTREE, 1);
	}
}

void test_dropped_mesh_tasks_mesher_change_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesher_change(*tree, TERRAIN_CLIPBOX, 1);
	}
}

// With 2 LODs, blocks of LOD 0 are not active until all of them have a mesh
void test_dropped_mesh_tasks_mesher_change_clipbox_lods() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesher_change(*tree, TERRAIN_CLIPBOX, 2);
	}
}

void test_dropped_mesh_tasks_mesher_change_after_update_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesher_change_after_update(*tree, TERRAIN_OCTREE, 1);
	}
}

void test_dropped_mesh_tasks_mesher_change_after_update_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesher_change_after_update(*tree, TERRAIN_CLIPBOX, 1);
	}
}

void test_dropped_mesh_tasks_mesher_change_after_update_clipbox_lods() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesher_change_after_update(*tree, TERRAIN_CLIPBOX, 2);
	}
}

// With clipbox streaming, blocks whose voxels are not loaded yet must keep waiting for them when the mesher changes
void test_dropped_mesh_tasks_mesher_change_before_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	// Blocks load in threads if there is a stream
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	DroppedMeshTester tester(*tree, TERRAIN_CLIPBOX, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION, 1, stream);
	tester.process_terrain();
	tester.remesh_all_blocks();
	tester.change_mesher();
	tester.process_terrain();
	ZN_TEST_ASSERT(VoxelEngine::get_singleton().get_stats().meshing_tasks == 0);
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	ZN_TEST_ASSERT(tester.mesher->count == tester.get_block_count());
}

// Changing the generator removes all blocks, so those that waited for a mesh must be forgotten. If that goes wrong,
// errors are printed, which makes the test run fail.
void test_dropped_mesh_tasks_generator_change() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		DroppedMeshTester tester(*tree, type, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION);
		tester.process_terrain();
		tester.process_terrain();
		tester.change_generator();
		tester.run_tasks();
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.is_meshed());
	}
}

// With a small view distance, corners of the loaded area are further than the distance where tasks used to be dropped
void test_dropped_mesh_tasks_small_view_distance() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	// Meshes in a radius of 2 blocks, and voxels around them
	const Box3i bounds_in_blocks(Vector3iUtil::create(-3), Vector3iUtil::create(6));
	DroppedMeshTester tester(*tree, TERRAIN_FIXED_LOD, bounds_in_blocks, 32, NEAR_POSITION);
	tester.process_terrain();
	tester.run_tasks();
	ZN_TEST_ASSERT(tester.generator->count == tester.get_block_count());
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.generator->count == tester.get_block_count());
	ZN_TEST_ASSERT(tester.mesher->count == 4 * 4 * 4);
}

namespace {

const unsigned int BOUNDS_LOD_COUNT = 3;
const unsigned int BOUNDS_VIEW_DISTANCE = 512;
// Enough to load all LODs in the whole bounds of these tests
const float BOUNDS_LOD_DISTANCE = 128.f;

Vector3 get_center(const Box3i box_in_blocks) {
	return Vector3((box_in_blocks.position * 2 + box_in_blocks.size) * BLOCK_SIZE / 2);
}

const Box3i BOUNDS_AROUND_ORIGIN(Vector3iUtil::create(-4), Vector3iUtil::create(8));
// The box of LOD 1 partly overlaps the box of LOD 0, if both are in blocks of their LOD
const Box3i BOUNDS_ABOVE_ORIGIN(Vector3i(-4, 4, -4), Vector3i(8, 12, 8));
// Boxes of different LODs don't overlap
const Box3i BOUNDS_FAR_FROM_ORIGIN(Vector3i(100, 200, -108), Vector3i(8, 8, 8));

void test_bounds(SceneTree &tree, const TerrainType type, const Box3i bounds) {
	// Saved voxels in the lowest corner of LOD 1
	const Vector3i saved_block = bounds.position >> 1;
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(BLOCK_SIZE));
	voxels.fill(1, VoxelBuffer::CHANNEL_TYPE);
	VoxelStream::VoxelQueryData query{ voxels, saved_block, 1, VoxelStream::RESULT_ERROR };
	stream->save_voxel_block(query);

	const Vector3 viewer_position = get_center(bounds);
	DroppedMeshTester tester(tree, type, bounds, BOUNDS_VIEW_DISTANCE, viewer_position, BOUNDS_LOD_COUNT, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.release_threads();

	for (unsigned int visit = 0; visit < 2; ++visit) {
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.are_only_bounds_loaded(BOUNDS_LOD_COUNT));
		for (unsigned int lod_index = 0; lod_index < BOUNDS_LOD_COUNT; ++lod_index) {
			ZN_TEST_ASSERT(tester.is_meshed(lod_index));
		}
		// Once each
		ZN_TEST_ASSERT(tester.mesher->count == (visit + 1) * tester.get_block_count_in_lods(BOUNDS_LOD_COUNT));
		const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(1);
		ZN_TEST_ASSERT(visible_blocks.size() == 1 && visible_blocks[0] == saved_block);

		tester.set_viewer_position(viewer_position + AWAY_POSITION);
		tester.wait_until_idle();
		ZN_TEST_ASSERT(!tester.is_meshed(BOUNDS_LOD_COUNT - 1));
		ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
		tester.set_viewer_position(viewer_position);
	}
}

// Blocks outside the new bounds are unloaded when bounds change around a viewer
void test_bounds_change(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int lod_count,
		const bool while_loading = false
) {
	const Box3i smaller_bounds(Vector3i(0, 4, -4), Vector3i(4, 8, 8));
	const Box3i separate_bounds(Vector3i(-4, 4, -4), Vector3i(4, 8, 8));

	const Vector3 viewer_position = get_center(BOUNDS_ABOVE_ORIGIN);
	// Blocks load in threads if there is a stream
	Ref<VoxelStreamMemory> stream;
	if (while_loading) {
		stream = Ref<VoxelStreamMemory>(memnew(VoxelStreamMemory));
	}
	DroppedMeshTester tester(tree, type, BOUNDS_ABOVE_ORIGIN, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	if (type != TERRAIN_FIXED_LOD) {
		tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	}
	if (while_loading) {
		tester.process_terrain();
		tester.process_terrain();
		ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());
	} else {
		tester.release_threads();
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.are_only_bounds_loaded(lod_count));
	}

	for (const Box3i bounds : { smaller_bounds, separate_bounds, BOUNDS_ABOVE_ORIGIN }) {
		tester.set_bounds(bounds);
		if (while_loading) {
			tester.process_terrain();
			tester.run_tasks();
		}
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.are_only_bounds_loaded(lod_count));
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			ZN_TEST_ASSERT(tester.is_meshed(lod_index));
		}
	}

	// Also when the viewer leaves before the terrain has processed the change
	tester.set_bounds(smaller_bounds);
	tester.set_viewer_position(AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
	ZN_TEST_ASSERT(!tester.is_meshed(lod_count - 1));
}

bool contains(const StdVector<Vector3i> &positions, const Vector3i position) {
	return std::find(positions.begin(), positions.end(), position) != positions.end();
}

void save_filled_block(
		VoxelStreamMemory &stream,
		const Vector3i position,
		const uint64_t value,
		const uint8_t lod_index = 0
) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(BLOCK_SIZE));
	voxels.fill(value, VoxelBuffer::CHANNEL_TYPE);
	VoxelStream::VoxelQueryData query{ voxels, position, lod_index, VoxelStream::RESULT_ERROR };
	stream.save_voxel_block(query);
}

// Tells if the stream has a voxel in the block of a LOD that contains a position in LOD 0
bool is_voxel_saved(VoxelStreamMemory &stream, const Vector3i position, const unsigned int lod_index) {
	const Vector3i lod_position = position >> lod_index;
	const Vector3i block_position = math::floordiv(lod_position, BLOCK_SIZE);
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(BLOCK_SIZE));
	VoxelStream::VoxelQueryData query{
		voxels, block_position, static_cast<uint8_t>(lod_index), VoxelStream::RESULT_ERROR
	};
	stream.load_voxel_block(query);
	return query.result == VoxelStream::RESULT_BLOCK_FOUND &&
			voxels.get_voxel(lod_position - block_position * BLOCK_SIZE, VoxelBuffer::CHANNEL_TYPE) != 0;
}

void check_loaded_and_meshed(const DroppedMeshTester &tester, const unsigned int lod_count) {
	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(lod_count));
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		ZN_TEST_ASSERT(tester.is_meshed(lod_index));
	}
}

// Meshes at the old edge show the saved voxels that were outside the bounds
void test_grown_bounds(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int lod_count,
		const unsigned int mesh_block_size,
		const bool while_meshing
) {
	const Box3i small_bounds(Vector3i(), Vector3i(2, 4, 4));
	const unsigned int factor = mesh_block_size / BLOCK_SIZE;

	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	// All voxels of each LOD that are outside
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		Box3i(Vector3i(2, 0, 0), Vector3i(2, 4, 4))
				.downscaled(1 << lod_index)
				.for_each_cell([&stream, lod_index](const Vector3i position) {
					save_filled_block(**stream, position, 1, lod_index);
				});
	}

	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, small_bounds, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.set_mesh_block_size(mesh_block_size);
	tester.mesher->check_neighbor = true;
	tester.release_threads();
	tester.wait_until_idle();
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		ZN_TEST_ASSERT(tester.is_meshed(lod_index));
		ZN_TEST_ASSERT(tester.get_visible_blocks(lod_index).size() == 0);
	}
	const unsigned int old_mesh_count = tester.mesher->count;

	if (while_meshing) {
		// Meshes that don't have the voxels are still in progress when the bounds change
		tester.block_threads();
		tester.remesh_all_blocks();
		tester.process_terrain();
		ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());
	}
	tester.set_bounds(BOUNDS_IN_BLOCKS);
	if (while_meshing) {
		tester.process_terrain();
		tester.run_tasks();
	}
	tester.wait_until_idle();

	const auto check_lod = [&tester, factor](const unsigned int lod_index) {
		// Everything outside the old bounds, and one layer of blocks inside
		const Box3i bounds = BOUNDS_IN_BLOCKS.downscaled(factor << lod_index);
		const int old_size = 2 / (factor << lod_index);
		const Box3i expected(Vector3i(old_size - 1, 0, 0), bounds.size - Vector3i(old_size - 1, 0, 0));
		const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(lod_index);
		ZN_TEST_ASSERT(visible_blocks.size() == Vector3iUtil::get_volume_u64(expected.size));
		for (const Vector3i position : visible_blocks) {
			ZN_TEST_ASSERT(expected.contains(position));
		}
	};

	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(lod_count));
	ZN_TEST_ASSERT(tester.is_meshed(0));
	check_lod(0);

	if (type == TERRAIN_OCTREE && lod_count == 2) {
		// Hidden blocks are updated when they are shown
		ZN_TEST_ASSERT(tester.get_visible_blocks(1).size() == 1 * 2 * 2);
		tester.set_viewer_position(PARENT_LOD_POSITION);
		tester.wait_until_idle();
	}
	if (lod_count == 2) {
		ZN_TEST_ASSERT(tester.is_meshed(1));
		check_lod(1);
	}

	if (!while_meshing) {
		// New blocks once, and blocks at the old edge once more
		unsigned int expected_count = 0;
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			const Vector3i size = BOUNDS_IN_BLOCKS.size / (factor << lod_index);
			expected_count += (size.x / 2 + 1) * size.y * size.z;
		}
		ZN_TEST_ASSERT(tester.mesher->count == old_mesh_count + expected_count);
	}
}

void test_grown_bounds(SceneTree &tree, const TerrainType type) {
	for (const bool while_meshing : { false, true }) {
		test_grown_bounds(tree, type, 1, 16, while_meshing);
		test_grown_bounds(tree, type, 1, 32, while_meshing);
		test_grown_bounds(tree, type, 2, 16, while_meshing);
	}
}

// Bounds grow, then shrink again before the voxels of the new blocks are loaded. Meshes that waited for voxels outside
// the last bounds must not wait anymore.
void test_shrunk_bounds_while_loading(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int lod_count,
		const int last_size_x,
		// If false, only the voxels inside the first bounds are loaded when bounds grow
		const bool had_meshes,
		const int mesh_block_size = BLOCK_SIZE
) {
	const Box3i small_bounds(Vector3i(), Vector3i(2, 4, 4));
	const Box3i last_bounds(Vector3i(), Vector3i(last_size_x, 4, 4));

	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	// All voxels of LOD 0 outside the first bounds
	Box3i(Vector3i(2, 0, 0), Vector3i(2, 4, 4)).for_each_cell([&stream](const Vector3i position) {
		save_filled_block(**stream, position, 1);
	});

	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, small_bounds, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_mesh_block_size(mesh_block_size);
	if (type != TERRAIN_FIXED_LOD) {
		tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	}
	tester.mesher->check_neighbor = true;
	tester.set_viewer_requires_meshes(had_meshes);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(lod_count));
	ZN_TEST_ASSERT(tester.is_meshed(0) == had_meshes);
	const unsigned int old_mesh_count = tester.mesher->count;

	tester.block_threads();
	tester.set_viewer_requires_meshes(true);
	tester.set_bounds(BOUNDS_IN_BLOCKS);
	tester.process_terrain();
	tester.process_terrain();
	ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());

	// While its mesh waits
	const int mesh_to_data_factor = mesh_block_size / BLOCK_SIZE;
	const Vector3i edited_block = Vector3i(1, 1, 1) / mesh_to_data_factor;
	tester.edit_voxel(edited_block * mesh_block_size + Vector3iUtil::create(mesh_block_size / 2), 1);
	tester.process_terrain();

	tester.set_bounds(last_bounds);
	tester.process_terrain();
	tester.run_tasks();
	tester.wait_until_idle();

	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(lod_count));
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		// Octrees update hidden blocks when they are shown
		if (type == TERRAIN_CLIPBOX || lod_index == 0) {
			ZN_TEST_ASSERT(tester.is_meshed(lod_index));
		}
	}

	const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(0);
	if (last_size_x == 2) {
		ZN_TEST_ASSERT(visible_blocks.size() == 1);
		ZN_TEST_ASSERT(contains(visible_blocks, edited_block));
	} else {
		// Blocks inside the last bounds were still loading, so meshes had to wait for them
		Box3i expected(Vector3i(1, 0, 0), Vector3i(last_size_x - 1, 4, 4));
		if (mesh_to_data_factor == 2) {
			// These bounds end before the middle of the last mesh blocks, which is the voxel their mesh depends on
			ZN_TEST_ASSERT(last_size_x == 3);
			expected = Box3i(Vector3i(), Vector3i(1, 2, 2));
		}
		ZN_TEST_ASSERT(visible_blocks.size() == Vector3iUtil::get_volume_u64(expected.size));
		for (const Vector3i position : visible_blocks) {
			ZN_TEST_ASSERT(expected.contains(position));
		}
	}

	if (type == TERRAIN_CLIPBOX) {
		// Each block once, except those that already had a mesh and are not at the old edge
		unsigned int expected_count = 0;
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			const Vector3i size = last_bounds.size / (1 << lod_index);
			const int kept_size_x = had_meshes ? (2 >> lod_index) - 1 : 0;
			expected_count += (size.x - kept_size_x) * size.y * size.z;
		}
		ZN_TEST_ASSERT(tester.mesher->count == old_mesh_count + expected_count);
	}
}

void test_shrunk_bounds_while_loading(SceneTree &tree, const TerrainType type) {
	for (const bool had_meshes : { true, false }) {
		if (type == TERRAIN_OCTREE && !had_meshes) {
			// Octrees make meshes for all viewers
			continue;
		}
		test_shrunk_bounds_while_loading(tree, type, 1, 2, had_meshes);
		test_shrunk_bounds_while_loading(tree, type, 1, 3, had_meshes);
		test_shrunk_bounds_while_loading(tree, type, 2, 2, had_meshes);
	}
}

// Meshes at the old edge had a surface there, because nothing is generated outside the bounds. When bounds shrink
// again, meshes at the new edge get it back.
void test_grown_bounds_generated(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int lod_count,
		const bool full_load
) {
	const Box3i small_bounds(Vector3i(), Vector3i(2, 4, 4));
	// Nothing is saved
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, small_bounds, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.generator->value = 1;
	tester.mesher->only_surfaces = true;
	tester.set_full_load_mode_enabled(full_load);
	tester.run_tasks();
	tester.wait_until_idle();

	const auto check_lod = [&tester](const unsigned int lod_index) {
		const Vector3i size = tester.get_bounds_in_blocks().size / (1 << lod_index);
		ZN_TEST_ASSERT(tester.is_meshed(lod_index));
		const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(lod_index);
		ZN_TEST_ASSERT(visible_blocks.size() == static_cast<unsigned int>(size.y * size.z));
		for (const Vector3i position : visible_blocks) {
			ZN_TEST_ASSERT(position.x == size.x - 1);
		}
	};

	check_lod(0);
	tester.set_bounds(BOUNDS_IN_BLOCKS);
	tester.wait_until_idle();
	check_lod(0);

	if (lod_count == 2) {
		// Hidden blocks can be updated when they are shown
		tester.set_viewer_position(PARENT_LOD_POSITION);
		tester.wait_until_idle();
		check_lod(1);
	}

	tester.set_bounds(small_bounds);
	tester.wait_until_idle();
	check_lod(lod_count - 1);
	tester.set_viewer_position(viewer_position);
	tester.wait_until_idle();
	check_lod(0);
}

// Same with saved voxels, but the first meshes, or updates of them, are still in progress when the bounds shrink
void test_shrunk_bounds_while_meshing(SceneTree &tree, const TerrainType type, const bool had_meshes) {
	const Box3i small_bounds(Vector3i(), Vector3i(2, 4, 4));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	BOUNDS_IN_BLOCKS.for_each_cell([&stream](const Vector3i position) { //
		save_filled_block(**stream, position, 1);
	});
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.mesher->only_surfaces = true;
	tester.set_viewer_requires_meshes(had_meshes);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(1));
	ZN_TEST_ASSERT(tester.is_meshed() == had_meshes);

	tester.block_threads();
	if (had_meshes) {
		tester.remesh_all_blocks();
	} else {
		tester.set_viewer_requires_meshes(true);
	}
	tester.process_terrain();
	ZN_TEST_ASSERT(VoxelEngine::get_singleton().get_stats().meshing_tasks > 0);

	tester.set_bounds(small_bounds);
	tester.process_terrain();
	tester.run_tasks();
	tester.wait_until_idle();

	ZN_TEST_ASSERT(tester.is_meshed());
	const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(0);
	ZN_TEST_ASSERT(visible_blocks.size() == 4 * 4);
	for (const Vector3i position : visible_blocks) {
		ZN_TEST_ASSERT(position.x == 1);
	}
}

// Bounds that reach much further than viewers
const Box3i WIDE_BOUNDS(Vector3iUtil::create(-64), Vector3iUtil::create(128));
const unsigned int WIDE_BOUNDS_VIEW_DISTANCE = 64;
const float WIDE_BOUNDS_LOD_DISTANCE = 32.f;

// Nothing remains loaded when a viewer leaves, also if blocks are still loading
void test_leave(
		SceneTree &tree,
		const TerrainType type,
		const Vector3 viewer_position,
		const unsigned int lod_count,
		const unsigned int mesh_block_size,
		const bool while_loading
) {
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	DroppedMeshTester tester(tree, type, WIDE_BOUNDS, WIDE_BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_lod_distance(WIDE_BOUNDS_LOD_DISTANCE);
	tester.set_mesh_block_size(mesh_block_size);

	// The place it goes to is outside the bounds
	for (const Vector3 away_position : { AWAY_POSITION, -AWAY_POSITION }) {
		if (while_loading) {
			// From here, some blocks of the last LOD are loaded, so blocks of the previous one can load too
			tester.set_viewer_position(viewer_position + Vector3(0, 80, 0));
			tester.release_threads();
			tester.wait_until_idle();
			tester.block_threads();
			tester.set_viewer_position(viewer_position);
			tester.process_terrain();
			tester.process_terrain();
			ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());
			// All of them load, as if they were finished just before the viewer left
			tester.run_tasks();
		} else {
			tester.release_threads();
			tester.wait_until_idle();
			ZN_TEST_ASSERT(tester.get_data().get_block_count() > 0);
		}
		tester.set_viewer_position(away_position);
		tester.process_terrain();
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
		tester.set_viewer_position(viewer_position);
	}
}

void test_leave(SceneTree &tree, const TerrainType type, const bool while_loading) {
	// From the second position, blocks of LOD 0 are needed as far as possible if mesh blocks have 32 voxels
	for (const Vector3 viewer_position : { NEAR_POSITION, Vector3(47, 32, 32) }) {
		for (const unsigned int mesh_block_size : { 16, 32 }) {
			for (const unsigned int lod_count : { 1, 2, 3 }) {
				test_leave(tree, type, viewer_position, lod_count, mesh_block_size, while_loading);
			}
		}
	}
}

// Edits in every LOD are saved when a viewer leaves, also if the terrain has not processed them yet
void test_leave_after_edit(SceneTree &tree, const TerrainType type, const unsigned int lod_count) {
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	DroppedMeshTester tester(tree, type, WIDE_BOUNDS, WIDE_BOUNDS_VIEW_DISTANCE, NEAR_POSITION, lod_count, stream);
	tester.set_lod_distance(WIDE_BOUNDS_LOD_DISTANCE);
	tester.release_threads();
	tester.wait_until_idle();

	uint64_t value = 0;
	for (const bool process_edit : { true, false }) {
		// Even positions are those that remain in other LODs
		const Vector3i edited_voxel = Vector3iUtil::create(process_edit ? 8 : 24);
		++value;
		tester.edit_voxel(edited_voxel, value);
		if (process_edit) {
			tester.wait_until_idle();
		}
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			ZN_TEST_ASSERT(!is_voxel_saved(**stream, edited_voxel, lod_index));
		}
		tester.set_viewer_position(AWAY_POSITION);
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			ZN_TEST_ASSERT(is_voxel_saved(**stream, edited_voxel, lod_index));
		}
		tester.set_viewer_position(NEAR_POSITION);
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.get_voxel(edited_voxel) == value);
	}
}

// With a short view distance, voxels of LOD 0 remain loaded further than octrees. If they are edited, the edit must
// also reach the last LOD.
void test_edit_behind_viewer_octree(SceneTree &tree, const unsigned int lod_count) {
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	DroppedMeshTester tester(
			tree, TERRAIN_OCTREE, WIDE_BOUNDS, WIDE_BOUNDS_VIEW_DISTANCE, NEAR_POSITION, lod_count, stream
	);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.release_threads();
	tester.wait_until_idle();

	tester.set_viewer_position(NEAR_POSITION + Vector3(260, 0, 0));
	tester.wait_until_idle();
	const Vector3i edited_voxel(8, 8, 8);
	ZN_TEST_ASSERT(tester.get_data().has_block(Vector3i(), 0));
	tester.edit_voxel(edited_voxel, 1);

	tester.set_viewer_position(AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		ZN_TEST_ASSERT(is_voxel_saved(**stream, edited_voxel, lod_index));
	}
}

// With bigger mesh blocks, octrees load voxels further away. These also unload if the size changes back.
void test_mesh_block_size_change_leave_octree(SceneTree &tree, const unsigned int lod_count, const bool leave_later) {
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	// From here, voxels of LOD 0 are needed as far as possible
	const Vector3 viewer_position(8, 32, 32);
	DroppedMeshTester tester(
			tree, TERRAIN_OCTREE, WIDE_BOUNDS, WIDE_BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream
	);
	tester.set_lod_distance(48.f);
	tester.set_mesh_block_size(32);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() > 0);

	tester.set_mesh_block_size(16);
	if (leave_later) {
		tester.wait_until_idle();
	}
	tester.set_viewer_position(AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
}

// Meshes are kept further than voxels. If a parent LOD must be updated before it replaces its children, its voxels load
// again, even if they are further than where voxels are usually kept. They also unload.
void test_join_behind_viewer_octree(
		SceneTree &tree,
		const Box3i bounds,
		const unsigned int mesh_block_size,
		const float distance
) {
	const unsigned int lod_count = 3;
	Ref<CountingStream> stream(memnew(CountingStream));
	stream->counted_lod_index = 1;
	const Vector3 viewer_position(8, 8, 8);
	DroppedMeshTester tester(tree, TERRAIN_OCTREE, bounds, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_lod_distance(48.f);
	tester.set_mesh_block_size(mesh_block_size);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(!stream->loaded_again);

	// The parent is hidden, so it is only updated when it is about to be shown
	tester.edit_voxel(Vector3i(8, 8, 8), 1);
	tester.wait_until_idle();
	tester.set_viewer_position(viewer_position + Vector3(distance, 0, 0));
	tester.wait_until_idle();
	ZN_TEST_ASSERT(stream->loaded_again);

	tester.set_viewer_position(AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
}

// Voxels of the last LOD don't load again when a viewer moves a bit, but those far behind a viewer unload
void test_move_in_last_lod_octree(SceneTree &tree, const unsigned int lod_count, const unsigned int mesh_block_size) {
	const unsigned int last_lod_index = lod_count - 1;
	Ref<CountingStream> stream(memnew(CountingStream));
	stream->counted_lod_index = last_lod_index;
	DroppedMeshTester tester(
			tree, TERRAIN_OCTREE, WIDE_BOUNDS, WIDE_BOUNDS_VIEW_DISTANCE, NEAR_POSITION, lod_count, stream
	);
	tester.set_lod_distance(WIDE_BOUNDS_LOD_DISTANCE);
	tester.set_mesh_block_size(mesh_block_size);
	tester.release_threads();
	tester.wait_until_idle();

	const int octree_size = mesh_block_size << last_lod_index;
	// Octrees around the viewer change when it crosses the middle of one
	const Vector3 position1 = Vector3(1, 1, 1) * (octree_size / 2 - 1);
	const Vector3 position2 = Vector3(1, 1, 1) * (octree_size / 2 + 1);
	const Vector3 position3 = Vector3(1, 1, 1) * (octree_size * 3 / 2 - 1);

	// Blocks far from the viewer can load later, but none can load twice
	for (unsigned int i = 0; i < 3; ++i) {
		for (const Vector3 position : { position1, position2, position3, position2 }) {
			tester.set_viewer_position(position);
			tester.wait_until_idle();
		}
	}
	ZN_TEST_ASSERT(!stream->loaded_again);

	const auto has_blocks_behind_origin = [&tester, last_lod_index]() {
		bool found = false;
		tester.get_data().for_each_block_at_lod_r(
				[&found](const Vector3i position, const VoxelDataBlock &block) { found = found || position.x < 0; },
				last_lod_index
		);
		return found;
	};
	ZN_TEST_ASSERT(has_blocks_behind_origin());

	// Moving on, without a jump
	for (unsigned int i = 1; i <= 8; ++i) {
		tester.set_viewer_position(position1 + Vector3(i * octree_size, 0, 0));
		tester.wait_until_idle();
	}
	ZN_TEST_ASSERT(!has_blocks_behind_origin());
	ZN_TEST_ASSERT(tester.get_data().get_block_count() > 0);
}

// When bounds grow, meshes at the old edge are requested. If the viewer leaves in the same update, these blocks are
// removed. If that goes wrong, errors are printed, which makes the test run fail.
void test_grown_bounds_leave(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int lod_count,
		const bool full_load
) {
	const Box3i small_bounds(Vector3i(), Vector3i(2, 4, 4));
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, small_bounds, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.set_full_load_mode_enabled(full_load);
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());

	tester.set_bounds(BOUNDS_IN_BLOCKS);
	tester.set_viewer_position(AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(!tester.is_meshed(lod_count - 1));

	tester.set_viewer_position(viewer_position);
	tester.wait_until_idle();
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		ZN_TEST_ASSERT(tester.is_meshed(lod_index));
	}
}

// Bounds are rounded to blocks of the last LOD. This one is not a multiple of blocks of LOD 1.
const Box3i BOUNDS_FOR_ONE_LOD(Vector3i(2, 0, -3), Vector3i(3, 3, 3));
const Box3i BOUNDS_FOR_TWO_LODS(Vector3i(2, 0, -4), Vector3i(4, 4, 4));

void test_lod_count_change(SceneTree &tree, const TerrainType type) {
	const Vector3 viewer_position = get_center(BOUNDS_FOR_ONE_LOD);
	DroppedMeshTester tester(tree, type, BOUNDS_FOR_ONE_LOD, BOUNDS_VIEW_DISTANCE, viewer_position, 1);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.release_threads();
	tester.wait_until_idle();
	check_loaded_and_meshed(tester, 1);

	tester.set_lod_count(2);
	tester.wait_until_idle();
	check_loaded_and_meshed(tester, 2);
	ZN_TEST_ASSERT(tester.get_bounds_in_blocks() == BOUNDS_FOR_TWO_LODS);

	// Bounds that were set are not forgotten
	tester.set_lod_count(1);
	tester.wait_until_idle();
	check_loaded_and_meshed(tester, 1);
	ZN_TEST_ASSERT(tester.get_bounds_in_blocks() == BOUNDS_FOR_ONE_LOD);
}

void test_lod_count_change_while_loading(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int old_lod_count,
		const unsigned int new_lod_count
) {
	// Blocks load in threads if there is a stream
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(
			tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, old_lod_count, stream
	);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.process_terrain();
	tester.process_terrain();
	ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());

	// Then change it back, so blocks of LODs that were removed while they were loading are needed again
	for (const unsigned int lod_count : { new_lod_count, old_lod_count }) {
		tester.set_viewer_position(viewer_position);
		tester.set_lod_count(lod_count);
		tester.process_terrain();
		tester.run_tasks();
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, lod_count);

		tester.set_viewer_position(viewer_position + AWAY_POSITION);
		tester.wait_until_idle();
		ZN_TEST_ASSERT(!tester.is_meshed(lod_count - 1));
		if (type == TERRAIN_CLIPBOX) {
			ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
		}
	}
}

// Voxels are not loaded again when the size of mesh blocks changes, so they must not be counted twice
void test_mesh_block_size_change(SceneTree &tree, const TerrainType type, const bool while_loading) {
	const unsigned int lod_count = 2;
	// Blocks load in threads if there is a stream
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	if (while_loading) {
		tester.process_terrain();
		tester.process_terrain();
		ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());
	}

	for (const unsigned int mesh_block_size : { 32, 16 }) {
		tester.set_viewer_position(viewer_position);
		if (!while_loading) {
			tester.release_threads();
			tester.wait_until_idle();
		}
		tester.set_mesh_block_size(mesh_block_size);
		tester.process_terrain();
		tester.run_tasks();
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, lod_count);

		for (const bool change_again : { false, true }) {
			tester.set_viewer_position(viewer_position);
			tester.wait_until_idle();
			check_loaded_and_meshed(tester, lod_count);

			// Also when the viewer leaves before the terrain has processed the change
			if (change_again) {
				tester.set_mesh_block_size(mesh_block_size == 32 ? 16 : 32);
			}
			tester.set_viewer_position(viewer_position + AWAY_POSITION);
			tester.wait_until_idle();
			ZN_TEST_ASSERT(!tester.is_meshed(lod_count - 1));
			ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
		}
		tester.set_mesh_block_size(mesh_block_size);
	}
}

// Viewers must not be counted twice, or forgotten, if one of them leaves when the size of mesh blocks changes
void test_mesh_block_size_change_two_viewers(SceneTree &tree, const bool remove_viewer, const bool while_loading) {
	const unsigned int lod_count = 2;
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(
			tree, TERRAIN_CLIPBOX, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, lod_count, stream
	);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.add_second_viewer(viewer_position, BOUNDS_VIEW_DISTANCE);
	if (while_loading) {
		tester.process_terrain();
		tester.process_terrain();
		ZN_TEST_ASSERT(!DroppedMeshTester::is_idle());
	} else {
		tester.release_threads();
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, lod_count);
	}

	tester.set_mesh_block_size(32);
	if (remove_viewer) {
		tester.remove_second_viewer();
	} else {
		tester.set_second_viewer_position(viewer_position + AWAY_POSITION);
	}
	tester.process_terrain();
	tester.run_tasks();
	tester.wait_until_idle();
	// The first viewer still needs everything
	check_loaded_and_meshed(tester, lod_count);

	tester.set_viewer_position(viewer_position + AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
	ZN_TEST_ASSERT(!tester.is_meshed(lod_count - 1));
}

// Meshes that were requested before the size of mesh blocks changed have the wrong size, so they must not be shown
void test_mesh_block_size_change_while_meshing(SceneTree &tree, const TerrainType type) {
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	BOUNDS_IN_BLOCKS.for_each_cell([&stream](const Vector3i position) { //
		save_filled_block(**stream, position, 1);
	});
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == tester.get_block_count());

	// Meshes are finished, but the terrain doesn't have them yet
	tester.block_threads();
	tester.remesh_all_blocks();
	tester.process_terrain();
	tester.run_tasks();

	// The new meshes can't be finished yet
	tester.block_threads();
	tester.set_mesh_block_size(32);
	tester.process_terrain();
	tester.process_terrain();
	VoxelEngine::get_singleton().process();
	ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == 0);

	tester.release_threads();
	tester.wait_until_idle();
	check_loaded_and_meshed(tester, 1);
	ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == tester.get_block_count() / (2 * 2 * 2));
}

enum BoundsChangeType { //
	BOUNDS_CHANGE_SHRINK,
	BOUNDS_CHANGE_SHRINK_AND_GROW_BEFORE_SAVING,
	BOUNDS_CHANGE_MESH_BLOCK_SIZE
};

// An edit is not lost when its block leaves the bounds before the terrain has processed the edit
void test_unsaved_edit_outside_bounds(
		SceneTree &tree,
		const TerrainType type,
		const unsigned int lod_count,
		const BoundsChangeType change
) {
	// A multiple of mesh blocks of 16 voxels in LOD 0, but not of 32
	const Box3i odd_bounds(Vector3i(), Vector3i(3, 4, 4));
	const Vector3i edited_voxel = Vector3i(3, 1, 1) * BLOCK_SIZE + Vector3iUtil::create(BLOCK_SIZE / 2);

	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(
			tree,
			type,
			change == BOUNDS_CHANGE_MESH_BLOCK_SIZE ? odd_bounds : BOUNDS_IN_BLOCKS,
			BOUNDS_VIEW_DISTANCE,
			viewer_position,
			lod_count,
			stream
	);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	if (change == BOUNDS_CHANGE_MESH_BLOCK_SIZE) {
		tester.set_mesh_block_size(32);
		ZN_TEST_ASSERT(tester.get_bounds_in_blocks() == BOUNDS_IN_BLOCKS);
	}
	tester.release_threads();
	tester.wait_until_idle();
	check_loaded_and_meshed(tester, lod_count);

	if (change == BOUNDS_CHANGE_SHRINK_AND_GROW_BEFORE_SAVING) {
		tester.block_threads();
	}
	tester.edit_voxel(edited_voxel, 1);

	if (change == BOUNDS_CHANGE_MESH_BLOCK_SIZE) {
		tester.set_mesh_block_size(16);
		ZN_TEST_ASSERT(tester.get_bounds_in_blocks() == odd_bounds);
	} else {
		tester.set_bounds(Box3i(Vector3i(), Vector3i(2, 4, 4)));
	}

	if (change == BOUNDS_CHANGE_SHRINK_AND_GROW_BEFORE_SAVING) {
		tester.process_terrain();
		ZN_TEST_ASSERT(!tester.get_data().has_block(Vector3i(3, 1, 1), 0));
		ZN_TEST_ASSERT(!is_voxel_saved(**stream, edited_voxel, 0));
		tester.set_bounds(BOUNDS_IN_BLOCKS);
		tester.process_terrain();
		tester.run_tasks();
	} else {
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, lod_count);
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			ZN_TEST_ASSERT(is_voxel_saved(**stream, edited_voxel, lod_index));
		}
		tester.set_bounds(BOUNDS_IN_BLOCKS);
	}

	tester.wait_until_idle();
	check_loaded_and_meshed(tester, lod_count);
	ZN_TEST_ASSERT(tester.get_voxel(edited_voxel) == 1);
}

void test_unsaved_edits_outside_bounds(SceneTree &tree, const TerrainType type) {
	for (const unsigned int lod_count : { 1, 2 }) {
		test_unsaved_edit_outside_bounds(tree, type, lod_count, BOUNDS_CHANGE_SHRINK);
		test_unsaved_edit_outside_bounds(tree, type, lod_count, BOUNDS_CHANGE_SHRINK_AND_GROW_BEFORE_SAVING);
	}
	// With 2 LODs, both sizes round these bounds to the same blocks
	test_unsaved_edit_outside_bounds(tree, type, 1, BOUNDS_CHANGE_MESH_BLOCK_SIZE);
}

enum RestartType { //
	RESTART_LOD_COUNT,
	RESTART_GENERATOR,
	RESTART_STREAM,
	RESTART_FORMAT,
	RESTART_STREAMING_SYSTEM
};

// All of them remove all blocks and load them again
void restart(DroppedMeshTester &tester, const RestartType restart_type) {
	switch (restart_type) {
		case RESTART_LOD_COUNT:
			tester.set_lod_count(2);
			break;
		case RESTART_GENERATOR:
			tester.change_generator();
			break;
		case RESTART_STREAM:
			tester.restart_stream();
			break;
		case RESTART_FORMAT:
			tester.change_format();
			break;
		case RESTART_STREAMING_SYSTEM:
			tester.change_streaming_system();
			break;
	}
}

// All blocks are loaded again while the stream doesn't have the last version of one of them
void test_restart_full_load_unsaved(
		SceneTree &tree,
		const TerrainType type,
		const RestartType restart_type,
		const bool was_saved_before,
		const bool fail_save
) {
	// The script running tests expects an error about this block
	const Vector3i block_position;
	const Vector3i edited_voxel = Vector3iUtil::create(BLOCK_SIZE / 2);
	const Vector3i other_voxel(1, 1, 1);

	Ref<FullLoadStream> stream(memnew(FullLoadStream));
	Ref<VoxelStreamMemory> old_content(memnew(VoxelStreamMemory));
	if (was_saved_before) {
		save_filled_block(**stream, block_position, 1);
		save_filled_block(**old_content, block_position, 1);
	}

	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.set_full_load_mode_enabled(true);
	// `wait_until_idle` doesn't know about the task that loads all blocks
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_voxel(other_voxel) == (was_saved_before ? 1 : 0));

	if (!fail_save) {
		tester.block_threads();
	}
	stream->fail_saves = fail_save;
	stream->old_content = old_content;
	tester.edit_voxel(edited_voxel, 2);
	tester.save_modified_blocks();
	if (fail_save) {
		tester.wait_until_idle();
	}

	restart(tester, restart_type);
	tester.process_terrain();
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_voxel(edited_voxel) == 2);
	ZN_TEST_ASSERT(tester.get_voxel(other_voxel) == (was_saved_before ? 1 : 0));
	const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(0);
	ZN_TEST_ASSERT(visible_blocks.size() == 1 && visible_blocks[0] == block_position);

	// Saving the block again must not bring old voxels back
	stream->fail_saves = false;
	tester.edit_voxel(other_voxel, 3);
	tester.save_modified_blocks();
	tester.wait_until_idle();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	VoxelStream::VoxelQueryData query{ voxels, block_position, 0, VoxelStream::RESULT_ERROR };
	stream->load_voxel_block(query);
	ZN_TEST_ASSERT(query.result == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(voxels.get_voxel(edited_voxel, VoxelBuffer::CHANNEL_TYPE) == 2);
	ZN_TEST_ASSERT(voxels.get_voxel(other_voxel, VoxelBuffer::CHANNEL_TYPE) == 3);
}

enum LoadMode { //
	LOAD_MODE_OCTREE,
	LOAD_MODE_CLIPBOX,
	LOAD_MODE_FULL
};

// A terrain with 2 LODs, of which a voxel was edited. Its block in each LOD is being saved, or could not be saved.
class UnsavedEditTester {
public:
	static constexpr unsigned int LOD_COUNT = 2;

	UnsavedEditTester(SceneTree &tree, const LoadMode mode, const bool fail_save) :
			_fail_save(fail_save),
			stream(memnew(FullLoadStream)),
			tester(tree,
				   mode == LOAD_MODE_CLIPBOX ? TERRAIN_CLIPBOX : TERRAIN_OCTREE,
				   BOUNDS_IN_BLOCKS,
				   BOUNDS_VIEW_DISTANCE,
				   get_center(BOUNDS_IN_BLOCKS),
				   LOD_COUNT,
				   stream) {
		tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
		tester.set_full_load_mode_enabled(mode == LOAD_MODE_FULL);
		// `wait_until_idle` doesn't know about the task that loads all blocks
		tester.run_tasks();
		tester.wait_until_idle();

		stream->fail_saves = fail_save;
		if (!fail_save) {
			tester.block_threads();
		}
		tester.edit_voxel(EDITED_VOXEL, 1);
		tester.save_modified_blocks();
		if (fail_save) {
			tester.wait_until_idle();
			stream->fail_saves = false;
		}
		check_saved(false);

		// Loading runs before saving
		stream->old_content = Ref<VoxelStreamMemory>(memnew(VoxelStreamMemory));
		stream->load_old_blocks = true;
	}

	void check_voxels(const uint64_t expected_value) const {
		for (unsigned int lod_index = 0; lod_index < LOD_COUNT; ++lod_index) {
			ZN_TEST_ASSERT(tester.get_voxel_at_lod(EDITED_VOXEL, lod_index) == expected_value);
		}
	}

	void check_saved(const bool expected) const {
		for (unsigned int lod_index = 0; lod_index < LOD_COUNT; ++lod_index) {
			ZN_TEST_ASSERT(is_voxel_saved(**stream, EDITED_VOXEL, lod_index) == expected);
		}
	}

	void finish_loading() {
		tester.process_terrain();
		tester.run_tasks();
		if (!_fail_save) {
			// The edit is saved now, so blocks requested from here on have it
			stream->load_old_blocks = false;
		}
		tester.wait_until_idle();
	}

	// The script running tests expects an error about the block that has this position in all LODs
	static const Vector3i EDITED_VOXEL;

private:
	bool _fail_save;

public:
	Ref<FullLoadStream> stream;
	DroppedMeshTester tester;
};

const Vector3i UnsavedEditTester::EDITED_VOXEL(4, 4, 4);

// The edit is there although the stream returns old blocks, and saving its block again doesn't lose it
void test_restart_unsaved(SceneTree &tree, const LoadMode mode, const RestartType restart_type, const bool fail_save) {
	const Vector3i other_voxel(10, 10, 10);
	UnsavedEditTester t(tree, mode, fail_save);

	restart(t.tester, restart_type);
	if (mode != LOAD_MODE_FULL) {
		ZN_TEST_ASSERT(t.tester.get_data().get_block_count() == 0);
	}
	t.finish_loading();
	t.check_voxels(1);

	t.tester.edit_voxel(other_voxel, 2);
	t.tester.save_modified_blocks();
	t.finish_loading();
	t.stream->load_old_blocks = false;
	t.check_saved(true);
	for (unsigned int lod_index = 0; lod_index < UnsavedEditTester::LOD_COUNT; ++lod_index) {
		ZN_TEST_ASSERT(is_voxel_saved(**t.stream, other_voxel, lod_index));
	}
}

void test_restart_unsaved(SceneTree &tree, const bool fail_save) {
	for (const LoadMode mode : { LOAD_MODE_OCTREE, LOAD_MODE_CLIPBOX, LOAD_MODE_FULL }) {
		for (const RestartType type : { RESTART_GENERATOR, RESTART_STREAM, RESTART_FORMAT, RESTART_STREAMING_SYSTEM }) {
			test_restart_unsaved(tree, mode, type, fail_save);
		}
	}
}

} // namespace

// All LODs load inside the bounds, wherever they are, and nothing outside
void test_dropped_mesh_tasks_bounds_around_origin_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds(*tree, TERRAIN_CLIPBOX, BOUNDS_AROUND_ORIGIN);
	}
}

void test_dropped_mesh_tasks_bounds_above_origin_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds(*tree, TERRAIN_CLIPBOX, BOUNDS_ABOVE_ORIGIN);
	}
}

void test_dropped_mesh_tasks_bounds_far_from_origin_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds(*tree, TERRAIN_CLIPBOX, BOUNDS_FAR_FROM_ORIGIN);
	}
}

void test_dropped_mesh_tasks_bounds_around_origin_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds(*tree, TERRAIN_OCTREE, BOUNDS_AROUND_ORIGIN);
	}
}

void test_dropped_mesh_tasks_bounds_above_origin_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds(*tree, TERRAIN_OCTREE, BOUNDS_ABOVE_ORIGIN);
	}
}

void test_dropped_mesh_tasks_bounds_far_from_origin_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds(*tree, TERRAIN_OCTREE, BOUNDS_FAR_FROM_ORIGIN);
	}
}

void test_dropped_mesh_tasks_bounds_change_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds_change(*tree, TERRAIN_FIXED_LOD, 1);
	}
}

void test_dropped_mesh_tasks_bounds_change_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds_change(*tree, TERRAIN_CLIPBOX, BOUNDS_LOD_COUNT);
	}
}

void test_dropped_mesh_tasks_bounds_change_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds_change(*tree, TERRAIN_OCTREE, 1);
		test_bounds_change(*tree, TERRAIN_OCTREE, BOUNDS_LOD_COUNT);
	}
}

void test_dropped_mesh_tasks_grown_bounds_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_grown_bounds(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_grown_bounds_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_grown_bounds(*tree, TERRAIN_OCTREE);
	}
}

void test_dropped_mesh_tasks_grown_bounds_generated_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_grown_bounds_generated(*tree, TERRAIN_CLIPBOX, 1, false);
		test_grown_bounds_generated(*tree, TERRAIN_CLIPBOX, 2, false);
	}
}

void test_dropped_mesh_tasks_grown_bounds_generated_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_grown_bounds_generated(*tree, TERRAIN_OCTREE, 1, false);
		test_grown_bounds_generated(*tree, TERRAIN_OCTREE, 2, false);
	}
}

void test_dropped_mesh_tasks_grown_bounds_generated_full_load_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_grown_bounds_generated(*tree, TERRAIN_CLIPBOX, 1, true);
		test_grown_bounds_generated(*tree, TERRAIN_CLIPBOX, 2, true);
	}
}

void test_dropped_mesh_tasks_grown_bounds_generated_full_load_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_grown_bounds_generated(*tree, TERRAIN_OCTREE, 1, true);
		test_grown_bounds_generated(*tree, TERRAIN_OCTREE, 2, true);
	}
}

void test_dropped_mesh_tasks_shrunk_bounds_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_shrunk_bounds_while_loading(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_shrunk_bounds_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_shrunk_bounds_while_loading(*tree, TERRAIN_OCTREE);
	}
}

void test_dropped_mesh_tasks_shrunk_bounds_while_meshing_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_shrunk_bounds_while_meshing(*tree, TERRAIN_CLIPBOX, false);
		test_shrunk_bounds_while_meshing(*tree, TERRAIN_CLIPBOX, true);
	}
}

void test_dropped_mesh_tasks_shrunk_bounds_while_meshing_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		// Octrees always make meshes
		test_shrunk_bounds_while_meshing(*tree, TERRAIN_OCTREE, true);
	}
}

// Blocks outside smaller bounds are saved and unloaded, blocks at the new edge get a surface there, and everything
// comes back when bounds grow again. Other blocks are not meshed again.
void test_dropped_mesh_tasks_changed_bounds_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Box3i small_bounds(Vector3i(), Vector3i(2, 4, 4));
	const Vector3i edited_voxel = Vector3i(3, 1, 1) * BLOCK_SIZE + Vector3iUtil::create(BLOCK_SIZE / 2);

	for (const int mesh_block_size : { 16, 32 }) {
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		BOUNDS_IN_BLOCKS.for_each_cell([&stream](const Vector3i position) { //
			save_filled_block(**stream, position, 1);
		});
		DroppedMeshTester tester(
				*tree,
				TERRAIN_FIXED_LOD,
				BOUNDS_IN_BLOCKS,
				BOUNDS_VIEW_DISTANCE,
				get_center(BOUNDS_IN_BLOCKS),
				1,
				stream
		);
		tester.set_mesh_block_size(mesh_block_size);
		tester.mesher->only_surfaces = true;
		tester.release_threads();

		// In mesh blocks
		const int size = 4 * BLOCK_SIZE / mesh_block_size;
		const unsigned int layer_count = size * size;
		const auto check_surface = [&tester, layer_count](const int block_x) {
			check_loaded_and_meshed(tester, 1);
			const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(0);
			ZN_TEST_ASSERT(visible_blocks.size() == layer_count);
			for (const Vector3i position : visible_blocks) {
				ZN_TEST_ASSERT(position.x == block_x);
			}
		};

		tester.wait_until_idle();
		check_surface(size - 1);

		tester.edit_voxel(edited_voxel, 2);
		tester.wait_until_idle();
		for (unsigned int i = 0; i < 2; ++i) {
			unsigned int mesh_count = tester.mesher->count;
			tester.set_bounds(small_bounds);
			tester.wait_until_idle();
			ZN_TEST_ASSERT(is_voxel_saved(**stream, edited_voxel, 0));
			check_surface(size / 2 - 1);
			// Only the new edge
			ZN_TEST_ASSERT(tester.mesher->count == mesh_count + layer_count);

			mesh_count = tester.mesher->count;
			tester.set_bounds(BOUNDS_IN_BLOCKS);
			tester.wait_until_idle();
			check_surface(size - 1);
			ZN_TEST_ASSERT(tester.get_voxel(edited_voxel) == 2);
			// Only the old edge and the new blocks
			ZN_TEST_ASSERT(tester.mesher->count == mesh_count + (1 + size / 2) * layer_count);
		}
	}
}

// Bounds are a multiple of the size of data blocks, so they can start or end in the middle of a larger mesh block
void test_dropped_mesh_tasks_changed_bounds_inside_mesh_block_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Box3i large_bounds(Vector3iUtil::create(-4), Vector3iUtil::create(8));
	const Box3i bounds_with_other_start(Vector3i(-3, -4, -4), Vector3i(7, 8, 8));
	const Box3i bounds_with_other_end(Vector3i(-4, -4, -4), Vector3i(7, 8, 8));

	for (const int mesh_block_size : { 16, 32 }) {
		for (const Box3i small_bounds : { bounds_with_other_start, bounds_with_other_end }) {
			DroppedMeshTester tester(
					*tree, TERRAIN_FIXED_LOD, small_bounds, BOUNDS_VIEW_DISTANCE, get_center(small_bounds)
			);
			tester.set_mesh_block_size(mesh_block_size);
			tester.release_threads();
			tester.wait_until_idle();
			check_loaded_and_meshed(tester, 1);

			const int size = 8 * BLOCK_SIZE / mesh_block_size;
			const unsigned int layer_count = size * size;
			for (unsigned int i = 0; i < 2; ++i) {
				unsigned int mesh_count = tester.mesher->count;
				tester.set_bounds(large_bounds);
				tester.wait_until_idle();
				check_loaded_and_meshed(tester, 1);
				// The old edge, and the new blocks if they are not part of the same mesh blocks
				const unsigned int updated_layers = mesh_block_size == BLOCK_SIZE ? 2 : 1;
				ZN_TEST_ASSERT(tester.mesher->count == mesh_count + updated_layers * layer_count);

				mesh_count = tester.mesher->count;
				tester.set_bounds(small_bounds);
				tester.wait_until_idle();
				check_loaded_and_meshed(tester, 1);
				ZN_TEST_ASSERT(tester.mesher->count == mesh_count + layer_count);
			}
		}
	}
}

namespace {

// Checks that every mesh block is visible, and that meshes are made with all voxels that are not 0
void check_meshed_voxels(
		DroppedMeshTester &tester,
		const Box3i bounds_in_blocks,
		const StdUnorderedSet<Vector3i> &empty_blocks,
		const int mesh_block_size
) {
	uint64_t expected_count = 0;
	const Box3i mesh_blocks = Box3i(bounds_in_blocks.position * BLOCK_SIZE, bounds_in_blocks.size * BLOCK_SIZE)
									  .downscaled(mesh_block_size);
	mesh_blocks.for_each_cell([&](const Vector3i mesh_block_position) {
		// With the padding of the mesher
		const Box3i mesh_box =
				Box3i(mesh_block_position * mesh_block_size, Vector3iUtil::create(mesh_block_size)).padded(1);
		mesh_box.downscaled(BLOCK_SIZE).clipped(bounds_in_blocks).for_each_cell([&](const Vector3i position) {
			if (empty_blocks.find(position) == empty_blocks.end()) {
				const Box3i block_box(position * BLOCK_SIZE, Vector3iUtil::create(BLOCK_SIZE));
				expected_count += Vector3iUtil::get_volume_u64(block_box.clipped(mesh_box).size);
			}
		});
	});

	ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == Vector3iUtil::get_volume_u64(mesh_blocks.size));

	tester.mesher->filled_voxel_count = 0;
	tester.remesh_all_blocks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.mesher->filled_voxel_count == expected_count);
}

} // namespace

// Without a generator, voxels come from the stream, or from another peer in multiplayer
void test_dropped_mesh_tasks_changed_bounds_without_generator_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Box3i large_bounds(Vector3iUtil::create(-4), Vector3iUtil::create(8));
	// Start and end in the middle of mesh blocks of 32
	const Box3i small_bounds(Vector3iUtil::create(-3), Vector3iUtil::create(6));

	for (const int mesh_block_size : { 16, 32 }) {
		for (const bool has_stream : { true, false }) {
			Ref<VoxelStreamMemory> stream;
			if (has_stream) {
				stream = Ref<VoxelStreamMemory>(memnew(VoxelStreamMemory));
				large_bounds.for_each_cell([&stream](const Vector3i position) { //
					save_filled_block(**stream, position, 1);
				});
			}
			DroppedMeshTester tester(
					*tree, TERRAIN_FIXED_LOD, small_bounds, BOUNDS_VIEW_DISTANCE, get_center(small_bounds), 1, stream
			);
			tester.remove_generator();
			tester.set_mesh_block_size(mesh_block_size);
			tester.mesher->count_filled_voxels = true;
			tester.release_threads();

			for (const Box3i bounds : { small_bounds, large_bounds, small_bounds }) {
				tester.set_bounds(bounds);
				tester.wait_until_idle();
				if (!has_stream) {
					tester.set_missing_blocks(1);
					tester.wait_until_idle();
				}
				check_loaded_and_meshed(tester, 1);
				check_meshed_voxels(tester, bounds, StdUnorderedSet<Vector3i>(), mesh_block_size);
			}
		}
	}
}

// Without a generator, blocks that the stream does not have are empty. The rest of their mesh block is still visible.
void test_dropped_mesh_tasks_missing_blocks_without_generator() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const int mesh_block_size = 32;
	for (const TerrainType type : { TERRAIN_FIXED_LOD, TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		StdUnorderedSet<Vector3i> empty_blocks;
		BOUNDS_IN_BLOCKS.for_each_cell([&stream, &empty_blocks](const Vector3i position) {
			// The first block of each mesh block
			if ((position.x & 1) == 0 && (position.y & 1) == 0 && (position.z & 1) == 0) {
				empty_blocks.insert(position);
			} else {
				save_filled_block(**stream, position, 1);
			}
		});
		DroppedMeshTester tester(
				*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, get_center(BOUNDS_IN_BLOCKS), 1, stream
		);
		tester.remove_generator();
		tester.set_mesh_block_size(mesh_block_size);
		tester.mesher->count_filled_voxels = true;
		tester.release_threads();
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, 1);
		check_meshed_voxels(tester, BOUNDS_IN_BLOCKS, empty_blocks, mesh_block_size);
	}
}

void test_dropped_mesh_tasks_shrunk_bounds_while_loading_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const int mesh_block_size : { 16, 32 }) {
			for (const bool had_meshes : { true, false }) {
				test_shrunk_bounds_while_loading(*tree, TERRAIN_FIXED_LOD, 1, 2, had_meshes, mesh_block_size);
				test_shrunk_bounds_while_loading(*tree, TERRAIN_FIXED_LOD, 1, 3, had_meshes, mesh_block_size);
			}
		}
	}
}

// Meshes don't wait for the light of blocks that leave the bounds before they are lit
void test_dropped_mesh_tasks_shrunk_bounds_while_lighting_fixed_lod() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	// Regions of 8x8 columns of blocks are lit one after the other. The larger bounds are in two of them, the smaller
	// ones only in the first, which is nearer to the viewer. So these are lit while the others are still in the queue.
	const Box3i small_bounds(Vector3i(6, 0, 0), Vector3i(2, 4, 4));
	const Box3i large_bounds(Vector3i(6, 0, 0), Vector3i(4, 4, 4));
	for (const int mesh_block_size : { 16, 32 }) {
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		DroppedMeshTester tester(
				*tree, TERRAIN_FIXED_LOD, small_bounds, BOUNDS_VIEW_DISTANCE, get_center(small_bounds), 1, stream
		);
		tester.set_mesh_block_size(mesh_block_size);
		tester.set_light_enabled(true);
		tester.set_viewer_requires_meshes(false);
		// Lighting tasks are not counted by `wait_until_idle`
		const auto wait_until_lit = [&tester]() {
			for (unsigned int i = 0; i < 4; ++i) {
				tester.run_tasks();
				tester.wait_until_idle();
			}
		};
		wait_until_lit();
		ZN_TEST_ASSERT(tester.are_only_bounds_loaded(1));

		tester.set_viewer_requires_meshes(true);
		tester.set_bounds(large_bounds);
		tester.process_terrain();
		tester.run_tasks();
		// The other blocks load now, and will be lit in the next update
		VoxelEngine::get_singleton().process();
		ZN_TEST_ASSERT(tester.get_data().get_block_count() == tester.get_block_count());
		tester.set_bounds(small_bounds);
		wait_until_lit();
		check_loaded_and_meshed(tester, 1);

		// Larger bounds again
		tester.set_bounds(large_bounds);
		wait_until_lit();
		check_loaded_and_meshed(tester, 1);
	}
}

void test_dropped_mesh_tasks_grown_bounds_leave_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const bool full_load : { false, true }) {
			test_grown_bounds_leave(*tree, TERRAIN_CLIPBOX, 1, full_load);
			test_grown_bounds_leave(*tree, TERRAIN_CLIPBOX, 2, full_load);
		}
	}
}

void test_dropped_mesh_tasks_leave_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_leave(*tree, TERRAIN_CLIPBOX, false);
	}
}

void test_dropped_mesh_tasks_leave_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_leave(*tree, TERRAIN_CLIPBOX, true);
	}
}

void test_dropped_mesh_tasks_leave_after_edit_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const unsigned int lod_count : { 1, 2, 3 }) {
			test_leave_after_edit(*tree, TERRAIN_CLIPBOX, lod_count);
		}
	}
}

void test_dropped_mesh_tasks_grown_bounds_leave_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const bool full_load : { false, true }) {
			test_grown_bounds_leave(*tree, TERRAIN_OCTREE, 1, full_load);
			test_grown_bounds_leave(*tree, TERRAIN_OCTREE, 2, full_load);
		}
	}
}

void test_dropped_mesh_tasks_leave_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_leave(*tree, TERRAIN_OCTREE, false);
	}
}

void test_dropped_mesh_tasks_leave_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_leave(*tree, TERRAIN_OCTREE, true);
	}
}

void test_dropped_mesh_tasks_leave_after_edit_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const unsigned int lod_count : { 1, 2, 3 }) {
			test_leave_after_edit(*tree, TERRAIN_OCTREE, lod_count);
		}
	}
}

void test_dropped_mesh_tasks_edit_behind_viewer_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_edit_behind_viewer_octree(*tree, 2);
		test_edit_behind_viewer_octree(*tree, 3);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_leave_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const unsigned int lod_count : { 2, 3 }) {
			test_mesh_block_size_change_leave_octree(*tree, lod_count, false);
			test_mesh_block_size_change_leave_octree(*tree, lod_count, true);
		}
	}
}

void test_dropped_mesh_tasks_join_behind_viewer_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		const Box3i bounds(Vector3i(-16, -8, -8), Vector3i(64, 16, 16));
		test_join_behind_viewer_octree(*tree, bounds, 16, 256.f);
		test_join_behind_viewer_octree(*tree, bounds, 32, 320.f);
		// The bounds end between the area where voxels are usually kept and the one where meshes are kept
		const Box3i bounds_behind_viewer(Vector3i(-16, -8, -8), Vector3i(24, 16, 16));
		test_join_behind_viewer_octree(*tree, bounds_behind_viewer, 32, 384.f);
	}
}

void test_dropped_mesh_tasks_move_in_last_lod_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const unsigned int lod_count : { 1, 2, 3 }) {
			test_move_in_last_lod_octree(*tree, lod_count, 16);
			test_move_in_last_lod_octree(*tree, lod_count, 32);
		}
	}
}

// In full load mode, voxels outside the bounds remain loaded, but have no mesh
void test_dropped_mesh_tasks_bounds_change_full_load() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i saved_block(2, 1, 1);
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		save_filled_block(**stream, saved_block, 1);
		const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
		DroppedMeshTester tester(*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
		tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
		tester.mesher->check_neighbor = true;
		tester.set_full_load_mode_enabled(true);
		for (const int size_x : { 2, 4, 1, 4 }) {
			tester.set_bounds(Box3i(Vector3i(), Vector3i(size_x, 4, 4)));
			tester.process_terrain();
			tester.run_tasks();
			tester.wait_until_idle();
			ZN_TEST_ASSERT(tester.is_meshed());
			ZN_TEST_ASSERT(tester.get_data().has_block(saved_block, 0));
			const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(0);
			ZN_TEST_ASSERT(contains(visible_blocks, saved_block) == (size_x == 4));
			ZN_TEST_ASSERT(contains(visible_blocks, saved_block - Vector3i(1, 0, 0)) == (size_x >= 2));
		}
	}
}

void test_dropped_mesh_tasks_bounds_change_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds_change(*tree, TERRAIN_CLIPBOX, BOUNDS_LOD_COUNT, true);
	}
}

void test_dropped_mesh_tasks_bounds_change_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_bounds_change(*tree, TERRAIN_OCTREE, 1, true);
		test_bounds_change(*tree, TERRAIN_OCTREE, BOUNDS_LOD_COUNT, true);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesh_block_size_change(*tree, TERRAIN_CLIPBOX, false);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesh_block_size_change(*tree, TERRAIN_OCTREE, false);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesh_block_size_change(*tree, TERRAIN_CLIPBOX, true);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesh_block_size_change(*tree, TERRAIN_OCTREE, true);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_two_viewers_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		for (const bool while_loading : { false, true }) {
			test_mesh_block_size_change_two_viewers(*tree, true, while_loading);
			test_mesh_block_size_change_two_viewers(*tree, false, while_loading);
		}
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_while_meshing_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesh_block_size_change_while_meshing(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_mesh_block_size_change_while_meshing_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_mesh_block_size_change_while_meshing(*tree, TERRAIN_OCTREE);
	}
}

void test_dropped_mesh_tasks_unsaved_edits_outside_bounds_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_unsaved_edits_outside_bounds(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_unsaved_edits_outside_bounds_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_unsaved_edits_outside_bounds(*tree, TERRAIN_OCTREE);
	}
}

// Bounds are rounded again when the LOD count changes
void test_dropped_mesh_tasks_lod_count_change_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_lod_count_change(*tree, TERRAIN_CLIPBOX);
	}
}

void test_dropped_mesh_tasks_lod_count_change_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_lod_count_change(*tree, TERRAIN_OCTREE);
	}
}

// Blocks that were loading when the LOD count changes are requested again, and unload when the viewer leaves
void test_dropped_mesh_tasks_lod_count_raised_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_lod_count_change_while_loading(*tree, TERRAIN_CLIPBOX, 1, 2);
	}
}

void test_dropped_mesh_tasks_lod_count_lowered_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_lod_count_change_while_loading(*tree, TERRAIN_CLIPBOX, 2, 1);
	}
}

void test_dropped_mesh_tasks_lod_count_raised_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_lod_count_change_while_loading(*tree, TERRAIN_OCTREE, 1, 2);
	}
}

void test_dropped_mesh_tasks_lod_count_lowered_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_lod_count_change_while_loading(*tree, TERRAIN_OCTREE, 2, 1);
	}
}

// In full load mode, saved blocks are loaded all at once. They must load again when the LOD count changes, also if they
// were still loading.
void test_dropped_mesh_tasks_lod_count_change_full_load() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i saved_block(1, 1, 1);
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels.create(Vector3iUtil::create(BLOCK_SIZE));
		voxels.fill(1, VoxelBuffer::CHANNEL_TYPE);
		VoxelStream::VoxelQueryData query{ voxels, saved_block, 0, VoxelStream::RESULT_ERROR };
		stream->save_voxel_block(query);

		const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
		DroppedMeshTester tester(*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
		tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
		tester.set_full_load_mode_enabled(true);
		for (const unsigned int lod_count : { 2, 1 }) {
			// The first time, blocks are still loading
			tester.set_lod_count(lod_count);
			tester.process_terrain();
			tester.run_tasks();
			tester.wait_until_idle();
			const StdVector<Vector3i> visible_blocks = tester.get_visible_blocks(0);
			ZN_TEST_ASSERT(visible_blocks.size() == 1 && visible_blocks[0] == saved_block);
		}
	}
}

// In full load mode, edits whose save is still in progress are not replaced with the older voxels of the stream
void test_dropped_mesh_tasks_lod_count_change_full_load_while_saving() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		test_restart_full_load_unsaved(*tree, type, RESTART_LOD_COUNT, true, false);
		test_restart_full_load_unsaved(*tree, type, RESTART_LOD_COUNT, false, false);
	}
}

// The same with edits that could not be saved
void test_dropped_mesh_tasks_lod_count_change_full_load_failed_save() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		test_restart_full_load_unsaved(*tree, type, RESTART_LOD_COUNT, true, true);
		test_restart_full_load_unsaved(*tree, type, RESTART_LOD_COUNT, false, true);
	}
}

// Edits being saved are not lost when the terrain restarts with the same stream
void test_dropped_mesh_tasks_restart_while_saving() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_restart_unsaved(*tree, false);
	}
}

// The same with edits that could not be saved
void test_dropped_mesh_tasks_restart_failed_save() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_restart_unsaved(*tree, true);
	}
}

// The same when all blocks are loaded at once, and the stream returns their old version
void test_dropped_mesh_tasks_restart_full_load_old_content() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const RestartType type : { RESTART_GENERATOR, RESTART_STREAM, RESTART_FORMAT }) {
		for (const bool fail_save : { false, true }) {
			test_restart_full_load_unsaved(*tree, TERRAIN_OCTREE, type, true, fail_save);
			test_restart_full_load_unsaved(*tree, TERRAIN_OCTREE, type, false, fail_save);
		}
	}
}

// Edits that are not saved are also kept when full load mode is turned on or off
void test_dropped_mesh_tasks_restart_full_load_mode_change() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const LoadMode mode : { LOAD_MODE_OCTREE, LOAD_MODE_CLIPBOX, LOAD_MODE_FULL }) {
		for (const bool fail_save : { false, true }) {
			UnsavedEditTester t(*tree, mode, fail_save);
			t.tester.set_full_load_mode_enabled(mode != LOAD_MODE_FULL);
			t.finish_loading();
			t.check_voxels(1);
		}
	}
}

// Blocks of LODs that don't exist when the terrain restarts are kept for when they exist again
void test_dropped_mesh_tasks_restart_with_fewer_lods() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const LoadMode mode : { LOAD_MODE_OCTREE, LOAD_MODE_CLIPBOX, LOAD_MODE_FULL }) {
		UnsavedEditTester t(*tree, mode, true);
		t.tester.set_lod_count(1);
		t.tester.restart_stream();
		t.tester.set_lod_count(UnsavedEditTester::LOD_COUNT);
		t.finish_loading();
		t.check_voxels(1);
	}
}

// The terrain forgets its copies when it is told that saves requested before it restarted are done
void test_dropped_mesh_tasks_restart_releases_saved_blocks() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const LoadMode mode : { LOAD_MODE_OCTREE, LOAD_MODE_CLIPBOX, LOAD_MODE_FULL }) {
		for (const RestartType restart_type : { RESTART_GENERATOR, RESTART_STREAM }) {
			UnsavedEditTester t(*tree, mode, false);
			restart(t.tester, restart_type);
			t.finish_loading();
			t.stream->load_old_blocks = false;
			t.stream->old_content = Ref<VoxelStreamMemory>();
			t.check_saved(true);

			// If a copy was still there, its block would not come from the stream
			for (unsigned int lod_index = 0; lod_index < UnsavedEditTester::LOD_COUNT; ++lod_index) {
				save_filled_block(**t.stream, Vector3i(), 5, lod_index);
			}
			t.tester.restart_stream();
			t.finish_loading();
			t.check_voxels(5);
		}
	}
}

// Edits that are not saved in a stream must not appear with another one, nor be written to it
void test_dropped_mesh_tasks_unsaved_edits_do_not_go_to_another_stream() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i other_voxel(10, 10, 10);
	for (const LoadMode mode : { LOAD_MODE_OCTREE, LOAD_MODE_CLIPBOX, LOAD_MODE_FULL }) {
		for (const bool fail_save : { false, true }) {
			UnsavedEditTester t(*tree, mode, fail_save);
			t.tester.restart_stream();

			Ref<FullLoadStream> other_stream(memnew(FullLoadStream));
			t.tester.set_stream(other_stream);
			t.finish_loading();
			t.check_voxels(0);
			t.stream->load_old_blocks = false;
			t.stream->old_content = Ref<VoxelStreamMemory>();
			// Saves that were already requested still go to their own stream
			t.check_saved(!fail_save);

			t.tester.edit_voxel(other_voxel, 2);
			t.tester.save_modified_blocks();
			t.finish_loading();
			for (unsigned int lod_index = 0; lod_index < UnsavedEditTester::LOD_COUNT; ++lod_index) {
				ZN_TEST_ASSERT(is_voxel_saved(**other_stream, other_voxel, lod_index));
				ZN_TEST_ASSERT(!is_voxel_saved(**other_stream, UnsavedEditTester::EDITED_VOXEL, lod_index));
			}

			// The copies are gone, not only hidden
			t.tester.set_stream(t.stream);
			t.finish_loading();
			t.check_voxels(fail_save ? 0 : 1);
		}
	}
}

// An update task that was queued before the stream or generator changed, and runs after, does nothing. It would work
// with the previous stream: save blocks to it, and request blocks from it that never arrive.
void test_dropped_mesh_tasks_restart_before_queued_update() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const unsigned int lod_count = 2;
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		for (const bool change_stream : { true, false }) {
			Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
			Ref<VoxelStreamMemory> other_stream(memnew(VoxelStreamMemory));
			for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
				save_filled_block(**stream, Vector3i(), 1, lod_index);
				save_filled_block(**other_stream, Vector3i(), 2, lod_index);
			}
			DroppedMeshTester tester(
					*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, get_center(BOUNDS_IN_BLOCKS), lod_count, stream
			);
			tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
			tester.release_threads();
			tester.wait_until_idle();
			ZN_TEST_ASSERT(tester.get_voxel_at_lod(Vector3i(), 0) == 1);

			// The task can't start until threads are released
			tester.block_threads();
			tester.set_threaded_update_enabled(true);
			tester.process_terrain();
			if (change_stream) {
				tester.set_stream(other_stream);
			} else {
				tester.change_generator();
			}
			tester.run_tasks();
			tester.set_threaded_update_enabled(false);
			tester.wait_until_idle();

			check_loaded_and_meshed(tester, lod_count);
			for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
				ZN_TEST_ASSERT(tester.get_voxel_at_lod(Vector3i(), lod_index) == (change_stream ? 2 : 1));
			}
		}
	}
}

namespace {

// Settings of `VoxelLodTerrain` that must not change while an update runs
enum QueuedUpdateChange { //
	CHANGE_VIEW_DISTANCE,
	CHANGE_LOD_DISTANCE,
	CHANGE_SECONDARY_LOD_DISTANCE,
	CHANGE_LOD_COUNT,
	CHANGE_BOUNDS,
	CHANGE_MESH_BLOCK_SIZE,
	CHANGE_MESHER,
	CHANGE_GENERATOR,
	CHANGE_STREAM,
	CHANGE_FORMAT,
	CHANGE_STREAMING_SYSTEM,
	CHANGE_FULL_LOAD_MODE,
	CHANGE_NORMALMAP_GENERATOR,
	CHANGE_THREADED_UPDATE,
	// These don't change settings, but use the same data as the update
	CHANGE_RESTART,
	CHANGE_REMESH,
	CHANGE_SAVE,
	CHANGE_GET_OCTREES,
	CHANGE_COUNT
};

void change_setting(DroppedMeshTester &tester, const QueuedUpdateChange change) {
	VoxelLodTerrain &terrain = tester.get_lod_terrain();
	switch (change) {
		case CHANGE_VIEW_DISTANCE:
			terrain.set_view_distance(BOUNDS_VIEW_DISTANCE + 16);
			break;
		case CHANGE_LOD_DISTANCE:
			tester.set_lod_distance(BOUNDS_LOD_DISTANCE - 16.f);
			break;
		case CHANGE_SECONDARY_LOD_DISTANCE:
			terrain.set_secondary_lod_distance(BOUNDS_LOD_DISTANCE);
			break;
		case CHANGE_LOD_COUNT:
			tester.set_lod_count(1);
			break;
		case CHANGE_BOUNDS:
			tester.set_bounds(Box3i(Vector3i(), Vector3i(8, 4, 4)));
			break;
		case CHANGE_MESH_BLOCK_SIZE:
			tester.set_mesh_block_size(32);
			break;
		case CHANGE_MESHER:
			tester.change_mesher();
			break;
		case CHANGE_GENERATOR:
			tester.change_generator();
			break;
		case CHANGE_STREAM:
			tester.set_stream(Ref<VoxelStream>(memnew(VoxelStreamMemory)));
			break;
		case CHANGE_FORMAT:
			tester.change_format();
			break;
		case CHANGE_STREAMING_SYSTEM:
			tester.change_streaming_system();
			break;
		case CHANGE_FULL_LOAD_MODE:
			tester.set_full_load_mode_enabled(true);
			break;
		case CHANGE_NORMALMAP_GENERATOR:
			terrain.set_normalmap_generator_override(tester.generator);
			break;
		case CHANGE_THREADED_UPDATE:
			tester.set_threaded_update_enabled(false);
			break;
		case CHANGE_RESTART:
			tester.restart_stream();
			break;
		case CHANGE_REMESH:
			tester.remesh_all_blocks();
			break;
		case CHANGE_SAVE:
			tester.save_modified_blocks();
			break;
		case CHANGE_GET_OCTREES:
			terrain.debug_get_octree_positions();
			break;
		default:
			ZN_TEST_ASSERT(false);
			break;
	}
}

// The queued update runs while the terrain restarts, if it still can
void test_queued_update_restart(SceneTree &tree, const TerrainType type, const bool full_load) {
	for (const QueuedUpdateChange change :
		 { CHANGE_RESTART, CHANGE_FORMAT, CHANGE_STREAMING_SYSTEM, CHANGE_FULL_LOAD_MODE }) {
		if (full_load && change == CHANGE_FULL_LOAD_MODE) {
			// Already enabled
			continue;
		}
		Ref<InterruptingStream> stream(memnew(InterruptingStream));
		BOUNDS_IN_BLOCKS.for_each_cell([&stream](const Vector3i position) { //
			save_filled_block(**stream, position, 1);
		});
		DroppedMeshTester tester(
				tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, get_center(BOUNDS_IN_BLOCKS), 1, stream
		);
		tester.set_full_load_mode_enabled(full_load);
		tester.release_threads();
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, 1);

		tester.block_threads();
		tester.set_threaded_update_enabled(true);
		tester.process_terrain();
		stream->tester_to_run = &tester;
		change_setting(tester, change);
		ZN_TEST_ASSERT(stream->tester_to_run == nullptr);
		tester.set_threaded_update_enabled(false);
		tester.wait_until_idle();

		check_loaded_and_meshed(tester, 1);
		ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == tester.get_block_count());

		if (!full_load && change != CHANGE_FULL_LOAD_MODE) {
			// Viewers were counted once
			tester.set_viewer_position(AWAY_POSITION);
			tester.wait_until_idle();
			ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
		}
	}
}

} // namespace

// After a setting changed, no update task is left that could run at the same time as the change, even if the thread
// pool is busy
void test_dropped_mesh_tasks_queued_update_settings() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		for (unsigned int change = 0; change < CHANGE_COUNT; ++change) {
			DroppedMeshTester tester(
					*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, get_center(BOUNDS_IN_BLOCKS), 2
			);
			tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
			// Threads are still blocked
			tester.set_threaded_update_enabled(true);
			tester.process_terrain();
			ZN_TEST_ASSERT(tester.has_update_task());
			change_setting(tester, static_cast<QueuedUpdateChange>(change));
			ZN_TEST_ASSERT(!tester.has_update_task());

			// The task is still in the queue. It must do nothing, also if another one was queued after it.
			tester.process_terrain();
			tester.run_tasks();
			ZN_TEST_ASSERT(!tester.has_update_task());
			tester.set_threaded_update_enabled(false);
			tester.wait_until_idle();
			if (change == CHANGE_FULL_LOAD_MODE) {
				// There is no stream to load blocks from
				ZN_TEST_ASSERT(tester.is_meshed(0));
			} else {
				check_loaded_and_meshed(tester, change == CHANGE_LOD_COUNT ? 1 : 2);
			}
		}
	}
}

void test_dropped_mesh_tasks_queued_update_mesh_block_size() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		DroppedMeshTester tester(*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, get_center(BOUNDS_IN_BLOCKS));
		tester.generator->value = 1;
		tester.release_threads();
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == 4 * 4 * 4);

		tester.block_threads();
		tester.set_threaded_update_enabled(true);
		tester.process_terrain();
		tester.set_mesh_block_size(32);
		tester.run_tasks();
		tester.set_threaded_update_enabled(false);
		tester.wait_until_idle();
		check_loaded_and_meshed(tester, 1);
		ZN_TEST_ASSERT(tester.get_visible_blocks(0).size() == 2 * 2 * 2);
	}
}

void test_dropped_mesh_tasks_queued_update_restart_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_queued_update_restart(*tree, TERRAIN_OCTREE, false);
		test_queued_update_restart(*tree, TERRAIN_OCTREE, true);
	}
}

void test_dropped_mesh_tasks_queued_update_restart_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_queued_update_restart(*tree, TERRAIN_CLIPBOX, false);
		test_queued_update_restart(*tree, TERRAIN_CLIPBOX, true);
	}
}

// Destroying a terrain doesn't wait for the update task, and doesn't request anything
void test_dropped_mesh_tasks_queued_update_destroyed_terrain() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	// `VoxelEngine` waits for all tasks when the last terrain is destroyed
	VoxelLodTerrain *other_terrain = memnew(VoxelLodTerrain);
	for (const TerrainType type : { TERRAIN_OCTREE, TERRAIN_CLIPBOX }) {
		// With a stream, the first update requests blocks
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		DroppedMeshTester tester(
				*tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, get_center(BOUNDS_IN_BLOCKS), 1, stream
		);
		// Threads are still blocked
		tester.set_threaded_update_enabled(true);
		tester.process_terrain();
		ZN_TEST_ASSERT(tester.has_update_task());
		const unsigned int task_count = VoxelEngine::get_singleton().get_stats().general.tasks;
		tester.destroy_terrain();
		ZN_TEST_ASSERT(VoxelEngine::get_singleton().get_stats().general.tasks == task_count);
		tester.run_tasks();
		ZN_TEST_ASSERT(tester.generator->count == 0);
	}
	memdelete(other_terrain);
}

// Bounds don't depend on the order in which properties are set, for example when a scene loads. Saving and loading a
// scene, which stores the rounded bounds, doesn't change them.
void test_dropped_mesh_tasks_lod_count_and_bounds_order() {
	const Box3i bounds(Vector3i(20, 0, -40), Vector3i(20, 40, 70));

	struct Case {
		int lod_count;
		int mesh_block_size;
		Box3i expected_bounds;
	};
	const Case cases[] = {
		{ 1, 16, Box3i(Vector3i(16, 0, -48), Vector3i(32, 48, 80)) },
		{ 2, 16, Box3i(Vector3i(0, 0, -64), Vector3i(64, 64, 96)) },
		{ 1, 32, Box3i(Vector3i(0, 0, -64), Vector3i(64, 64, 96)) },
		{ 6, 32, Box3i(Vector3i(0, 0, -1024), Vector3i(2048, 1024, 2048)) },
	};
	for (const Case &c : cases) {
		Box3i bounds_to_set = bounds;
		// The second time, use the result of the first, as if the scene was saved and loaded
		for (unsigned int pass = 0; pass < 2; ++pass) {
			for (unsigned int order = 0; order < 3; ++order) {
				VoxelLodTerrain *terrain = memnew(VoxelLodTerrain);
				for (unsigned int i = 0; i < 3; ++i) {
					switch ((order + i) % 3) {
						case 0:
							terrain->set_voxel_bounds(bounds_to_set);
							break;
						case 1:
							terrain->set_lod_count(c.lod_count);
							break;
						default:
							terrain->set_mesh_block_size(c.mesh_block_size);
							break;
					}
				}
				const Box3i result = terrain->get_voxel_bounds();
				memdelete(terrain);
				ZN_TEST_ASSERT(result == c.expected_bounds);
			}
			bounds_to_set = c.expected_bounds;
		}
	}
}

// `VoxelData` looks for missing blocks inside the bounds only, in every LOD
void test_dropped_mesh_tasks_bounds_missing_blocks() {
	for (const Box3i bounds : { BOUNDS_AROUND_ORIGIN, BOUNDS_ABOVE_ORIGIN, BOUNDS_FAR_FROM_ORIGIN }) {
		VoxelData data;
		data.set_lod_count(BOUNDS_LOD_COUNT);
		data.set_bounds(Box3i(bounds.position * BLOCK_SIZE, bounds.size * BLOCK_SIZE));
		for (unsigned int lod_index = 0; lod_index < BOUNDS_LOD_COUNT; ++lod_index) {
			const Box3i expected_box = bounds.downscaled(1 << lod_index);
			StdVector<Vector3i> missing_blocks;
			data.get_missing_blocks(expected_box.padded(1), lod_index, missing_blocks);
			ZN_TEST_ASSERT(missing_blocks.size() == Vector3iUtil::get_volume_u64(expected_box.size));
			for (const Vector3i position : missing_blocks) {
				ZN_TEST_ASSERT(expected_box.contains(position));
			}
		}
	}
}

// With a single LOD, blocks can be within view distance but further than the distance where tasks used to be dropped
void test_dropped_mesh_tasks_far_lod_block() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3 viewer_position(450, 8, 8);
	DroppedMeshTester tester(*tree, TERRAIN_OCTREE, BOUNDS_IN_BLOCKS, 512, viewer_position);
	tester.process_terrain();
	tester.process_terrain();
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	ZN_TEST_ASSERT(tester.mesher->count == tester.get_block_count());
}

namespace {

// Positions for terrains with 2 LODs and `BOUNDS_IN_BLOCKS`. In both, LOD 0 is unloaded and LOD 1 remains in range, but
// only from the second one, LOD 1 is further than the distance where tasks without a cancellation token are dropped.
const unsigned int FAR_VIEW_DISTANCE = 512;
const Vector3 FAR_PARENT_LOD_POSITION(505, 8, 8);
const unsigned int LOD1_BLOCK_COUNT = 2 * 2 * 2;

} // namespace

// With clipbox streaming, a parent LOD that was edited while it was hidden is updated when it gets shown again
void test_dropped_mesh_tasks_far_parent_lod_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	DroppedMeshTester tester(*tree, TERRAIN_CLIPBOX, BOUNDS_IN_BLOCKS, FAR_VIEW_DISTANCE, NEAR_POSITION, 2);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed(0));
	ZN_TEST_ASSERT(tester.is_meshed(1));

	// Only updates LOD 0, which is the one shown
	tester.remesh_all_blocks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed(0));
	ZN_TEST_ASSERT(!tester.is_meshed(1));
	const unsigned int mesh_count = tester.mesher->count;

	tester.block_threads();
	tester.set_viewer_position(PARENT_LOD_POSITION);
	tester.process_terrain();
	// Tasks see the viewer move, but the terrain does not
	tester.set_viewer_position(FAR_PARENT_LOD_POSITION);
	VoxelEngine::get_singleton().sync_viewers_task_priority_data();
	tester.run_tasks();

	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed(1));
	ZN_TEST_ASSERT(tester.mesher->count == mesh_count + LOD1_BLOCK_COUNT);
}

// With clipbox streaming, a parent LOD can be shown before its first mesh was requested. Its first request can then
// come from an update of the whole terrain.
void test_dropped_mesh_tasks_remesh_while_loading_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	// Blocks load in threads if there is a stream
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	DroppedMeshTester tester(*tree, TERRAIN_CLIPBOX, BOUNDS_IN_BLOCKS, FAR_VIEW_DISTANCE, NEAR_POSITION, 2, stream);
	tester.process_terrain();
	tester.set_viewer_position(PARENT_LOD_POSITION);
	tester.process_terrain();
	tester.remesh_all_blocks();
	tester.process_terrain();
	// Tasks see the viewer move, but the terrain does not
	tester.set_viewer_position(FAR_PARENT_LOD_POSITION);
	VoxelEngine::get_singleton().sync_viewers_task_priority_data();
	tester.run_tasks();

	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed(1));
}

namespace {

enum UpdateType { //
	UPDATE_NONE,
	UPDATE_REMESH_ALL,
	UPDATE_GENERATED_AREA,
	UPDATE_MESHER_CHANGE,
	UPDATE_REMESH_ALL_AND_MESHER_CHANGE
};

// All meshes are updated while voxels are loading. LOD 1 is already shown then, if clipbox streaming is used. In the
// end, meshes must show the saved voxels, and none must be made before its voxels are loaded.
void test_saved_voxels(SceneTree &tree, const TerrainType type, const UpdateType update, const bool leave = false) {
	const Vector3i saved_block(1, 1, 1);
	for (const bool has_saved_block : { true, false }) {
		// Blocks load in threads if there is a stream
		Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
		if (has_saved_block) {
			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels.create(Vector3iUtil::create(BLOCK_SIZE));
			voxels.fill(1, VoxelBuffer::CHANNEL_TYPE);
			VoxelStream::VoxelQueryData query{ voxels, saved_block, 1, VoxelStream::RESULT_ERROR };
			stream->save_voxel_block(query);
		}

		DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, FAR_VIEW_DISTANCE, NEAR_POSITION, 2, stream);
		tester.process_terrain();
		tester.set_viewer_position(PARENT_LOD_POSITION);
		tester.process_terrain();

		Ref<CountingMesher> old_mesher = tester.mesher;
		if (update == UPDATE_REMESH_ALL || update == UPDATE_REMESH_ALL_AND_MESHER_CHANGE) {
			tester.remesh_all_blocks();
			tester.process_terrain();
		}
		if (update == UPDATE_GENERATED_AREA) {
			tester.update_generated_area();
			tester.process_terrain();
		}
		if (update == UPDATE_MESHER_CHANGE || update == UPDATE_REMESH_ALL_AND_MESHER_CHANGE) {
			tester.change_mesher();
			tester.process_terrain();
		}
		const int early_meshing_tasks = VoxelEngine::get_singleton().get_stats().meshing_tasks;

		if (leave) {
			// Loading is cancelled
			tester.set_viewer_position(AWAY_POSITION);
			tester.process_terrain();
			tester.run_tasks();
			tester.wait_until_idle();
			ZN_TEST_ASSERT(!tester.is_meshed(1));
			tester.set_viewer_position(PARENT_LOD_POSITION);
		}

		tester.run_tasks();
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.is_meshed(1));
		StdVector<Vector3i> expected_positions;
		if (has_saved_block) {
			expected_positions.push_back(saved_block);
		}
		ZN_TEST_ASSERT(tester.get_visible_blocks(1) == expected_positions);
		ZN_TEST_ASSERT(early_meshing_tasks == 0);
		// Once each
		ZN_TEST_ASSERT(tester.mesher->count == LOD1_BLOCK_COUNT);
		ZN_TEST_ASSERT(old_mesher == tester.mesher || old_mesher->count == 0);
	}
}

} // namespace

void test_dropped_mesh_tasks_saved_voxels_remesh_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_saved_voxels(*tree, TERRAIN_CLIPBOX, UPDATE_NONE);
		test_saved_voxels(*tree, TERRAIN_CLIPBOX, UPDATE_REMESH_ALL);
	}
}

void test_dropped_mesh_tasks_saved_voxels_generated_area_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_saved_voxels(*tree, TERRAIN_CLIPBOX, UPDATE_GENERATED_AREA);
	}
}

void test_dropped_mesh_tasks_saved_voxels_mesher_change_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_saved_voxels(*tree, TERRAIN_CLIPBOX, UPDATE_MESHER_CHANGE);
	}
}

void test_dropped_mesh_tasks_saved_voxels_remesh_and_mesher_change_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_saved_voxels(*tree, TERRAIN_CLIPBOX, UPDATE_REMESH_ALL_AND_MESHER_CHANGE);
	}
}

void test_dropped_mesh_tasks_saved_voxels_leave_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_saved_voxels(*tree, TERRAIN_CLIPBOX, UPDATE_REMESH_ALL, true);
	}
}

void test_dropped_mesh_tasks_saved_voxels_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_saved_voxels(*tree, TERRAIN_OCTREE, UPDATE_REMESH_ALL);
		test_saved_voxels(*tree, TERRAIN_OCTREE, UPDATE_GENERATED_AREA);
		test_saved_voxels(*tree, TERRAIN_OCTREE, UPDATE_MESHER_CHANGE);
		test_saved_voxels(*tree, TERRAIN_OCTREE, UPDATE_REMESH_ALL_AND_MESHER_CHANGE);
	}
}

// With octree streaming, blocks can be removed in the same update that would request their dropped mesh again. If that
// goes wrong, errors are printed, which makes the test run fail.
void test_dropped_mesh_tasks_leave_after_drop_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	DroppedMeshTester tester(*tree, TERRAIN_OCTREE, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());

	tester.block_threads();
	tester.remesh_all_blocks();
	tester.process_terrain();
	tester.set_viewer_position(AWAY_POSITION);
	VoxelEngine::get_singleton().sync_viewers_task_priority_data();
	tester.run_tasks();
	// The terrain receives the dropped tasks before it sees the viewer move
	VoxelEngine::get_singleton().process();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(!tester.is_meshed());

	tester.set_viewer_position(NEAR_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
}

// With clipbox streaming, all mesh tasks of a block are cancelled when it is removed, not only the last one
void test_dropped_mesh_tasks_leave_after_updates_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	DroppedMeshTester tester(*tree, TERRAIN_CLIPBOX, BOUNDS_IN_BLOCKS, VIEW_DISTANCE, NEAR_POSITION);
	tester.release_threads();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());
	const unsigned int mesh_count = tester.mesher->count;

	tester.block_threads();
	for (unsigned int i = 0; i < 2; ++i) {
		tester.remesh_all_blocks();
		tester.process_terrain();
	}
	tester.set_viewer_position(AWAY_POSITION);
	tester.process_terrain();
	tester.run_tasks();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.mesher->count == mesh_count);
}

namespace {

// The update task and the result of a load, which the main thread applies, both change blocks. Runs one of them in the
// middle of the other, where the locks allow it.
class LoadingInterrupter {
public:
	typedef VoxelLodTerrainUpdateData::LoadingTestHook Hook;

	LoadingInterrupter(DroppedMeshTester &tester, const Hook::Step step) : _tester(tester), _step(step) {
		tester.set_loading_test_hook(Hook{ on_step, this });
	}

	~LoadingInterrupter() {
		_tester.set_loading_test_hook(Hook());
	}

	bool was_reached() const {
		return _reached;
	}

private:
	static void on_step(void *context, const Hook::Step step, const BinaryMutex &loading_blocks_mutex) {
		LoadingInterrupter &self = *static_cast<LoadingInterrupter *>(context);
		if (step != self._step || self._reached) {
			return;
		}
		self._reached = true;
		// What the other thread would find
		bool can_run = false;
		std::thread other_thread([&loading_blocks_mutex, &can_run]() {
			if (loading_blocks_mutex.try_lock()) {
				loading_blocks_mutex.unlock();
				can_run = true;
			}
		});
		other_thread.join();
		if (!can_run) {
			return;
		}
		if (step == Hook::STEP_APPLY_RESPONSE) {
			// The update task waits in the queue. Runs it until the end.
			self._tester.run_tasks();
		} else {
			// The update runs in this thread, results of loads are waiting. Nothing is locked, so this is the same as
			// applying them in another thread.
			VoxelEngine::get_singleton().process();
		}
	}

	DroppedMeshTester &_tester;
	const Hook::Step _step;
	bool _reached = false;
};

void test_viewer_change_while_applying_load(
		SceneTree &tree,
		const TerrainType type,
		const LoadingInterrupter::Hook::Step step,
		// If false, the only viewer leaves
		const bool second_viewer_joins
) {
	Ref<VoxelStreamMemory> stream(memnew(VoxelStreamMemory));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(tree, type, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.process_terrain();
	tester.process_terrain();
	// All blocks are loaded, but the main thread doesn't know it yet
	tester.run_tasks();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);

	if (second_viewer_joins) {
		tester.add_second_viewer(viewer_position, BOUNDS_VIEW_DISTANCE);
	} else {
		tester.set_viewer_position(AWAY_POSITION);
	}
	{
		LoadingInterrupter interrupter(tester, step);
		if (step == LoadingInterrupter::Hook::STEP_APPLY_RESPONSE) {
			tester.block_threads();
			tester.set_threaded_update_enabled(true);
			tester.process_terrain();
			VoxelEngine::get_singleton().process();
			tester.run_tasks();
			tester.set_threaded_update_enabled(false);
		} else {
			tester.process_terrain();
		}
		ZN_TEST_ASSERT(interrupter.was_reached());
	}
	tester.wait_until_idle();

	if (second_viewer_joins) {
		ZN_TEST_ASSERT(tester.are_only_bounds_loaded(1));
		tester.set_viewer_position(AWAY_POSITION);
		tester.wait_until_idle();
		// The second viewer still needs them
		ZN_TEST_ASSERT(tester.are_only_bounds_loaded(1));
		tester.set_second_viewer_position(AWAY_POSITION);
		tester.wait_until_idle();
	}
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);

	// Also after coming back
	tester.set_viewer_position(viewer_position);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(1));
	tester.set_viewer_position(AWAY_POSITION);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
}

} // namespace

void test_dropped_mesh_tasks_leave_while_applying_load_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_change_while_applying_load(
				*tree, TERRAIN_CLIPBOX, LoadingInterrupter::Hook::STEP_APPLY_RESPONSE, false
		);
	}
}

void test_dropped_mesh_tasks_leave_while_applying_load_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_change_while_applying_load(
				*tree, TERRAIN_OCTREE, LoadingInterrupter::Hook::STEP_APPLY_RESPONSE, false
		);
	}
}

void test_dropped_mesh_tasks_apply_load_while_leaving_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_change_while_applying_load(*tree, TERRAIN_CLIPBOX, LoadingInterrupter::Hook::STEP_UNVIEW, false);
	}
}

void test_dropped_mesh_tasks_join_while_applying_load_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_change_while_applying_load(
				*tree, TERRAIN_CLIPBOX, LoadingInterrupter::Hook::STEP_APPLY_RESPONSE, true
		);
	}
}

void test_dropped_mesh_tasks_apply_load_while_joining_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_viewer_change_while_applying_load(*tree, TERRAIN_CLIPBOX, LoadingInterrupter::Hook::STEP_VIEW, true);
	}
}

// Octrees request blocks they miss. If the blocks finish loading at that moment, they must not be loaded again.
void test_dropped_mesh_tasks_apply_load_while_requesting_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<CountingStream> stream(memnew(CountingStream));
	const Vector3 viewer_position = get_center(BOUNDS_IN_BLOCKS);
	DroppedMeshTester tester(*tree, TERRAIN_OCTREE, BOUNDS_IN_BLOCKS, BOUNDS_VIEW_DISTANCE, viewer_position, 1, stream);
	tester.set_lod_distance(BOUNDS_LOD_DISTANCE);
	tester.process_terrain();
	tester.process_terrain();
	// Blocks are loaded, but the main thread doesn't know it yet
	tester.run_tasks();
	ZN_TEST_ASSERT(tester.get_data().get_block_count() == 0);
	{
		LoadingInterrupter interrupter(tester, LoadingInterrupter::Hook::STEP_REQUEST_MISSING);
		tester.process_terrain();
		ZN_TEST_ASSERT(interrupter.was_reached());
	}
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.are_only_bounds_loaded(1));
	ZN_TEST_ASSERT(tester.is_meshed());
	ZN_TEST_ASSERT(!stream->loaded_again);
}

} // namespace zylann::voxel::tests
