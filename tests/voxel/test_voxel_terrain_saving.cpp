#include "test_voxel_terrain_saving.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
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

int get_saved_voxel(VoxelStream &stream, const Vector3i bpos = Vector3i()) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
	VoxelStream::VoxelQueryData q{ voxels, bpos, 0, VoxelStream::RESULT_ERROR };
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

// Blocks that were edited, then unloaded, used to pile up in memory when automatic loading was off
void test_voxel_terrain_save_unloaded_blocks_without_automatic_loading() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}

	Ref<VoxelStreamMemory> stream;
	stream.instantiate();

	VoxelTerrain *terrain = memnew(VoxelTerrain);
	terrain->set_automatic_loading_enabled(false);
	terrain->set_stream(stream);
	tree->get_root()->add_child(terrain);

	const int block_size = terrain->get_data_block_size();

	VoxelEngine &engine = VoxelEngine::get_singleton();
	const ViewerID viewer_id = engine.add_viewer();
	engine.set_viewer_distances(viewer_id, VoxelEngine::Viewer::Distances{ 32, 32 });

	const Vector3i unedited_block_position(0, 1, 0);
	StdVector<Vector3i> edited_block_positions;
	edited_block_positions.push_back(Vector3i(0, 0, 0));
	edited_block_positions.push_back(Vector3i(1, 0, 0));
	edited_block_positions.push_back(Vector3i(-1, -1, 0));

	// The second time, blocks are already in the stream
	for (int value = 1; value <= 2; ++value) {
		engine.set_viewer_position(viewer_id, Vector3(8, 8, 8));
		terrain->notification(Node::NOTIFICATION_PROCESS);

		StdVector<std::weak_ptr<VoxelBuffer>> weak_buffers;

		const auto add_block = [terrain, block_size, &weak_buffers](const Vector3i bpos) {
			std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
			voxels->create(Vector3iUtil::create(block_size));
			ZN_TEST_ASSERT(terrain->try_set_block_data(bpos, voxels));
			weak_buffers.push_back(voxels);
		};

		add_block(unedited_block_position);
		Ref<VoxelTool> tool = terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		for (const Vector3i bpos : edited_block_positions) {
			add_block(bpos);
			tool->set_voxel(bpos * block_size + EDIT_POSITION, value);
		}

		engine.set_viewer_position(viewer_id, Vector3(10000, 0, 0));
		terrain->notification(Node::NOTIFICATION_PROCESS);
		for (const Vector3i bpos : edited_block_positions) {
			ZN_TEST_ASSERT(!terrain->has_data_block(bpos));
		}

		const auto are_buffers_freed = [&weak_buffers]() {
			for (const std::weak_ptr<VoxelBuffer> &buffer : weak_buffers) {
				if (!buffer.expired()) {
					return false;
				}
			}
			return true;
		};
		for (unsigned int i = 0; i < 10'000 && !are_buffers_freed(); ++i) {
			engine.process();
			terrain->notification(Node::NOTIFICATION_PROCESS);
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(are_buffers_freed());

		for (const Vector3i bpos : edited_block_positions) {
			ZN_TEST_ASSERT(get_saved_voxel(**stream, bpos) == value);
		}
		ZN_TEST_ASSERT(get_saved_voxel(**stream, unedited_block_position) == -1);
	}

	engine.remove_viewer(viewer_id);
	tree->get_root()->remove_child(terrain);
	memdelete(terrain);
}

} // namespace zylann::voxel::tests
