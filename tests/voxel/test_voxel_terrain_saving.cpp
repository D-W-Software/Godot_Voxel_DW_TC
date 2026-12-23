#include "test_voxel_terrain_saving.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../streams/region/voxel_stream_region_files.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../util/containers/std_vector.h"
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

// Fork patch: edits must not be lost when several saves of the same block are pending in `VoxelTerrain`

namespace zylann::voxel::tests {

namespace {

const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_TYPE;
const Vector3i EDIT_POSITION(1, 2, 3);

// Occupies a thread until it is released. As an I/O task, it also occupies their serial group, like a very slow stream
// would.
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

// Terrain of a single block, which is loaded or unloaded by moving a viewer
class TerrainTester {
public:
	// Lighting is enabled if there is a mesher
	TerrainTester(SceneTree &tree, Ref<VoxelStream> stream, Ref<VoxelMesher> mesher = Ref<VoxelMesher>()) {
		_terrain = memnew(VoxelTerrain);
		_terrain->set_stream(stream);
		if (mesher.is_valid()) {
			_terrain->set_mesher(mesher);
			_terrain->set_light_enabled(true);
		}
		_terrain->set_bounds(Box3i(Vector3i(), Vector3iUtil::create(_terrain->get_data_block_size())));
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ 32, 32 });
		load_block();
	}

	~TerrainTester() {
		release_threads();
		release_io();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	void process() {
		// The terrain goes first, so results of tasks that are already done arrive after it loaded or unloaded blocks
		_terrain->notification(Node::NOTIFICATION_PROCESS);
		VoxelEngine::get_singleton().process();
	}

	void request_block() {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, Vector3(8, 8, 8));
		process();
	}

	void load_block() {
		request_block();
		wait_until([this]() { return _terrain->has_data_block(Vector3i()); });
	}

	void unload_block() {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, Vector3(10000, 0, 0));
		process();
		ZN_TEST_ASSERT(!_terrain->has_data_block(Vector3i()));
	}

	void edit(const int value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(EDIT_POSITION, value);
		ZN_TEST_ASSERT(get_voxel() == value);
	}

	int get_voxel() const {
		VoxelSingleValue defval;
		defval.i = 0;
		return _terrain->get_storage().get_voxel(EDIT_POSITION, CHANNEL, defval).i;
	}

	void set_metadata(const Variant &metadata) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_voxel_metadata(EDIT_POSITION, metadata);
	}

	Variant get_metadata() const {
		return _terrain->get_storage().get_voxel_metadata(EDIT_POSITION);
	}

	uint8_t get_light(const Vector3i pos) const {
		const light::Levels levels = light::get_levels(_terrain->get_storage(), pos);
		return light::pack(levels.sky, levels.get_block());
	}

	void enable_colored_light() {
		_terrain->set_colored_light_enabled(true);
	}

	void wait_for_light() {
		wait_until([this]() {
			const Dictionary stats = _terrain->call("get_statistics");
			return int(stats["light_queued_blocks"]) == 0 && int(stats["light_unlit_blocks"]) == 0 &&
					int(stats["light_tasks_running"]) == 0;
		});
	}

	void save_modified_blocks() {
		_terrain->call("save_modified_blocks");
	}

	// Pending and new I/O tasks won't run until `release_io` is called
	void block_io() {
		ZN_TEST_ASSERT(_io_blocker == nullptr);
		_io_blocker = make_shared_instance<BlockerTask::State>();
		VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(BlockerTask(_io_blocker)));
		wait_for_blockers(*_io_blocker, 1);
	}

	// No task of any kind will run until `release_threads` and `release_io` are called
	void block_all_threads() {
		block_io();
		ZN_TEST_ASSERT(_thread_blocker == nullptr);
		_thread_blocker = make_shared_instance<BlockerTask::State>();
		// I/O tasks run in the same threads, so one of them is already blocked
		const unsigned int count = VoxelEngine::get_singleton().get_thread_count() - 1;
		StdVector<IThreadedTask *> tasks;
		for (unsigned int i = 0; i < count; ++i) {
			tasks.push_back(ZN_NEW(BlockerTask(_thread_blocker)));
		}
		// All at once: a thread that wakes up while another task is being pushed can miss it and go back to sleep
		VoxelEngine::get_singleton().push_async_tasks(to_span(tasks));
		wait_for_blockers(*_thread_blocker, count);
	}

	void release_threads() {
		if (_thread_blocker != nullptr) {
			_thread_blocker->released = true;
			_thread_blocker = nullptr;
		}
	}

	void release_io() {
		if (_io_blocker != nullptr) {
			_io_blocker->released = true;
			_io_blocker = nullptr;
		}
	}

	void wait_for_io() {
		wait_until([]() { return VoxelEngine::get_singleton().get_stats().streaming_tasks == 0; });
	}

