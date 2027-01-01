#include "test_voxel_lod_terrain_loading.h"
#include "../../engine/voxel_engine.h"
#include "../../storage/voxel_data.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>

#if defined(ZN_GODOT_EXTENSION) && defined(VOXEL_ENABLE_BASIC_GENERATORS)
#include "../../generators/simple/voxel_generator_flat.h"
#include "../../streams/voxel_stream_script.h"
#include "../../util/godot/classes/script.h"
#include "../../util/godot/core/class_db.h"
#endif

// Fork patch: blocks of `VoxelLodTerrain` must load after their tasks were dropped for being too far from viewers

namespace zylann::voxel::tests {

namespace {

// Runs until it is released
class BlockerTask : public IThreadedTask {
public:
	struct State {
		std::atomic_bool started = { false };
		std::atomic_bool released = { false };
	};

	BlockerTask(std::shared_ptr<State> state) : _state(state) {}

	void run(ThreadedTaskContext &ctx) override {
		_state->started = true;
		while (!_state->released) {
			Thread::sleep_usec(500);
		}
	}

private:
	std::shared_ptr<State> _state;
};

// Close enough to load the block
const Vector3 NEAR_POSITION(8, 8, 8);
// The block is within view distance, but its tasks are dropped
const Vector3 TOO_FAR_POSITION(400, 8, 8);
// The block is not needed
const Vector3 AWAY_POSITION(10000, 8, 8);

// Terrain of a single block, with a viewer
class LodTerrainTester {
public:
	LodTerrainTester(
			SceneTree &tree,
			const VoxelLodTerrain::StreamingSystem streaming_system,
			Ref<VoxelStream> stream,
			Ref<VoxelGenerator> generator
	) {
		const int view_distance = 512;

		_terrain = memnew(VoxelLodTerrain);
		_terrain->set_streaming_system(streaming_system);
		_terrain->set_lod_count(1);
		_terrain->set_view_distance(view_distance);
		// So requests are sent before `process` returns
		_terrain->set_threaded_update_enabled(false);
		_terrain->set_cache_generated_blocks(true);
		_terrain->set_stream(stream);
		_terrain->set_generator(generator);
		_terrain->set_voxel_bounds(Box3i(Vector3i(), Vector3iUtil::create(_terrain->get_data_block_size())));
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ view_distance, view_distance });
	}

	~LodTerrainTester() {
		release_io();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	// Tasks know the new position, but the terrain only does the next time it is processed
	void move_viewer(const Vector3 position) {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, position);
		VoxelEngine::get_singleton().process();
	}

	void process() {
		VoxelEngine::get_singleton().process();
		_terrain->notification(Node::NOTIFICATION_PROCESS);
	}

	bool has_block() const {
		return _terrain->get_storage().has_block(Vector3i(), 0);
	}

	static int get_load_count() {
		return VoxelEngine::get_singleton().get_stats().streaming_tasks;
	}

	static int get_generation_count() {
		return VoxelEngine::get_singleton().get_stats().generation_tasks;
	}

	// Loading tasks won't run until `release_io` is called
	void block_io() {
		ZN_TEST_ASSERT(_io_blocker == nullptr);
		_io_blocker = make_shared_instance<BlockerTask::State>();
		VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(BlockerTask(_io_blocker)));
		std::shared_ptr<BlockerTask::State> io_blocker = _io_blocker;
		wait_until([io_blocker]() { return io_blocker->started.load(); });
	}

	void release_io() {
		if (_io_blocker != nullptr) {
			_io_blocker->released = true;
			_io_blocker = nullptr;
		}
	}

	void wait_for_dropped_load() {
		wait_until([this]() {
			// Threads look for tasks to drop when they get a new one
			std::shared_ptr<BlockerTask::State> state = make_shared_instance<BlockerTask::State>();
			state->released = true;
			VoxelEngine::get_singleton().push_async_task(ZN_NEW(BlockerTask(state)));
			VoxelEngine::get_singleton().process();
			return get_load_count() == 0;
		});
		ZN_TEST_ASSERT(!has_block());
	}

	void wait_for_block() {
		wait_until([this]() {
			process();
			return has_block();
		});
	}

	template <typename F>
	static void wait_until(F condition) {
		const unsigned int max_wait_msec = 10'000;
		bool done = condition();
		for (unsigned int i = 0; i < max_wait_msec && !done; ++i) {
			Thread::sleep_usec(1000);
			done = condition();
		}
		ZN_TEST_ASSERT(done);
	}

