#include "test_voxel_lod_terrain_mesh_requests.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/voxel_mesher.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/io/log.h"
#include "../../util/math/box3i.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>

// Fork patch: `VoxelLodTerrain` shows the last edits of a block, even if several of its mesh tasks run at once, or if
// the block is about to be replaced by its parent LOD

namespace zylann::voxel::tests {

namespace {

const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_TYPE;

int get_highest_value(const VoxelBuffer &voxels, const Vector3i begin, const Vector3i end) {
	if (voxels.get_channel_compression(CHANNEL) == VoxelBuffer::COMPRESSION_UNIFORM) {
		return voxels.get_voxel(Vector3i(), CHANNEL);
	}
	int highest = 0;
	Vector3i pos;
	for (pos.z = begin.z; pos.z < end.z; ++pos.z) {
		for (pos.x = begin.x; pos.x < end.x; ++pos.x) {
			for (pos.y = begin.y; pos.y < end.y; ++pos.y) {
				highest = math::max(highest, static_cast<int>(voxels.get_voxel(pos, CHANNEL)));
			}
		}
	}
	return highest;
}

// Makes nothing. Meshes need a generator if there are blocks without edits.
class EmptyGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		return Result();
	}

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}
};

// Loading the LOD 0 block at `watched_position` can be paused
class WatchedBlockStream : public VoxelStreamMemory {
public:
	void load_voxel_block(VoxelQueryData &query_data) override {
		if (query_data.position_in_blocks == watched_position && query_data.lod_index == 0) {
			while (_paused) {
				Thread::sleep_usec(500);
			}
		}
		VoxelStreamMemory::load_voxel_block(query_data);
	}

	void set_paused(const bool paused) {
		_paused = paused;
	}

	Vector3i watched_position;

private:
	std::atomic_bool _paused = { false };
};

// Makes one triangle, which tells the highest voxel value inside the block, and the highest one including neighbors.
// Builds of the LOD 0 block at the origin can be paused after they have read the voxels, or those of another block if
// `watched_origin` and `watched_lod_index` are set before the mesher is used.
class WatchedBlockMesher : public VoxelMesher {
public:
	WatchedBlockMesher() {
		set_padding(1, 1);
	}

	void build(Output &output, const Input &input) override {
		const Vector3i size = input.voxels.get_size();
		const int inner_value =
				get_highest_value(input.voxels, Vector3iUtil::create(1), size - Vector3iUtil::create(1));
		const int padded_value = get_highest_value(input.voxels, Vector3i(), size);

		if (input.origin_in_voxels == watched_origin && input.lod_index == watched_lod_index) {
			const unsigned int build_index = _build_count++;
			while (build_index >= _paused_begin && build_index < _paused_end) {
				Thread::sleep_usec(500);
			}
		}

		PackedVector3Array vertices;
		// Adding one so the triangle always has an area
		vertices.push_back(Vector3(inner_value + 1, 0, 0));
		vertices.push_back(Vector3(0, padded_value + 1, 0));
		vertices.push_back(Vector3(0, 0, 1));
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

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}

	// Of the watched block
	unsigned int get_build_count() const {
		return _build_count;
	}

	void pause_next_builds(const unsigned int count) {
		_paused_begin = _build_count.load();
		_paused_end = _paused_begin + count;
	}

	// Resumes the oldest paused build
	void resume_one() {
		++_paused_begin;
	}

	void resume_all() {
		_paused_end = 0;
	}

	Vector3i watched_origin;
	unsigned int watched_lod_index = 0;

private:
	std::atomic_uint32_t _build_count = { 0 };
	std::atomic_uint32_t _paused_begin = { 0 };
	std::atomic_uint32_t _paused_end = { 0 };
};

struct Config {
	VoxelLodTerrain::StreamingSystem streaming_system = VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE;
	unsigned int lod_count = 1;
	unsigned int mesh_block_size = 16;
	float lod_distance = 48.f;
	Vector3i size_in_voxels = Vector3i(16, 16, 16);
	Vector3i bounds_origin;
	Vector3 viewer_position = Vector3(8, 8, 8);
	Vector3i watched_origin;
	unsigned int watched_lod_index = 0;
	unsigned int paused_builds = 0;
	// An empty one is used if null
	Ref<VoxelStream> stream;
};

