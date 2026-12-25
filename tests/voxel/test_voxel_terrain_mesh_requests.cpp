#include "test_voxel_terrain_mesh_requests.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/voxel_mesher.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>

// Fork patch: a block can have several mesh tasks at once, which can finish in any order

namespace zylann::voxel::tests {

namespace {

const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_TYPE;
const Vector3i EDIT_POSITION(1, 2, 3);
const Vector3 NEAR_POSITION(8, 8, 8);
const Vector3 AWAY_POSITION(10000, 8, 8);

// Makes one triangle, which tells the value of the voxel at `EDIT_POSITION`. Builds can be paused after they have read
// the voxels.
class PausableMesher : public VoxelMesher {
public:
	PausableMesher() {
		set_padding(1, 1);
	}

	void build(Output &output, const Input &input) override {
		const int value = input.voxels.get_voxel(EDIT_POSITION + Vector3iUtil::create(1), CHANNEL);
		const unsigned int build_index = _build_count++;
		while (build_index >= _paused_begin && build_index < _paused_end) {
			Thread::sleep_usec(500);
		}

		PackedVector3Array vertices;
		// Adding one so the triangle always has an area
		vertices.push_back(Vector3(value + 1, 0, 0));
		vertices.push_back(Vector3(0, 1, 0));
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

private:
	std::atomic_uint32_t _build_count = { 0 };
	std::atomic_uint32_t _paused_begin = { 0 };
	std::atomic_uint32_t _paused_end = { 0 };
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

// Terrain of a single block, meshed once
class MeshingTester {
public:
	MeshingTester(SceneTree &tree) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		// One thread can be paused while another continues
		_prev_thread_count = engine.get_thread_count();
		if (_prev_thread_count < 2) {
			engine.set_thread_count(2);
		}

		mesher = Ref<PausableMesher>(memnew(PausableMesher));

		_terrain = memnew(VoxelTerrain);
		// Blocks are only loaded if there is a stream or a generator
		Ref<VoxelStreamMemory> stream;
		stream.instantiate();
		_terrain->set_stream(stream);
		_terrain->set_mesher(mesher);
		_terrain->set_bounds(Box3i(Vector3i(), Vector3iUtil::create(_terrain->get_data_block_size())));
		tree.get_root()->add_child(_terrain);

		_viewer_id = add_viewer(false);
		wait_until([this]() { return is_meshed(); });
		wait_until_idle();
	}

	~MeshingTester() {
		release_threads();
		mesher->resume_all();
		wait_until_idle();
		VoxelEngine &engine = VoxelEngine::get_singleton();
		engine.remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
		if (_prev_thread_count < 2) {
			engine.set_thread_count(_prev_thread_count);
		}
	}

	ViewerID add_viewer(const bool with_collisions) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		const ViewerID id = engine.add_viewer();
		engine.set_viewer_distances(id, VoxelEngine::Viewer::Distances{ 32, 32 });
		engine.set_viewer_requires_visuals(id, true);
		engine.set_viewer_requires_collisions(id, with_collisions);
		engine.set_viewer_position(id, NEAR_POSITION);
		// Otherwise tasks can still see the previous viewers, and be dropped because those are too far
		engine.sync_viewers_task_priority_data();
		return id;
	}

	void set_viewer_position(const Vector3 position) {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, position);
	}

	void process() {
		_terrain->notification(Node::NOTIFICATION_PROCESS);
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

	// Until all requested meshes are applied
	void wait_until_idle() {
		process();
		wait_until([]() {
			const VoxelEngine::Stats stats = VoxelEngine::get_singleton().get_stats();
			return stats.meshing_tasks == 0 && stats.streaming_tasks == 0 && stats.generation_tasks == 0 &&
					stats.main_thread_tasks == 0;
		});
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

	// Without applying the results
	void wait_until_threads_are_done() {
		const VoxelEngine &engine = VoxelEngine::get_singleton();
		const auto is_done = [&engine]() {
			const VoxelEngine::Stats::ThreadPoolStats stats = engine.get_stats().general;
			return stats.tasks == 0 && stats.active_threads == 0;
		};
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !is_done(); ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(is_done());
	}

	void edit(const int value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(EDIT_POSITION, value);
		ZN_TEST_ASSERT(get_voxel() == value);
	}

	void replace_block(const int value) {
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
		voxels->create(Vector3iUtil::create(_terrain->get_data_block_size()));
		voxels->set_voxel(value, EDIT_POSITION, CHANNEL);
		_terrain->try_set_block_data(Vector3i(), voxels);
		ZN_TEST_ASSERT(get_voxel() == value);
	}

	int get_voxel() const {
		VoxelSingleValue defval;
		defval.i = 0;
		return _terrain->get_storage().get_voxel(EDIT_POSITION, CHANNEL, defval).i;
	}

	bool has_data_block() const {
		return _terrain->has_data_block(Vector3i());
	}

	// Value of the voxel when the current mesh was built, or -1 if there is no mesh
	int get_meshed_voxel() const {
		const Array arrays = _terrain->get_mesh_block_surface(Vector3i());
		if (arrays.size() == 0) {
			return -1;
		}
		const PackedVector3Array vertices = arrays[Mesh::ARRAY_VERTEX];
		return static_cast<int>(vertices[0].x) - 1;
	}

	bool is_meshed() const {
		return _terrain->call("is_area_meshed", AABB(Vector3(), Vector3(16, 16, 16)));
	}

	Ref<PausableMesher> mesher;

private:
	static constexpr unsigned int MAX_WAIT_MSEC = 30'000;

	VoxelTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	std::shared_ptr<BlockerTask::State> _blocker;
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

} // namespace

void test_voxel_terrain_older_mesh_result_is_ignored() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	MeshingTester tester(*tree);
	const unsigned int build_count = tester.mesher->get_build_count();

	tester.mesher->pause_next_builds(1);
	tester.edit(1);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 1; });