private:
	VoxelLodTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	std::shared_ptr<BlockerTask::State> _io_blocker;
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

void test_dropped_load(SceneTree &tree, const VoxelLodTerrain::StreamingSystem streaming_system) {
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	LodTerrainTester tester(tree, streaming_system, stream, Ref<VoxelGenerator>());

	tester.block_io();
	tester.move_viewer(NEAR_POSITION);
	tester.process();
	ZN_TEST_ASSERT(tester.get_load_count() == 1);

	tester.move_viewer(AWAY_POSITION);
	tester.process();
	tester.wait_for_dropped_load();

	tester.move_viewer(NEAR_POSITION);
	tester.process();
	tester.release_io();
	tester.wait_for_block();
}

} // namespace

void test_voxel_lod_terrain_dropped_load() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	test_dropped_load(*tree, VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE);
	test_dropped_load(*tree, VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX);
}

// A block can be needed further away than the distance where its tasks are dropped. It must not be requested again on
// every update.
void test_voxel_lod_terrain_dropped_load_stays_too_far() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	LodTerrainTester tester(*tree, VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE, stream, Ref<VoxelGenerator>());

	tester.block_io();
	tester.move_viewer(TOO_FAR_POSITION);
	tester.process();
	ZN_TEST_ASSERT(tester.get_load_count() == 1);
	tester.wait_for_dropped_load();

	for (unsigned int i = 0; i < 10; ++i) {
		tester.process();
		ZN_TEST_ASSERT(tester.get_load_count() == 0);
	}

	tester.move_viewer(NEAR_POSITION);
	tester.process();
	ZN_TEST_ASSERT(tester.get_load_count() == 1);
	tester.release_io();
	tester.wait_for_block();
}

#if defined(ZN_GODOT_EXTENSION) && defined(VOXEL_ENABLE_BASIC_GENERATORS)

namespace {

void test_dropped_generation(SceneTree &tree, const VoxelLodTerrain::StreamingSystem streaming_system) {
	// Holds the first loading task while it is running
	Ref<Script> script = ClassDBSingleton::get_singleton()->instantiate("GDScript");
	ZN_TEST_ASSERT(script.is_valid());
	script->set_source_code(
			"extends VoxelStreamScript\n"
			"var started := false\n"
			"var released := Semaphore.new()\n"
			"func _load_voxel_block(_buffer: VoxelBuffer, _position: Vector3i, _lod: int) -> int:\n"
			"	if not started:\n"
			"		started = true\n"
			"		released.wait()\n"
			"	return RESULT_BLOCK_NOT_FOUND\n"
			"func _get_used_channels_mask() -> int:\n"
			"	return 1 << VoxelBuffer.CHANNEL_SDF\n"
			"func release() -> void:\n"
			"	released.post()\n"
	);
	ZN_TEST_ASSERT(script->reload() == OK);
	Ref<VoxelStreamScript> stream;
	stream.instantiate();
	stream->set_script(script);

	Ref<VoxelGeneratorFlat> generator;
	generator.instantiate();
	LodTerrainTester tester(tree, streaming_system, stream, generator);

	tester.move_viewer(NEAR_POSITION);
	tester.process();
	LodTerrainTester::wait_until([&stream]() { return bool(stream->get("started")); });

	// The terrain is not processed while the viewer is away, so it still needs the block
	tester.move_viewer(AWAY_POSITION);
	// Threads look for tasks to drop at most every 200 ms. Waiting longer than that makes sure they do it when the
	// loading task schedules the generation.
	Thread::sleep_usec(300'000);
	stream->call("release");
	LodTerrainTester::wait_until([]() {
		VoxelEngine::get_singleton().process();
		return LodTerrainTester::get_load_count() == 0 && LodTerrainTester::get_generation_count() == 0;
	});

	tester.move_viewer(NEAR_POSITION);
	tester.wait_for_block();
}

} // namespace

#endif

void test_voxel_lod_terrain_dropped_generation() {
#if defined(ZN_GODOT_EXTENSION) && defined(VOXEL_ENABLE_BASIC_GENERATORS)
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	test_dropped_generation(*tree, VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE);
	test_dropped_generation(*tree, VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX);
#endif
}

} // namespace zylann::voxel::tests