class LodMeshingTester {
public:
	LodMeshingTester(SceneTree &tree, const Config &config) : _config(config) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		// Two builds can be paused while a thread continues
		_prev_thread_count = engine.get_thread_count();
		if (_prev_thread_count < 3) {
			engine.set_thread_count(3);
		}

		mesher = Ref<WatchedBlockMesher>(memnew(WatchedBlockMesher));
		mesher->watched_origin = config.watched_origin;
		mesher->watched_lod_index = config.watched_lod_index;
		mesher->pause_next_builds(config.paused_builds);

		_terrain = memnew(VoxelLodTerrain);
		_terrain->set_streaming_system(config.streaming_system);
		_terrain->set_lod_count(config.lod_count);
		_terrain->set_lod_distance(config.lod_distance);
		_terrain->set_view_distance(VIEW_DISTANCE);
		_terrain->set_mesh_block_size(config.mesh_block_size);
		// So requests are sent before `process_terrain` returns
		_terrain->set_threaded_update_enabled(false);
		_terrain->set_voxel_bounds(Box3i(config.bounds_origin, config.size_in_voxels));
		Ref<VoxelStream> stream = config.stream;
		if (stream.is_null()) {
			stream = Ref<VoxelStream>(memnew(VoxelStreamMemory));
		}
		_terrain->set_stream(stream);
		_terrain->set_generator(Ref<EmptyGenerator>(memnew(EmptyGenerator)));
		_terrain->set_mesher(mesher);
		tree.get_root()->add_child(_terrain);

		_viewer_id = add_viewer(true, false);
	}

	~LodMeshingTester() {
		mesher->resume_all();
		wait_until_idle();
		VoxelEngine &engine = VoxelEngine::get_singleton();
		engine.remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
		if (_prev_thread_count < 3) {
			engine.set_thread_count(_prev_thread_count);
		}
	}

	ViewerID add_viewer(const bool with_visuals, const bool with_collisions) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		const ViewerID id = engine.add_viewer();
		engine.set_viewer_distances(id, VoxelEngine::Viewer::Distances{ VIEW_DISTANCE, VIEW_DISTANCE });
		engine.set_viewer_requires_visuals(id, with_visuals);
		engine.set_viewer_requires_collisions(id, with_collisions);
		engine.set_viewer_position(id, _config.viewer_position);
		// Otherwise tasks can still see the previous viewers, and be dropped because those are too far
		engine.sync_viewers_task_priority_data();
		return id;
	}

	void move_viewer(const Vector3 position) {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, position);
	}

	void process_terrain() {
		_terrain->notification(Node::NOTIFICATION_PROCESS);
	}

	void process() {
		process_terrain();
		VoxelEngine::get_singleton().process();
	}

	template <typename F>
	void wait_until(F condition) {
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !condition(); ++i) {
			process();
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(condition());
	}

	// Until nothing else than paused builds is requested for several updates
	void wait_until_idle(const int paused_count = 0) {
		unsigned int idle_updates = 0;
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && idle_updates < 10; ++i) {
			process();
			const VoxelEngine::Stats stats = VoxelEngine::get_singleton().get_stats();
			if (stats.meshing_tasks == paused_count && stats.streaming_tasks == 0 && stats.generation_tasks == 0 &&
				stats.main_thread_tasks == 0) {
				++idle_updates;
			} else {
				idle_updates = 0;
				Thread::sleep_usec(1000);
			}
		}
		ZN_TEST_ASSERT(idle_updates == 10);
	}

	// Without applying results
	void wait_until_running_tasks(const unsigned int count) {
		const auto is_done = [count]() {
			const VoxelEngine::Stats::ThreadPoolStats stats = VoxelEngine::get_singleton().get_stats().general;
			return stats.tasks == count && stats.active_threads == count;
		};
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !is_done(); ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(is_done());
	}

	void edit(const Vector3i position, const int value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(position, value);
		VoxelSingleValue defval;
		defval.i = 0;
		ZN_TEST_ASSERT(_terrain->get_storage().get_voxel(position, CHANNEL, defval).i == uint64_t(value));
	}

	bool is_block_active(const Vector3i position, const unsigned int lod_index) const {
		const Dictionary info = _terrain->debug_get_mesh_block_info(get_block_position(position, lod_index), lod_index);
		return info["visual_active"];
	}

	bool is_meshed(const Vector3i position, const unsigned int lod_index) const {
		return _terrain->is_area_meshed(Box3i(position, Vector3i(1, 1, 1)), lod_index);
	}

	// Highest voxel value inside the block when its current mesh was built, or -1 if there is no mesh
	int get_meshed_value(const Vector3i position, const unsigned int lod_index) const {
		return get_meshed_values(position, lod_index).x;
	}

	// Same, but including voxels around the block
	int get_meshed_padded_value(const Vector3i position, const unsigned int lod_index) const {
		return get_meshed_values(position, lod_index).y;
	}

	// Same as `get_meshed_value`, for the LOD that is shown there
	int get_shown_value(const Vector3i position) const {
		int value = -1;
		for (unsigned int lod_index = 0; lod_index < _config.lod_count; ++lod_index) {
			if (is_block_active(position, lod_index)) {
				// Only one is shown
				ZN_TEST_ASSERT(value == -1);
				value = get_meshed_value(position, lod_index);
			}
		}
		return value;
	}

	Ref<WatchedBlockMesher> mesher;