private:
	static constexpr unsigned int MAX_WAIT_MSEC = 10'000;

	template <typename F>
	void wait_until(F condition) {
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !condition(); ++i) {
			process();
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(condition());
	}

	// Not processing here, so the results of previous tasks don't get applied yet
	static void wait_for_blockers(const BlockerTask::State &state, const unsigned int count) {
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && state.started_count < count; ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(state.started_count == count);
	}

	VoxelTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	std::shared_ptr<BlockerTask::State> _io_blocker;
	std::shared_ptr<BlockerTask::State> _thread_blocker;
};

int get_saved_voxel(VoxelStream &stream) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
	VoxelStream::VoxelQueryData q{ voxels, Vector3i(), 0, VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	return q.result == VoxelStream::RESULT_BLOCK_FOUND ? voxels.get_voxel(EDIT_POSITION, CHANNEL) : -1;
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

} // namespace

void test_voxel_terrain_older_save_completes_before_reload() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	// The first version gets written, but the terrain doesn't know yet
	tester.edit(1);
	tester.save_modified_blocks();
	for (unsigned int i = 0; i < 10'000 && get_saved_voxel(**stream) != 1; ++i) {
		Thread::sleep_usec(1000);
	}
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);

	// The second version is waiting to be written when the terrain is told that the first one was
	tester.block_io();
	tester.edit(2);
	tester.unload_block();
	tester.process();

	// Loading has priority over saving
	tester.request_block();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
	tester.release_io();
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 2);

	tester.wait_for_io();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 2);

	// Now it comes from the stream
	tester.unload_block();
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 2);
}

// The task runner doesn't guarantee that tasks of the same priority run in the order they were scheduled
void test_voxel_terrain_older_save_does_not_overwrite_newer() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	tester.block_io();
	const int last_version = 5;
	for (int version = 1; version < last_version; ++version) {
		tester.edit(version);
		tester.save_modified_blocks();
	}
	tester.edit(last_version);
	tester.unload_block();
	tester.release_io();
	tester.wait_for_io();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == last_version);
}

// The block has nothing more to save when it is unloaded, but its last save is still pending
void test_voxel_terrain_reload_block_saved_while_loaded() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	tester.block_io();
	tester.edit(1);
	tester.save_modified_blocks();
	tester.unload_block();
	tester.request_block();
	tester.release_io();
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 1);
}

void test_voxel_terrain_failed_save_keeps_edit() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	// Every save fails because there is no directory to write to
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	tester.edit(1);
	tester.save_modified_blocks();
	tester.edit(2);
	tester.unload_block();
	tester.wait_for_io();
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 2);
}

// The light of a block being saved may still be written by a lighting task, so it must not be copied when the block is
// loaded again. The block must be lit again instead.
static void test_reload_while_saving_with_light(const bool colored) {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const uint8_t lamp_level = 14;
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	library->add_model(air);
	Ref<VoxelBlockyModelEmpty> lamp;
	lamp.instantiate();
	lamp->set_light_emission(lamp_level);
	const int lamp_id = library->add_model(lamp);
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);

	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream, mesher);
	if (colored) {
		tester.enable_colored_light();
	}

	const Vector3i near_position = EDIT_POSITION + Vector3i(3, 0, 0);
	const Vector3i far_position = EDIT_POSITION + Vector3i(9, 9, 9);
	const uint8_t near_light = light::pack(light::MAX_LEVEL, lamp_level - 3);
	const uint8_t far_light = light::pack(light::MAX_LEVEL, 0);
	const String metadata = "metadata";

	tester.edit(lamp_id);
	tester.set_metadata(metadata);
	tester.wait_for_light();
	ZN_TEST_ASSERT(tester.get_light(near_position) == near_light);
	ZN_TEST_ASSERT(tester.get_light(far_position) == far_light);

	// The block can only come from the pending save, and can't be lit until threads are released
	tester.block_all_threads();
	tester.unload_block();
	tester.request_block();
	tester.load_block();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == -1);
	ZN_TEST_ASSERT(tester.get_voxel() == lamp_id);
	ZN_TEST_ASSERT(tester.get_metadata() == Variant(metadata));
	ZN_TEST_ASSERT(tester.get_light(near_position) == 0);
	ZN_TEST_ASSERT(tester.get_light(far_position) == 0);

	tester.release_threads();
	tester.release_io();
	tester.wait_for_light();
	ZN_TEST_ASSERT(tester.get_voxel() == lamp_id);
	ZN_TEST_ASSERT(tester.get_metadata() == Variant(metadata));
	ZN_TEST_ASSERT(tester.get_light(near_position) == near_light);
	ZN_TEST_ASSERT(tester.get_light(far_position) == far_light);
}

void test_voxel_terrain_reload_while_saving_with_light() {
	test_reload_while_saving_with_light(false);
	test_reload_while_saving_with_light(true);
}

} // namespace zylann::voxel::tests
