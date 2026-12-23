#include "test_voxel_terrain_saving.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../streams/region/voxel_stream_region_files.h"
#include "../../streams/save_failure_tracker.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../terrain/voxel_save_completion_tracker.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>

#ifdef VOXEL_ENABLE_SQLITE
#include "../../streams/sqlite/block_location.h"
#include "../../streams/sqlite/connection.h"
#include "../../streams/sqlite/voxel_stream_sqlite.h"
#include "../../util/godot/core/string.h"
#endif

// Fork patch: edits must not be lost when several saves of the same block are pending in `VoxelTerrain`

namespace zylann::voxel::tests {

namespace {

const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_TYPE;
const Vector3i EDIT_POSITION(1, 2, 3);

// Occupies the serial group of I/O tasks until it is released, like a very slow stream would
class IOBlockerTask : public IThreadedTask {
public:
	struct State {
		std::atomic_bool started = { false };
		std::atomic_bool released = { false };
	};

	IOBlockerTask(std::shared_ptr<State> state) : _state(state) {}

	void run(ThreadedTaskContext &ctx) override {
		_state->started = true;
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
	TerrainTester(SceneTree &tree, Ref<VoxelStream> stream) {
		_terrain = memnew(VoxelTerrain);
		_terrain->set_stream(stream);
		_terrain->set_bounds(Box3i(Vector3i(), Vector3iUtil::create(_terrain->get_data_block_size())));
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ 32, 32 });
		load_block();
	}

	~TerrainTester() {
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

	void save_modified_blocks() {
		_terrain->call("save_modified_blocks");
	}

	Ref<VoxelSaveCompletionTracker> save_modified_blocks_with_tracker(const int expected_tasks) {
		Ref<VoxelSaveCompletionTracker> tracker = _terrain->call("save_modified_blocks");
		ZN_TEST_ASSERT(tracker.is_valid());
		ZN_TEST_ASSERT(tracker->get_total_tasks() == expected_tasks);
		return tracker;
	}

	void wait_for_tracker(const VoxelSaveCompletionTracker &tracker) {
		wait_until([&tracker]() { return tracker.is_complete(); });
	}

	Ref<VoxelSaveCompletionTracker> save_modified_blocks_and_wait(const int expected_tasks = 1) {
		Ref<VoxelSaveCompletionTracker> tracker = save_modified_blocks_with_tracker(expected_tasks);
		wait_for_tracker(**tracker);
		return tracker;
	}

	void set_stream(Ref<VoxelStream> stream) {
		_terrain->set_stream(stream);
	}

	void restart_stream() {
		_terrain->restart_stream();
	}

	// Pending and new I/O tasks won't run until `release_io` is called
	void block_io() {
		ZN_TEST_ASSERT(_io_blocker == nullptr);
		_io_blocker = make_shared_instance<IOBlockerTask::State>();
		VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(IOBlockerTask(_io_blocker)));
		// Not processing here, so the results of previous tasks don't get applied yet
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !_io_blocker->started; ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(_io_blocker->started);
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

	VoxelTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	std::shared_ptr<IOBlockerTask::State> _io_blocker;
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

void test_save_failure_tracker() {
	const SaveFailureTracker::Block block{ Vector3i(1, 2, 3), 0, false };
	const SaveFailureTracker::Block block_instances{ block.position, block.lod_index, true };
	const SaveFailureTracker::Block block_lod1{ block.position, 1, false };
	SaveFailureTracker failures;

	// A save in progress is not a failure
	uint64_t id = failures.begin_save(block);
	ZN_TEST_ASSERT(!failures.has_failures());
	failures.end_save(block, id, false);
	ZN_TEST_ASSERT(failures.has_failures());

	// Other saves at the same position don't count for this one
	failures.end_save(block_instances, failures.begin_save(block_instances), true);
	failures.end_save(block_lod1, failures.begin_save(block_lod1), true);
	ZN_TEST_ASSERT(failures.has_failures());

	id = failures.begin_save(block);
	ZN_TEST_ASSERT(!failures.has_failures());
	failures.end_save(block, id, true);
	ZN_TEST_ASSERT(!failures.has_failures());

	// Saves may not run in the order they were scheduled: only the newest one counts
	uint64_t older_id = failures.begin_save(block);
	id = failures.begin_save(block);
	failures.end_save(block, id, false);
	failures.end_save(block, older_id, true);
	ZN_TEST_ASSERT(failures.has_failures());

	older_id = failures.begin_save(block);
	id = failures.begin_save(block);
	failures.end_save(block, older_id, false);
	ZN_TEST_ASSERT(!failures.has_failures());
	failures.end_save(block, id, true);
	ZN_TEST_ASSERT(!failures.has_failures());
}

// A second call of `save_modified_blocks` has nothing to save, but must not look like a success
void test_voxel_terrain_failed_save_is_reported_until_saved() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	// Every save fails because there is no directory to write to
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());