private:
	static constexpr unsigned int MAX_WAIT_MSEC = 30'000;
	static constexpr unsigned int VIEW_DISTANCE = 1024;

	Vector2i get_meshed_values(const Vector3i position, const unsigned int lod_index) const {
		int vertex_max;
		int index_max;
		const Array arrays = _terrain->get_mesh_block_surface(
				get_block_position(position, lod_index), lod_index, vertex_max, index_max
		);
		if (arrays.size() == 0) {
			return Vector2i(-1, -1);
		}
		const PackedVector3Array vertices = arrays[Mesh::ARRAY_VERTEX];
		return Vector2i(static_cast<int>(vertices[0].x) - 1, static_cast<int>(vertices[1].y) - 1);
	}

	Vector3i get_block_position(const Vector3i position, const unsigned int lod_index) const {
		return math::floordiv(position, static_cast<int>(_config.mesh_block_size << lod_index));
	}

	Config _config;
	VoxelLodTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	int _prev_thread_count = 0;
};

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

const Vector3i EDIT_POSITION(2, 2, 2);

void test_older_mesh_result_is_ignored(SceneTree &tree, const VoxelLodTerrain::StreamingSystem streaming_system) {
	Config config;
	config.streaming_system = streaming_system;
	LodMeshingTester tester(tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 0);
	const unsigned int build_count = tester.mesher->get_build_count();

	tester.mesher->pause_next_builds(1);
	tester.edit(EDIT_POSITION, 1);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 1; });

	// The first task already read voxels, so this needs a second one, which finishes first
	tester.edit(EDIT_POSITION, 2);
	tester.wait_until([&]() { return tester.get_shown_value(EDIT_POSITION) == 2; });

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == build_count + 2);
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 2);

	// Later updates still work
	tester.edit(EDIT_POSITION, 3);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 3);
}

// Both results are received in the same update
void test_older_mesh_result_queued_last(SceneTree &tree, const VoxelLodTerrain::StreamingSystem streaming_system) {
	Config config;
	config.streaming_system = streaming_system;
	LodMeshingTester tester(tree, config);
	tester.wait_until_idle();
	const unsigned int build_count = tester.mesher->get_build_count();

	tester.mesher->pause_next_builds(1);
	tester.edit(EDIT_POSITION, 1);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 1; });
	tester.edit(EDIT_POSITION, 2);
	tester.process_terrain();
	// The second task is done
	tester.wait_until_running_tasks(1);
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == build_count + 2);
	tester.mesher->resume_all();
	tester.wait_until_running_tasks(0);

	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 2);
	ZN_TEST_ASSERT(tester.is_meshed(EDIT_POSITION, 0));
}