	// The first task already read voxels, so this needs a second one, which finishes first
	tester.edit(2);
	tester.wait_until([&]() { return tester.get_meshed_voxel() == 2; });

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == build_count + 2);
	ZN_TEST_ASSERT(tester.get_meshed_voxel() == 2);

	// Later updates still work
	tester.edit(3);
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.get_meshed_voxel() == 3);
}

void test_voxel_terrain_older_mesh_result_does_not_validate_collision() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	MeshingTester tester(*tree);
	const unsigned int build_count = tester.mesher->get_build_count();

	// Requested without collisions
	tester.mesher->pause_next_builds(2);
	tester.edit(1);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 1; });
	ZN_TEST_ASSERT(tester.is_meshed());

	const ViewerID collision_viewer_id = tester.add_viewer(true);
	tester.wait_until([&]() { return tester.mesher->get_build_count() == build_count + 2; });
	ZN_TEST_ASSERT(!tester.is_meshed());

	// The first result has no collisions
	tester.mesher->resume_one();
	tester.wait_until([&]() { return tester.get_meshed_voxel() == 1; });
	ZN_TEST_ASSERT(!tester.is_meshed());

	tester.mesher->resume_all();
	tester.wait_until_idle();
	ZN_TEST_ASSERT(tester.is_meshed());

	VoxelEngine::get_singleton().remove_viewer(collision_viewer_id);
}

void test_voxel_terrain_edits_share_mesh_task() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	MeshingTester tester(*tree);
	const unsigned int build_count = tester.mesher->get_build_count();

	tester.block_threads();
	int value = 0;
	for (unsigned int frame = 0; frame < 5; ++frame) {
		for (unsigned int i = 0; i < 10; ++i) {
			++value;
			tester.edit(value);
		}
		tester.process();
	}
	tester.release_threads();
	tester.wait_until_idle();

	ZN_TEST_ASSERT(tester.mesher->get_build_count() == build_count + 1);
	ZN_TEST_ASSERT(tester.get_meshed_voxel() == value);
}

void test_voxel_terrain_replaced_block_is_meshed_again() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	MeshingTester tester(*tree);

	// The first task references the buffer that gets replaced
	tester.block_threads();
	tester.edit(1);
	tester.process();
	tester.replace_block(2);
	tester.process();
	tester.release_threads();
	tester.wait_until_idle();

	ZN_TEST_ASSERT(tester.get_meshed_voxel() == 2);
}

void test_voxel_terrain_dropped_mesh_task_with_later_edits() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	MeshingTester tester(*tree);
	const unsigned int build_count = tester.mesher->get_build_count();

	tester.block_threads();
	tester.edit(1);
	tester.process();

	// Threads find that the viewer is too far, but the terrain doesn't get to see it
	tester.set_viewer_position(AWAY_POSITION);
	VoxelEngine::get_singleton().sync_viewers_task_priority_data();
	// Longer than the period at which priorities are updated, so the next update checks the task
	Thread::sleep_usec(300'000);
	tester.release_threads();
	tester.wait_until_threads_are_done();
	ZN_TEST_ASSERT(tester.mesher->get_build_count() == build_count);

	// The terrain doesn't know yet that the task was dropped
	tester.set_viewer_position(NEAR_POSITION);
	tester.edit(2);
	tester.wait_until_idle();
	tester.wait_until([&]() { return tester.get_meshed_voxel() == 2; });
}

void test_voxel_terrain_mesh_after_reload() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	MeshingTester tester(*tree);

	for (unsigned int i = 0; i < 3; ++i) {
		tester.block_threads();
		const int value = i + 1;
		tester.edit(value);
		tester.process();
		tester.set_viewer_position(AWAY_POSITION);
		tester.process();
		ZN_TEST_ASSERT(!tester.has_data_block());
		ZN_TEST_ASSERT(!tester.is_meshed());
		// The mesh block is freed or not before it is viewed again
		for (unsigned int j = 0; j < i; ++j) {
			tester.process();
		}
		tester.set_viewer_position(NEAR_POSITION);
		tester.process();
		tester.release_threads();
		tester.wait_until([&]() { return tester.is_meshed() && tester.has_data_block(); });
		tester.wait_until_idle();
		ZN_TEST_ASSERT(tester.is_meshed());
		ZN_TEST_ASSERT(tester.get_voxel() == value);
		ZN_TEST_ASSERT(tester.get_meshed_voxel() == value);
	}
}

} // namespace zylann::voxel::tests