	// The save done when unloading is not tracked
	tester.edit(1);
	tester.unload_block();
	tester.wait_for_io();
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait(0)->has_failed());

	tester.load_block();
	tester.edit(2);
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait(0)->has_failed());

	// Saves would work now, but the block is still not saved
	stream->set_directory(test_dir.get_path());
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait(0)->has_failed());
	tester.restart_stream();
	tester.load_block();
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait(0)->has_failed());

	// A save in progress is not a failure
	tester.edit(3);
	tester.block_io();
	Ref<VoxelSaveCompletionTracker> tracker = tester.save_modified_blocks_with_tracker(1);
	ZN_TEST_ASSERT(!tracker->has_failed());
	tester.release_io();
	tester.wait_for_tracker(**tracker);
	ZN_TEST_ASSERT(!tracker->has_failed());
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 3);
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());

	// Failures don't follow the terrain to another stream
	Ref<VoxelStreamRegionFiles> failing_stream;
	failing_stream.instantiate();
	tester.set_stream(failing_stream);
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
	tester.load_block();
	tester.edit(4);
	tracker = tester.save_modified_blocks_and_wait();
	ZN_TEST_ASSERT(tracker->has_failed());
	Ref<VoxelStreamMemory> other_stream;
	other_stream.instantiate();
	tester.set_stream(other_stream);
	ZN_TEST_ASSERT(tracker->has_failed());
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
}

#ifdef VOXEL_ENABLE_SQLITE

void test_voxel_terrain_failed_flush_is_reported() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();
	stream->set_database_path(database_path);
	TerrainTester tester(*tree, stream);

	// The block goes in the cache of the stream, but the database can't be written while another connection locks it
	sqlite::Connection other_connection;
	const StdString std_database_path = zylann::godot::to_std_string(database_path);
	ZN_TEST_ASSERT(other_connection.open(std_database_path.c_str(), sqlite::BlockLocation::FORMAT_STRING_CSD));
	ZN_TEST_ASSERT(other_connection.begin_transaction());
	const uint8_t other_data[1] = { 42 };
	ZN_TEST_ASSERT(other_connection.save_block(
			sqlite::BlockLocation{ Vector3i(1000, 0, 0), 0 },
			Span<const uint8_t>(other_data, 1),
			sqlite::Connection::VOXELS
	));

	tester.edit(1);
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
	ZN_TEST_ASSERT(bool(stream->call("try_flush")) == false);

	// The block is still in the cache, so it is written when the stream flushes again
	ZN_TEST_ASSERT(other_connection.rollback_transaction());
	ZN_TEST_ASSERT(bool(stream->call("try_flush")));

	// Read the database while the first stream still exists, so its destructor can't be what wrote the block
	Ref<VoxelStreamSQLite> stream2;
	stream2.instantiate();
	stream2->set_database_path(database_path);
	ZN_TEST_ASSERT(get_saved_voxel(**stream2) == 1);

	tester.edit(2);
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait()->has_failed());
	ZN_TEST_ASSERT(get_saved_voxel(**stream2) == 2);
}

#endif // VOXEL_ENABLE_SQLITE

} // namespace zylann::voxel::tests