void test_older_mesh_result_does_not_validate(
		SceneTree &tree,
		const VoxelLodTerrain::StreamingSystem streaming_system
) {
	Config config;
	config.streaming_system = streaming_system;
	LodMeshingTester tester(tree, config);
	tester.wait_until_idle();
	const unsigned int build_count = tester.mesher->get_build_count();

	tester.mesher->pause_next_builds(2);
	for (unsigned int i = 1; i <= 2; ++i) {
		tester.edit(EDIT_POSITION, i);
		tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + i; });
	}

	// The result of the first edit is shown, but the block is not up to date
	tester.mesher->resume_one();
	tester.wait_until_idle(1);
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 1);
	ZN_TEST_ASSERT(!tester.is_meshed(EDIT_POSITION, 0));

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 2);
	ZN_TEST_ASSERT(tester.is_meshed(EDIT_POSITION, 0));
}

// LOD 0 blocks up to x = 128 are shown when the viewer is at `FAR_BLOCK_VISIBLE_POSITION`. The ones containing
// `FAR_EDIT_POSITION` are at the edge of the area where voxels are loaded.
const Vector3i FAR_BLOCKS_SIZE(256, 32, 32);
const Vector3i FAR_EDIT_POSITION(114, 2, 2);
const Vector3 FAR_BLOCK_VISIBLE_POSITION(22, 8, 8);
// Not enough movement for octrees to update, but enough to unload the voxels beside the LOD 0 block
const Vector3 FAR_BLOCK_EDGE_POSITION(15, 8, 8);
// Too far for LOD 0. The LOD 0 block is not unloaded yet.
const Vector3 FAR_BLOCK_PARENT_POSITION(4, 8, 8);

// Edits a shown LOD 0 block while the voxels of a saved block beside it are unloaded, and can't be loaded for some time
void test_edit_beside_unloaded_block(SceneTree &tree, const bool big_mesh_block, const bool hide_block) {
	const int saved_value = 5;
	Ref<WatchedBlockStream> stream(memnew(WatchedBlockStream));
	stream->watched_position = Vector3i(8, 0, 0);
	{
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels.create(Vector3i(16, 16, 16));
		voxels.fill(saved_value, CHANNEL);
		VoxelStream::VoxelQueryData query{ voxels, stream->watched_position, 0, VoxelStream::RESULT_ERROR };
		stream->save_voxel_block(query);
	}
	Config config;
	config.lod_count = 2;
	config.mesh_block_size = big_mesh_block ? 32 : 16;
	config.size_in_voxels = big_mesh_block ? Vector3i(256, 64, 64) : FAR_BLOCKS_SIZE;
	config.viewer_position = FAR_BLOCK_VISIBLE_POSITION;
	config.stream = stream;
	LodMeshingTester tester(tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));
	ZN_TEST_ASSERT(tester.get_meshed_padded_value(FAR_EDIT_POSITION, 0) == saved_value);

	// The saved block is unloaded
	tester.move_viewer(FAR_BLOCK_EDGE_POSITION);
	tester.wait_until_idle();
	if (!big_mesh_block) {
		// Otherwise the parent would replace the edited block. Bigger mesh blocks remain further.
		tester.move_viewer(FAR_BLOCK_VISIBLE_POSITION);
		tester.process();
	}

	// The edit is shown even if the saved block doesn't load
	stream->set_paused(true);
	tester.edit(FAR_EDIT_POSITION, 1);
	tester.wait_until([&]() { return tester.get_meshed_value(FAR_EDIT_POSITION, 0) == 1; });
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));
	ZN_TEST_ASSERT(tester.get_meshed_padded_value(FAR_EDIT_POSITION, 0) == 1);

	if (hide_block) {
		tester.move_viewer(FAR_BLOCK_PARENT_POSITION);
		tester.wait_until([&]() { return tester.is_block_active(FAR_EDIT_POSITION, 1); });
	}

	stream->set_paused(false);
	tester.wait_until_idle();

	if (hide_block) {
		tester.move_viewer(FAR_BLOCK_VISIBLE_POSITION);
		tester.wait_until_idle();
	}
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));
	ZN_TEST_ASSERT(tester.get_meshed_value(FAR_EDIT_POSITION, 0) == 1);
	ZN_TEST_ASSERT(tester.get_meshed_padded_value(FAR_EDIT_POSITION, 0) == saved_value);
	ZN_TEST_ASSERT(tester.is_meshed(FAR_EDIT_POSITION, 0));
}

} // namespace

void test_voxel_lod_terrain_older_mesh_result_is_ignored_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_older_mesh_result_is_ignored(*tree, VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE);
	}
}

void test_voxel_lod_terrain_older_mesh_result_is_ignored_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_older_mesh_result_is_ignored(*tree, VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX);
	}
}

// A block is edited while it waits for its first mesh, so its parent LOD is still shown
void test_voxel_lod_terrain_older_mesh_result_is_ignored_while_loading_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Config config;
	config.lod_count = 2;
	config.size_in_voxels = Vector3i(32, 32, 32);
	config.paused_builds = 1;
	LodMeshingTester tester(*tree, config);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == 1; });
	tester.wait_until_idle(1);
	ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 1));

	tester.edit(EDIT_POSITION, 1);
	tester.wait_until([&]() { return tester.is_block_active(EDIT_POSITION, 0); });
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 1);

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == 2);
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 1);
}

// If edits go on, there is always a newer mesh request than the result that arrives. The octree must still split.
void test_voxel_lod_terrain_split_while_editing_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const int edit_count = 3;
	Config config;
	config.lod_count = 2;
	config.size_in_voxels = Vector3i(32, 32, 32);
	config.paused_builds = edit_count + 1;
	LodMeshingTester tester(*tree, config);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == 1; });
	tester.wait_until_idle(1);
	ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 1));

	for (int i = 1; i <= edit_count; ++i) {
		tester.edit(EDIT_POSITION, i);
		tester.wait_until([&]() { return tester.mesher->get_build_count() == static_cast<unsigned int>(i + 1); });
		// The result from before this edit
		tester.mesher->resume_one();
		tester.wait_until_idle(1);
		ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 0));
		ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == i - 1);
		ZN_TEST_ASSERT(!tester.is_meshed(EDIT_POSITION, 0));
	}

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == edit_count);
	ZN_TEST_ASSERT(tester.is_meshed(EDIT_POSITION, 0));
}

// Same, but when children are replaced by their parent
void test_voxel_lod_terrain_join_while_editing_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const int edit_count = 3;
	Config config;
	config.lod_count = 2;
	config.size_in_voxels = FAR_BLOCKS_SIZE;
	config.viewer_position = FAR_BLOCK_VISIBLE_POSITION;
	config.watched_origin = Vector3i(96, 0, 0);
	config.watched_lod_index = 1;
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));
	const unsigned int build_count = tester.mesher->get_build_count();

	// The parent will need a new mesh
	tester.edit(FAR_EDIT_POSITION, 1);
	tester.wait_until_idle();
	tester.mesher->pause_next_builds(edit_count + 1);
	tester.move_viewer(FAR_BLOCK_PARENT_POSITION);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 1; });

	for (int i = 1; i <= edit_count; ++i) {
		tester.edit(FAR_EDIT_POSITION, i + 1);
		tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + i + 1; });
		// The result from before this edit
		tester.mesher->resume_one();
		tester.wait_until_idle(1);
		ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 1));
		ZN_TEST_ASSERT(tester.get_shown_value(FAR_EDIT_POSITION) == i);
	}

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(FAR_EDIT_POSITION) == edit_count + 1);
	ZN_TEST_ASSERT(tester.is_meshed(FAR_EDIT_POSITION, 1));
}

void test_voxel_lod_terrain_older_mesh_result_queued_last_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_older_mesh_result_queued_last(*tree, VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE);
	}
}

void test_voxel_lod_terrain_older_mesh_result_queued_last_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_older_mesh_result_queued_last(*tree, VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX);
	}
}

void test_voxel_lod_terrain_older_mesh_result_does_not_validate_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_older_mesh_result_does_not_validate(*tree, VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE);
	}
}

void test_voxel_lod_terrain_older_mesh_result_does_not_validate_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_older_mesh_result_does_not_validate(*tree, VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX);
	}
}

// With clipbox streaming, a viewer that only needs collisions requests a mesh without visuals. If it is done before an
// older request with visuals, which is then ignored, the block must still be visible.
void test_voxel_lod_terrain_older_mesh_result_keeps_visuals_clipbox() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Config config;
	config.streaming_system = VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX;
	config.paused_builds = 1;
	LodMeshingTester tester(*tree, config);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == 1; });

	const ViewerID collision_viewer_id = tester.add_viewer(false, true);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == 2; });
	tester.wait_until_idle(1);

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 0);

	VoxelEngine::get_singleton().remove_viewer(collision_viewer_id);
}

void test_voxel_lod_terrain_edit_far_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Config config;
	config.lod_count = 2;
	config.size_in_voxels = FAR_BLOCKS_SIZE;
	config.viewer_position = FAR_BLOCK_VISIBLE_POSITION;
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));

	tester.move_viewer(FAR_BLOCK_EDGE_POSITION);
	tester.wait_until_idle();
	tester.edit(FAR_EDIT_POSITION, 1);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(FAR_EDIT_POSITION) == 1);
}

// With bigger mesh blocks, it happens without moving
void test_voxel_lod_terrain_edit_far_big_mesh_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Config config;
	config.lod_count = 2;
	config.mesh_block_size = 32;
	config.size_in_voxels = Vector3i(256, 64, 64);
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));

	tester.edit(FAR_EDIT_POSITION, 1);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(FAR_EDIT_POSITION) == 1);
}

// The parent is beyond its split distance, but can't be shown because another of its children stays split. It needs a
// LOD distance shorter than mesh blocks.
void test_voxel_lod_terrain_edit_far_block_beside_split_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i edit_position(70, 70, 70);
	Config config;
	config.lod_count = 3;
	config.mesh_block_size = 32;
	config.lod_distance = 16.f;
	config.size_in_voxels = Vector3i(128, 128, 128);
	config.viewer_position = Vector3(30, 30, 30);
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(edit_position, 1));

	tester.move_viewer(Vector3(19, 19, 19));
	tester.wait_until_idle();
	tester.edit(edit_position, 1);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 0));
	ZN_TEST_ASSERT(tester.is_block_active(edit_position, 1));
	ZN_TEST_ASSERT(tester.get_shown_value(edit_position) == 1);
}

void test_voxel_lod_terrain_edit_far_block_while_parent_loads_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Config config;
	config.lod_count = 2;
	config.size_in_voxels = FAR_BLOCKS_SIZE;
	config.viewer_position = FAR_BLOCK_VISIBLE_POSITION;
	config.watched_origin = Vector3i(96, 0, 0);
	config.watched_lod_index = 1;
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));
	const unsigned int build_count = tester.mesher->get_build_count();

	// The parent will need a new mesh
	tester.edit(FAR_EDIT_POSITION, 1);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(FAR_EDIT_POSITION) == 1);

	// The next edit requests the parent again, so hold both builds back
	tester.mesher->pause_next_builds(2);
	tester.move_viewer(FAR_BLOCK_PARENT_POSITION);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 1; });
	tester.edit(FAR_EDIT_POSITION, 2);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 2; });
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));

	// Come back before the parent could be shown
	tester.move_viewer(FAR_BLOCK_VISIBLE_POSITION);
	tester.process();
	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(FAR_EDIT_POSITION, 0));
	ZN_TEST_ASSERT(tester.get_shown_value(FAR_EDIT_POSITION) == 2);
}

void test_voxel_lod_terrain_edit_beside_unloaded_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_edit_beside_unloaded_block(*tree, false, false);
	}
}

// The edited block is at the edge of the area where voxels are loaded, and is not replaced by its parent
void test_voxel_lod_terrain_edit_far_block_beside_unloaded_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_edit_beside_unloaded_block(*tree, true, false);
	}
}

// The edited block is replaced by its parent before the saved block is loaded, then it is shown again
void test_voxel_lod_terrain_hide_block_beside_unloaded_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree != nullptr) {
		test_edit_beside_unloaded_block(*tree, false, true);
	}
}

// With mesh blocks bigger than data blocks, voxels inside a shown block can be unloaded too. It must not be meshed
// without them, even if the viewer came back near enough for its update not to be cancelled.
void test_voxel_lod_terrain_edit_partly_unloaded_block_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const int saved_value = 5;
	const Vector3i edit_position(162, 2, 2);
	Ref<WatchedBlockStream> stream(memnew(WatchedBlockStream));
	// In the same mesh block as the edit
	stream->watched_position = Vector3i(11, 0, 0);
	{
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels.create(Vector3i(16, 16, 16));
		voxels.fill(saved_value, CHANNEL);
		VoxelStream::VoxelQueryData query{ voxels, stream->watched_position, 0, VoxelStream::RESULT_ERROR };
		stream->save_voxel_block(query);
	}
	Config config;
	config.lod_count = 2;
	config.mesh_block_size = 32;
	config.size_in_voxels = Vector3i(256, 64, 64);
	config.viewer_position = Vector3(72, 32, 32);
	config.watched_origin = Vector3i(160, 0, 0);
	config.stream = stream;
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(edit_position, 0));
	ZN_TEST_ASSERT(tester.get_meshed_value(edit_position, 0) == saved_value);
	const unsigned int build_count = tester.mesher->get_build_count();

	// The saved voxels are unloaded, then in range again. The viewer doesn't move enough for octrees to update.
	tester.move_viewer(Vector3(63, 32, 32));
	tester.wait_until_idle();
	stream->set_paused(true);
	tester.move_viewer(Vector3(80, 32, 32));
	tester.process();
	ZN_TEST_ASSERT(tester.is_block_active(edit_position, 0));

	// The mesh is requested in the first update, or the missing voxels in the second one
	tester.edit(edit_position, 1);
	tester.process();
	tester.process();
	tester.wait_until([]() { return VoxelEngine::get_singleton().get_stats().meshing_tasks == 0; });
	tester.process();
	ZN_TEST_ASSERT(tester.is_block_active(edit_position, 0));
	ZN_TEST_ASSERT(tester.get_meshed_value(edit_position, 0) == saved_value);
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == build_count);
	ZN_TEST_ASSERT(!tester.is_meshed(edit_position, 0));
	ZN_TEST_ASSERT(VoxelEngine::get_singleton().get_stats().streaming_tasks > 0);

	// Higher than the saved value, so the mesh tells if it has the edit
	tester.edit(edit_position, saved_value + 1);
	tester.process();
	stream->set_paused(false);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(edit_position, 0));
	ZN_TEST_ASSERT(tester.is_meshed(edit_position, 0));
	ZN_TEST_ASSERT(tester.get_meshed_value(edit_position, 0) == saved_value + 1);

	// Nothing repeats
	const unsigned int final_build_count = tester.mesher->get_build_count();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == final_build_count);
}

// Hidden blocks must not be meshed again and again, even if octrees and mesh requests disagree about which voxels
// around them exist
void test_voxel_lod_terrain_bounds_away_from_origin_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i origin(512, 0, 0);
	Config config;
	config.lod_count = 2;
	config.size_in_voxels = Vector3i(64, 64, 64);
	config.bounds_origin = origin;
	config.viewer_position = Vector3(origin) + Vector3(8, 8, 8);
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(origin + EDIT_POSITION, 0));

	tester.edit(origin + EDIT_POSITION, 1);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(origin + EDIT_POSITION) == 1);
}

// With mesh blocks bigger than data blocks, meshes are unloaded further than voxels
void test_voxel_lod_terrain_parent_shows_saved_edit_octree() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Config config;
	config.lod_count = 3;
	config.mesh_block_size = 32;
	config.size_in_voxels = Vector3i(128, 128, 128);
	LodMeshingTester tester(*tree, config);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 0));
	tester.edit(EDIT_POSITION, 1);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 1);

	// Voxels of LOD 1 are unloaded, but not its meshes
	tester.move_viewer(Vector3(300, 8, 8));
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 2));

	tester.move_viewer(Vector3(150, 8, 8));
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_block_active(EDIT_POSITION, 1));
	ZN_TEST_ASSERT(tester.get_shown_value(EDIT_POSITION) == 1);
}

} // namespace zylann::voxel::tests
