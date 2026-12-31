#include "test_voxel_terrain_saving.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_format_gd.h"
#include "../../storage/voxel_light.h"
#include "../../streams/block_save_tracker.h"
#include "../../streams/flush_stream_task.h"
#include "../../streams/instance_data.h"
#include "../../streams/load_block_data_task.h"
#include "../../streams/region/voxel_stream_region_files.h"
#include "../../streams/save_block_data_task.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#include "../../terrain/voxel_save_completion_tracker.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/async_dependency_tracker.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/mutex.h"
#include "../../util/thread/thread.h"
#include "file_write_blocker.h"
#include "sqlite_file_simulator.h"
#include <atomic>
#include <limits>

#ifdef VOXEL_ENABLE_INSTANCER
#include "../../terrain/instancing/load_instance_block_task.h"
#endif

#ifdef VOXEL_ENABLE_SQLITE
#include "../../streams/sqlite/block_location.h"
#include "../../streams/sqlite/connection.h"
#include "../../streams/sqlite/voxel_stream_sqlite.h"
#include "../../thirdparty/sqlite/sqlite3.h"
#include "../../util/godot/classes/file_access.h"
#include "../../util/godot/core/string.h"
#endif

// Fork patch: edits must not be lost when several saves of the same block are pending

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

class IOTester {
public:
	virtual ~IOTester() {
		release_threads();
		release_io();
	}

	virtual void process() {
		VoxelEngine::get_singleton().process();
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
		block_other_threads();
	}

	// To be called while an I/O task blocks its thread. After it ends, only one thread runs tasks.
	void block_other_threads() {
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

	// Tasks also count when they were created but not scheduled yet
	void wait_for_io(const int unscheduled_tasks = 0) {
		wait_until([unscheduled_tasks]() {
			return VoxelEngine::get_singleton().get_stats().streaming_tasks == unscheduled_tasks;
		});
	}

protected:
	static constexpr unsigned int MAX_WAIT_MSEC = 10'000;

	template <typename F>
	void wait_until(F condition) {
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && !condition(); ++i) {
			process();
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(condition());
	}

private:
	// Not processing here, so the results of previous tasks don't get applied yet
	static void wait_for_blockers(const BlockerTask::State &state, const unsigned int count) {
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && state.started_count < count; ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(state.started_count == count);
	}

	std::shared_ptr<BlockerTask::State> _io_blocker;
	std::shared_ptr<BlockerTask::State> _thread_blocker;
};

std::shared_ptr<VoxelBuffer> create_block(const int value) {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
	voxels->set_voxel(value, EDIT_POSITION, CHANNEL);
	return voxels;
}

// Terrain of a single block, which is loaded or unloaded by moving a viewer
class TerrainTester : public IOTester {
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

	~TerrainTester() override {
		release_threads();
		release_io();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	void process() override {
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

	void save_block() {
		_terrain->call("save_block", Vector3i());
	}

	Ref<VoxelSaveCompletionTracker> save_modified_blocks_with_tracker(const int expected_saves) {
		Ref<VoxelSaveCompletionTracker> tracker = _terrain->call("save_modified_blocks");
		ZN_TEST_ASSERT(tracker.is_valid());
		// The additional task is the flush
		ZN_TEST_ASSERT(tracker->get_total_tasks() == expected_saves + 1);
		return tracker;
	}

	void wait_for_tracker(const VoxelSaveCompletionTracker &tracker) {
		wait_until([&tracker]() { return tracker.is_complete(); });
	}

	Ref<VoxelSaveCompletionTracker> save_modified_blocks_and_wait(const int expected_saves = 1) {
		Ref<VoxelSaveCompletionTracker> tracker = save_modified_blocks_with_tracker(expected_saves);
		wait_for_tracker(**tracker);
		return tracker;
	}

	// Tells about earlier saves, without requesting any
	bool has_failed_saves() const {
		return _terrain->get_streaming_dependency()->save_tracker->has_failures();
	}

	void set_stream(Ref<VoxelStream> stream) {
		_terrain->set_stream(stream);
	}

	void restart_stream() {
		_terrain->restart_stream();
	}

	// This also restarts the terrain
	void change_format() {
		Ref<zylann::voxel::godot::VoxelFormat> format;
		format.instantiate();
		format->set_channel_depth(
				zylann::voxel::godot::VoxelBuffer::ChannelId(CHANNEL), zylann::voxel::godot::VoxelBuffer::DEPTH_8_BIT
		);
		_terrain->set_format(format);
	}

	// The save is scheduled now, but doesn't run until the task is pushed
	SaveBlockDataTask *create_save_task(const std::shared_ptr<VoxelBuffer> voxels, const bool is_generator_output) {
		return ZN_NEW(SaveBlockDataTask(
				_terrain->get_volume_id(),
				Vector3i(),
				0,
				voxels,
				_terrain->get_streaming_dependency(),
				nullptr,
				false,
				is_generator_output
		));
	}

	void save_generator_output(const int value) {
		VoxelEngine::get_singleton().push_async_io_task(create_save_task(create_block(value), true));
	}

private:
	VoxelTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
};

// Terrain with automatic loading turned off: blocks are added by hand, like those a game receives from elsewhere
class ManualLoadingTester : public IOTester {
public:
	ManualLoadingTester(SceneTree &tree, Ref<VoxelStream> stream) {
		_terrain = memnew(VoxelTerrain);
		_terrain->set_automatic_loading_enabled(false);
		_terrain->set_stream(stream);
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ 32, 32 });
		view_blocks();
	}

	~ManualLoadingTester() override {
		release_threads();
		release_io();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	void process() override {
		_terrain->notification(Node::NOTIFICATION_PROCESS);
		VoxelEngine::get_singleton().process();
	}

	void view_blocks() {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, Vector3(8, 8, 8));
		process();
	}

	void unload_blocks() {
		VoxelEngine::get_singleton().set_viewer_position(_viewer_id, Vector3(10000, 0, 0));
		process();
	}

	void add_block(const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
		voxels->create(Vector3iUtil::create(_terrain->get_data_block_size()));
		ZN_TEST_ASSERT(_terrain->try_set_block_data(bpos, voxels));
		_added_buffers.push_back(voxels);
	}

	void edit(const Vector3i bpos, const int value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(bpos * _terrain->get_data_block_size() + EDIT_POSITION, value);
	}

	bool has_block(const Vector3i bpos) const {
		return _terrain->has_data_block(bpos);
	}

	void wait_until_added_buffers_are_freed() {
		wait_until([this]() {
			for (const std::weak_ptr<VoxelBuffer> &buffer : _added_buffers) {
				if (!buffer.expired()) {
					return false;
				}
			}
			return true;
		});
		_added_buffers.clear();
	}

	bool has_failed_saves() const {
		return _terrain->get_streaming_dependency()->save_tracker->has_failures();
	}

private:
	VoxelTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	StdVector<std::weak_ptr<VoxelBuffer>> _added_buffers;
};

class LodTerrainTester : public IOTester {
public:
	LodTerrainTester(SceneTree &tree, Ref<VoxelStream> stream) {
		_terrain = memnew(VoxelLodTerrain);
		_terrain->set_stream(stream);
		_terrain->set_lod_count(1);
		_terrain->set_voxel_bounds(Box3i(Vector3i(), Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2)));
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ 32, 32 });
		engine.set_viewer_position(_viewer_id, Vector3(8, 8, 8));
		// Otherwise loading tasks can still see the previous viewers, and be dropped because those are too far
		engine.sync_viewers_task_priority_data();
		wait_until([this]() { return _terrain->get_storage().has_block(Vector3i(), 0); });
	}

	~LodTerrainTester() override {
		release_threads();
		release_io();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	void process() override {
		_terrain->notification(Node::NOTIFICATION_PROCESS);
		VoxelEngine::get_singleton().process();
	}

	void edit_and_save(const int value, const int expected_saves) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(EDIT_POSITION, value);
		Ref<VoxelSaveCompletionTracker> tracker = _terrain->call("save_modified_blocks");
		ZN_TEST_ASSERT(tracker.is_valid());
		// The additional task is the flush
		ZN_TEST_ASSERT(tracker->get_total_tasks() == expected_saves + 1);
	}

private:
	VoxelLodTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
};

// Without a generator, meshing blocks that have no voxels prints errors
class AirGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelGenerator::VoxelQueryData input) override {
		Result result;
		return result;
	}

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}
};

// Terrain of 8 blocks, of any of the two types. All are loaded or unloaded by moving a viewer.
class SaveTester : public IOTester {
public:
	enum TerrainType { FIXED_LOD, VARIABLE_LOD, TERRAIN_TYPE_COUNT };

	static constexpr int BLOCK_COUNT = 8;

	SaveTester(SceneTree &tree, Ref<VoxelStream> stream, const TerrainType type) : _type(type) {
		const Box3i bounds(Vector3i(), Vector3iUtil::create(2 << constants::DEFAULT_BLOCK_SIZE_PO2));
		if (type == FIXED_LOD) {
			VoxelTerrain *terrain = memnew(VoxelTerrain);
			terrain->set_bounds(bounds);
			_terrain = terrain;
		} else {
			// The second LOD is a single block
			VoxelLodTerrain *terrain = memnew(VoxelLodTerrain);
			terrain->set_lod_count(2);
			terrain->set_voxel_bounds(bounds);
			_terrain = terrain;
		}
		// With several LODs, blocks of the first one only load once those of the second one have a mesh
		Ref<VoxelMesherCubes> mesher;
		mesher.instantiate();
		_terrain->set_mesher(mesher);
		_terrain->set_generator(Ref<VoxelGenerator>(memnew(AirGenerator)));
		_terrain->set_stream(stream);
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ 64, 64 });
		load_blocks();
	}

	~SaveTester() override {
		release_io();
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		remove_terrain();
	}

	void remove_terrain() {
		if (_terrain != nullptr) {
			_terrain->get_parent()->remove_child(_terrain);
			memdelete(_terrain);
			_terrain = nullptr;
		}
	}

	void process() override {
		if (_terrain != nullptr) {
			_terrain->notification(Node::NOTIFICATION_PROCESS);
		}
		VoxelEngine::get_singleton().process();
	}

	static Vector3i get_block_position(const int i) {
		return Vector3i(i & 1, (i >> 1) & 1, i >> 2);
	}

	void load_blocks() {
		move_viewer(Vector3(16, 16, 16));
		wait_until([this]() {
			return get_loaded_block_count() == BLOCK_COUNT &&
					(_type == FIXED_LOD || _terrain->get_storage().has_block(Vector3i(), 1));
		});
	}

	// Modified blocks get saved, but trackers created earlier don't know
	void unload_blocks() {
		move_viewer(Vector3(10000, 0, 0));
		wait_until([this]() { return get_loaded_block_count() == 0; });
	}

	void edit(const int begin_index, const int end_index, const int first_value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		for (int i = begin_index; i < end_index; ++i) {
			tool->set_voxel(
					get_block_position(i) * (1 << constants::DEFAULT_BLOCK_SIZE_PO2) + EDIT_POSITION, first_value + i
			);
		}
	}

	// Edits also modify the block of the second LOD. It is saved when it unloads too, or by the call.
	int get_additional_save_count() const {
		return _type == FIXED_LOD ? 0 : 1;
	}

	Ref<VoxelSaveCompletionTracker> save(const int expected_saves) {
		Ref<VoxelSaveCompletionTracker> tracker = _terrain->call("save_modified_blocks");
		ZN_TEST_ASSERT(tracker.is_valid());
		// The additional task is the flush
		ZN_TEST_ASSERT(tracker->get_total_tasks() == expected_saves + 1);
		return tracker;
	}

	void wait_for_tracker(const VoxelSaveCompletionTracker &tracker) {
		wait_until([&tracker]() { return tracker.is_complete(); });
		ZN_TEST_ASSERT(tracker.get_remaining_tasks() == 0);
		ZN_TEST_ASSERT(!tracker.is_aborted());
	}

	VoxelNode &get_terrain() {
		return *_terrain;
	}

	// Blocks edited with `edit`
	void check_loaded_blocks(const int first_value) {
		int block_count = 0;
		_terrain->get_storage().for_each_block_at_lod_r(
				[&block_count, first_value](const Vector3i bpos, const VoxelDataBlock &block) {
					const int i = bpos.x + bpos.y * 2 + bpos.z * 4;
					ZN_TEST_ASSERT(block.has_voxels());
					ZN_TEST_ASSERT(
							block.get_voxels_const().get_voxel(EDIT_POSITION, CHANNEL) ==
							static_cast<uint64_t>(first_value + i)
					);
					++block_count;
				},
				0
		);
		ZN_TEST_ASSERT(block_count == BLOCK_COUNT);
	}

	// The terrain must not have copies of blocks that are saved. If it had, blocks would not come from the stream.
	// Changes all blocks in the stream.
	void check_no_copy_is_left(VoxelStream &stream) {
		wait_for_io();
		unload_blocks();
		static constexpr int other_value = 200;
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			std::shared_ptr<VoxelBuffer> voxels = create_block(other_value);
			VoxelStream::VoxelQueryData q{ *voxels, get_block_position(i), 0, VoxelStream::RESULT_ERROR };
			stream.save_voxel_block(q);
		}
		if (_type == VARIABLE_LOD) {
			std::shared_ptr<VoxelBuffer> voxels = create_block(other_value);
			VoxelStream::VoxelQueryData q{ *voxels, Vector3i(), 1, VoxelStream::RESULT_ERROR };
			stream.save_voxel_block(q);
		}
		load_blocks();
		const unsigned int lod_count = _type == VARIABLE_LOD ? 2 : 1;
		for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
			int block_count = 0;
			_terrain->get_storage().for_each_block_at_lod_r(
					[&block_count](const Vector3i bpos, const VoxelDataBlock &block) {
						ZN_TEST_ASSERT(block.has_voxels());
						ZN_TEST_ASSERT(block.get_voxels_const().get_voxel(EDIT_POSITION, CHANNEL) == other_value);
						++block_count;
					},
					lod_index
			);
			ZN_TEST_ASSERT(block_count == (lod_index == 0 ? BLOCK_COUNT : 1));
		}
	}

private:
	void move_viewer(const Vector3 position) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		engine.set_viewer_position(_viewer_id, position);
		// Otherwise loading tasks can still see the previous position, and be dropped because it is too far
		engine.sync_viewers_task_priority_data();
		process();
	}

	int get_loaded_block_count() const {
		int count = 0;
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			if (_terrain->get_storage().has_block(get_block_position(i), 0)) {
				++count;
			}
		}
		return count;
	}

	TerrainType _type;
	VoxelNode *_terrain = nullptr;
	ViewerID _viewer_id;
};

// Remembers what was called, and in which thread
class RecordingStream : public VoxelStreamMemory {
public:
	enum CallType { CALL_LOAD, CALL_SAVE, CALL_FLUSH };

	void load_voxel_blocks(Span<VoxelQueryData> p_blocks) override {
		record(CALL_LOAD);
		VoxelStreamMemory::load_voxel_blocks(p_blocks);
	}

	void save_voxel_blocks(Span<VoxelQueryData> p_blocks) override {
		record(CALL_SAVE);
		for (VoxelQueryData &q : p_blocks) {
			if ((_refused_lods & (1 << q.lod_index)) != 0) {
				q.result = RESULT_ERROR;
			} else {
				VoxelStreamMemory::save_voxel_blocks(Span<VoxelQueryData>(&q, 1));
			}
		}
	}

	// Saves of blocks of these LODs fail, one bit each
	void set_refused_lods(const uint32_t lods_mask) {
		_refused_lods = lods_mask;
	}

	bool flush() override {
		record(CALL_FLUSH);
		return true;
	}

	// Call this around loads done by the test itself, in the main thread
	void set_test_is_reading(const bool reading) {
		_test_is_reading = reading;
	}

	void clear_calls() {
		MutexLock mlock(_calls_mutex);
		_calls.clear();
	}

	// The given number of saves, then the given number of flushes, and nothing else
	void check_calls(const unsigned int save_count, const unsigned int flush_count) {
		MutexLock mlock(_calls_mutex);
		ZN_TEST_ASSERT(_calls.size() == save_count + flush_count);
		for (unsigned int i = 0; i < _calls.size(); ++i) {
			ZN_TEST_ASSERT(_calls[i] == (i < save_count ? CALL_SAVE : CALL_FLUSH));
		}
	}

	bool was_called_by_main_thread() const {
		return _called_by_main_thread;
	}

private:
	void record(const CallType type) {
		if (Thread::get_caller_id() == _main_thread_id) {
			if (_test_is_reading) {
				return;
			}
			_called_by_main_thread = true;
		}
		MutexLock mlock(_calls_mutex);
		_calls.push_back(type);
	}

	// Tests create streams in the main thread
	const Thread::ID _main_thread_id = Thread::get_caller_id();
	std::atomic_bool _called_by_main_thread = { false };
	bool _test_is_reading = false;
	std::atomic_uint32_t _refused_lods = { 0 };
	StdVector<CallType> _calls;
	Mutex _calls_mutex;
};

int get_saved_voxel(
		VoxelStream &stream,
		const Vector3i bpos = Vector3i(),
		const uint8_t lod_index = 0,
		const Vector3i position_in_block = EDIT_POSITION
) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
	VoxelStream::VoxelQueryData q{ voxels, bpos, lod_index, VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	return q.result == VoxelStream::RESULT_BLOCK_FOUND ? voxels.get_voxel(position_in_block, CHANNEL) : -1;
}

// Blocks edited with `SaveTester::edit`
void check_saved_blocks(VoxelStream &stream, const int begin_index, const int end_index, const int first_value) {
	for (int i = begin_index; i < end_index; ++i) {
		ZN_TEST_ASSERT(get_saved_voxel(stream, SaveTester::get_block_position(i)) == first_value + i);
	}
}

void check_saved_blocks(RecordingStream &stream, const int begin_index, const int end_index, const int first_value) {
	stream.set_test_is_reading(true);
	check_saved_blocks(static_cast<VoxelStream &>(stream), begin_index, end_index, first_value);
	stream.set_test_is_reading(false);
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

// If blocks can't be written to a region file, like with a full disk, the tracker tells it, and the terrain keeps the
// edit until it can be saved
void test_voxel_terrain_failed_write_of_region_file() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_directory(test_dir.get_path());
	{
		// The region already has another block
		std::shared_ptr<VoxelBuffer> voxels = create_block(1);
		VoxelStream::VoxelQueryData q{ *voxels, Vector3i(1, 0, 0), 0, VoxelStream::RESULT_ERROR };
		stream->save_voxel_block(q);
		ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
		ZN_TEST_ASSERT(stream->flush());
	}
	const String region_path = test_dir.get_path().path_join("regions/lod0/r.0.0.0.vxr");
	const uint64_t header_size = 20 + 16 * 16 * 16 * sizeof(uint32_t);
	const uint64_t sector_size = 512;
	// The edited block is behind the other one
	const uint64_t block_begin = header_size + sector_size;

	TerrainTester tester(*tree, stream);
	// The first time, the block is new, and the second time it replaces the previous version
	for (const int value : { 10, 20 }) {
		tester.edit(value);
		{
			FileWriteBlocker blocker(region_path, block_begin);
			ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
			tester.unload_block();
			tester.load_block();
			ZN_TEST_ASSERT(tester.get_voxel() == value);
			ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
			tester.edit(value + 1);
			ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
		}
		ZN_TEST_ASSERT(tester.has_failed_saves());
		ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait()->has_failed());
		ZN_TEST_ASSERT(!tester.has_failed_saves());

		Ref<VoxelStreamRegionFiles> stream2;
		stream2.instantiate();
		stream2->set_directory(test_dir.get_path());
		ZN_TEST_ASSERT(get_saved_voxel(**stream2) == value + 1);
	}
}

// A save that failed is requested again by the next explicit save, whether the block is still loaded or not
void test_voxel_terrain_failed_save_is_saved_again() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int variant = 0; variant < 3; ++variant) {
		zylann::testing::TestDirectory test_dir;
		ZN_TEST_ASSERT(test_dir.is_valid());
		// Every save fails until there is a directory to write to
		Ref<VoxelStreamRegionFiles> stream;
		stream.instantiate();
		TerrainTester tester(*tree, stream);

		tester.edit(1);
		if (variant == 0) {
			ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
		} else {
			tester.unload_block();
			tester.wait_for_io();
		}
		stream->set_directory(test_dir.get_path());

		// Not by itself
		tester.process();
		tester.wait_for_io();
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == -1);

		if (variant == 2) {
			// Twice, but it must be saved only once
			tester.save_block();
			tester.save_block();
		}
		ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait()->has_failed());
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
		ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
	}
}

void test_voxel_terrain_retried_save_does_not_overwrite_newer() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	{
		// Every save fails until there is a directory to write to
		Ref<VoxelStreamRegionFiles> stream;
		stream.instantiate();
		TerrainTester tester(*tree, stream);

		// The block has a newer edit that is not saved yet
		tester.edit(1);
		ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
		tester.edit(2);
		ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());

		// The newer edit is already in the list of blocks to save
		tester.edit(3);
		tester.save_block();
		tester.save_block();
		stream->set_directory(test_dir.get_path());
		ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait()->has_failed());
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 3);
	}
	{
		Ref<VoxelStreamRegionFiles> stream;
		stream.instantiate();
		TerrainTester tester(*tree, stream);

		// The save of the newer edit is pending
		tester.edit(4);
		ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
		stream->set_directory(test_dir.get_path());
		tester.block_io();
		tester.edit(5);
		tester.save_modified_blocks_with_tracker(1);
		// Nothing new, but it waits for the pending one too
		tester.save_modified_blocks_with_tracker(1);
		tester.release_io();
		tester.wait_for_io();
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 5);
	}
	{
		Ref<VoxelStreamRegionFiles> stream;
		stream.instantiate();
		TerrainTester tester(*tree, stream);

		// A save older than the one that failed runs after that one was tried again
		SaveBlockDataTask *older_save = tester.create_save_task(create_block(6), false);
		tester.edit(7);
		tester.save_modified_blocks();
		tester.wait_for_io(1);
		ZN_TEST_ASSERT(tester.has_failed_saves());
		stream->set_directory(test_dir.get_path());
		// Trackers wait for the older save too
		Ref<VoxelSaveCompletionTracker> tracker = tester.save_modified_blocks_with_tracker(2);
		tester.wait_for_io(1);
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 7);
		ZN_TEST_ASSERT(!tracker->is_complete());
		VoxelEngine::get_singleton().push_async_io_task(older_save);
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 7);
		ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
	}
}

void test_voxel_terrain_restart_keeps_pending_saves() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int variant = 0; variant < 3; ++variant) {
		Ref<VoxelStreamMemory> stream;
		stream.instantiate();
		TerrainTester tester(*tree, stream);

		tester.block_io();
		tester.edit(1);
		if (variant == 2) {
			// Only requested: the terrain restarts before it could schedule the save
			tester.save_block();
		} else {
			tester.save_modified_blocks();
		}
		if (variant == 1) {
			tester.change_format();
		} else {
			tester.restart_stream();
		}
		// The stream can't answer, so this is not the version it has
		tester.load_block();
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == -1);
		ZN_TEST_ASSERT(tester.get_voxel() == 1);

		tester.edit(2);
		tester.save_modified_blocks();
		tester.release_io();
		tester.wait_for_io();
		ZN_TEST_ASSERT(tester.get_voxel() == 2);
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 2);
		ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
	}
}

void test_voxel_terrain_restart_keeps_failed_saves() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	tester.edit(1);
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
	tester.restart_stream();
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 1);

	stream->set_directory(test_dir.get_path());
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait()->has_failed());
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
}

// The terrain must forget its copy when it is told that a save requested before it restarted is done
void test_voxel_terrain_restart_releases_saved_blocks() {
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
	tester.restart_stream();
	tester.release_io();
	tester.wait_for_io();

	// If the copy was still there, the block would not come from the stream
	std::shared_ptr<VoxelBuffer> other_voxels = create_block(2);
	VoxelStream::VoxelQueryData q{ *other_voxels, Vector3i(), 0, VoxelStream::RESULT_ERROR };
	stream->save_voxel_block(q);
	tester.load_block();
	tester.unload_block();
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 2);
}

void test_voxel_terrain_unsaved_blocks_do_not_go_to_another_stream() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamRegionFiles> failing_stream;
	failing_stream.instantiate();
	TerrainTester tester(*tree, failing_stream);

	tester.edit(1);
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
	tester.edit(2);
	tester.save_block();

	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	tester.set_stream(stream);
	tester.load_block();
	ZN_TEST_ASSERT(tester.get_voxel() == 0);
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
	tester.wait_for_io();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == -1);
}

// Blocks that were edited, then unloaded, used to pile up in memory when automatic loading was off
void test_voxel_terrain_save_unloaded_blocks_without_automatic_loading() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	ManualLoadingTester tester(*tree, stream);

	const Vector3i unedited_block_position(0, 1, 0);
	StdVector<Vector3i> edited_block_positions;
	edited_block_positions.push_back(Vector3i(0, 0, 0));
	edited_block_positions.push_back(Vector3i(1, 0, 0));
	edited_block_positions.push_back(Vector3i(-1, -1, 0));

	// The second time, blocks are already in the stream
	for (int value = 1; value <= 2; ++value) {
		tester.view_blocks();
		tester.add_block(unedited_block_position);
		for (const Vector3i bpos : edited_block_positions) {
			tester.add_block(bpos);
			tester.edit(bpos, value);
		}

		tester.unload_blocks();
		for (const Vector3i bpos : edited_block_positions) {
			ZN_TEST_ASSERT(!tester.has_block(bpos));
		}
		tester.wait_until_added_buffers_are_freed();

		for (const Vector3i bpos : edited_block_positions) {
			ZN_TEST_ASSERT(get_saved_voxel(**stream, bpos) == value);
		}
		ZN_TEST_ASSERT(get_saved_voxel(**stream, unedited_block_position) == -1);
		ZN_TEST_ASSERT(!tester.has_failed_saves());
	}
}

// Saves done when unloading are tracked like any other: their failure is reported until the block is saved
void test_voxel_terrain_failed_save_without_automatic_loading_is_reported() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	// Every save fails because there is no directory to write to
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	ManualLoadingTester tester(*tree, stream);

	tester.add_block(Vector3i());
	tester.edit(Vector3i(), 1);
	tester.unload_blocks();
	tester.wait_for_io();
	ZN_TEST_ASSERT(tester.has_failed_saves());

	stream->set_directory(test_dir.get_path());
	tester.view_blocks();
	tester.add_block(Vector3i());
	tester.edit(Vector3i(), 2);
	tester.unload_blocks();
	tester.wait_for_io();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 2);
	ZN_TEST_ASSERT(!tester.has_failed_saves());
}

void test_block_save_tracker() {
	const BlockSaveTracker::Block block{ Vector3i(1, 2, 3), 0, false };
	const BlockSaveTracker::Block block_instances{ block.position, block.lod_index, true };
	const BlockSaveTracker::Block block_lod1{ block.position, 1, false };
	BlockSaveTracker tracker;

	// A save in progress is not a failure
	uint64_t id = tracker.begin_save(block);
	ZN_TEST_ASSERT(!tracker.has_failures());
	tracker.end_save(block, id, false);
	ZN_TEST_ASSERT(tracker.has_failures());

	// Other saves at the same position don't count for this one
	tracker.end_save(block_instances, tracker.begin_save(block_instances), true);
	tracker.end_save(block_lod1, tracker.begin_save(block_lod1), true);
	ZN_TEST_ASSERT(tracker.has_failures());

	id = tracker.begin_save(block);
	ZN_TEST_ASSERT(!tracker.has_failures());
	tracker.end_save(block, id, true);
	ZN_TEST_ASSERT(!tracker.has_failures());

	// Saves may not run in the order they were scheduled: only the newest one counts
	uint64_t older_id = tracker.begin_save(block);
	id = tracker.begin_save(block);
	tracker.end_save(block, id, false);
	// The older version is better than nothing
	ZN_TEST_ASSERT(!tracker.is_newer_save_written(block, older_id));
	tracker.end_save(block, older_id, true);
	ZN_TEST_ASSERT(tracker.has_failures());

	older_id = tracker.begin_save(block);
	id = tracker.begin_save(block);
	tracker.end_save(block, older_id, false);
	ZN_TEST_ASSERT(!tracker.has_failures());
	tracker.end_save(block, id, true);
	ZN_TEST_ASSERT(!tracker.has_failures());

	// An older save must be skipped once a newer one is written
	older_id = tracker.begin_save(block);
	id = tracker.begin_save(block);
	const uint64_t instances_id = tracker.begin_save(block_instances);
	ZN_TEST_ASSERT(!tracker.is_newer_save_written(block, older_id));
	tracker.end_save(block, id, true);
	ZN_TEST_ASSERT(tracker.is_newer_save_written(block, older_id));
	ZN_TEST_ASSERT(!tracker.is_newer_save_written(block, tracker.begin_save(block)));
	ZN_TEST_ASSERT(!tracker.is_newer_save_written(block_instances, instances_id));
}

void test_block_save_tracker_is_failed() {
	const BlockSaveTracker::Block block{ Vector3i(1, 2, 3), 0, false };
	BlockSaveTracker tracker;
	const uint64_t save1 = tracker.begin_save(block);
	const uint64_t save2 = tracker.begin_save(block);
	ZN_TEST_ASSERT(!tracker.is_failed(block, save2));
	tracker.end_save(block, save2, false);
	ZN_TEST_ASSERT(tracker.is_failed(block, save2));
	ZN_TEST_ASSERT(!tracker.is_failed(block, save1));
	// An older version doesn't replace the one that failed
	tracker.end_save(block, save1, true);
	ZN_TEST_ASSERT(tracker.is_failed(block, save2));

	const uint64_t save3 = tracker.begin_save(block);
	ZN_TEST_ASSERT(!tracker.is_failed(block, save2));
	ZN_TEST_ASSERT(!tracker.is_failed(block, save3));
	tracker.end_save(block, save3, true);
	ZN_TEST_ASSERT(!tracker.is_failed(block, save3));
}

void test_block_save_tracker_forgets_saved_blocks() {
	BlockSaveTracker tracker;
	for (int i = 0; i < 100; ++i) {
		const BlockSaveTracker::Block block{ Vector3i(i, 0, 0), 0, false };
		const uint64_t older_id = tracker.begin_save(block);
		const uint64_t id = tracker.begin_save(block);
		tracker.end_save(block, id, true);
		ZN_TEST_ASSERT(tracker.debug_get_block_count() == 1);
		tracker.end_save(block, older_id, true);
		ZN_TEST_ASSERT(tracker.debug_get_block_count() == 0);
	}
}

namespace {

std::shared_ptr<AsyncDependencyTracker> make_tracker() {
	return make_shared_instance<AsyncDependencyTracker>();
}

// Does what the task of a save does after writing
unsigned int end_save_and_flush(
		BlockSaveTracker &save_tracker,
		const BlockSaveTracker::Block &block,
		const uint64_t save_id,
		const bool success
) {
	unsigned int flush_count = 0;
	for (const std::shared_ptr<AsyncDependencyTracker> &tracker : save_tracker.end_save(block, save_id, success)) {
		// Only the flush is left
		ZN_TEST_ASSERT(tracker->get_remaining_count() == 1);
		tracker->post_complete();
		++flush_count;
	}
	return flush_count;
}

} // namespace

void test_block_save_tracker_groups() {
	const BlockSaveTracker::Block block_a{ Vector3i(1, 2, 3), 0, false };
	const BlockSaveTracker::Block block_b{ Vector3i(4, 5, 6), 0, false };
	const BlockSaveTracker::Block block_a_instances{ block_a.position, block_a.lod_index, true };
	BlockSaveTracker save_tracker;

	// Nothing is pending: the caller must flush
	std::shared_ptr<AsyncDependencyTracker> tracker = make_tracker();
	ZN_TEST_ASSERT(!save_tracker.add_group(tracker));
	ZN_TEST_ASSERT(tracker->get_remaining_count() == 1);
	ZN_TEST_ASSERT(!tracker->has_failed());

	// Saves that are pending are included, also of the same block, and those that begin later are not
	const uint64_t save_a1 = save_tracker.begin_save(block_a);
	const uint64_t save_a2 = save_tracker.begin_save(block_a);
	const uint64_t save_ai = save_tracker.begin_save(block_a_instances);
	const uint64_t save_b = save_tracker.begin_save(block_b);
	tracker = make_tracker();
	ZN_TEST_ASSERT(save_tracker.add_group(tracker));
	ZN_TEST_ASSERT(tracker->get_remaining_count() == 5);
	const uint64_t later_save_a = save_tracker.begin_save(block_a);
	const uint64_t later_save_b = save_tracker.begin_save(block_b);
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_a, later_save_a, true) == 0);
	ZN_TEST_ASSERT(tracker->get_remaining_count() == 5);

	// In any order
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_b, save_b, true) == 0);
	ZN_TEST_ASSERT(tracker->get_remaining_count() == 4);
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_a, save_a2, true) == 0);
	ZN_TEST_ASSERT(tracker->get_remaining_count() == 3);
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_a, save_a1, true) == 0);
	ZN_TEST_ASSERT(tracker->get_remaining_count() == 2);
	ZN_TEST_ASSERT(!tracker->is_complete());
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_a_instances, save_ai, true) == 1);
	ZN_TEST_ASSERT(tracker->is_complete());
	ZN_TEST_ASSERT(!tracker->has_failed());
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_b, later_save_b, true) == 0);
}

void test_block_save_tracker_overlapping_groups() {
	const BlockSaveTracker::Block block_a{ Vector3i(1, 2, 3), 0, false };
	const BlockSaveTracker::Block block_b{ Vector3i(4, 5, 6), 0, false };
	BlockSaveTracker save_tracker;

	const uint64_t save_a = save_tracker.begin_save(block_a);
	std::shared_ptr<AsyncDependencyTracker> tracker_a = make_tracker();
	ZN_TEST_ASSERT(save_tracker.add_group(tracker_a));
	const uint64_t save_b = save_tracker.begin_save(block_b);
	std::shared_ptr<AsyncDependencyTracker> tracker_ab1 = make_tracker();
	std::shared_ptr<AsyncDependencyTracker> tracker_ab2 = make_tracker();
	ZN_TEST_ASSERT(save_tracker.add_group(tracker_ab1));
	ZN_TEST_ASSERT(save_tracker.add_group(tracker_ab2));
	ZN_TEST_ASSERT(tracker_a->get_remaining_count() == 2);
	ZN_TEST_ASSERT(tracker_ab1->get_remaining_count() == 3);
	ZN_TEST_ASSERT(tracker_ab2->get_remaining_count() == 3);

	// The failure only belongs to the groups that include this save
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_b, save_b, false) == 0);
	ZN_TEST_ASSERT(tracker_a->get_remaining_count() == 2);

	// The same save is the last one of all groups, and each gets its flush
	ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block_a, save_a, true) == 3);
	ZN_TEST_ASSERT(tracker_a->is_complete());
	ZN_TEST_ASSERT(tracker_ab1->is_complete());
	ZN_TEST_ASSERT(tracker_ab2->is_complete());
	ZN_TEST_ASSERT(!tracker_a->has_failed());
	ZN_TEST_ASSERT(tracker_ab1->has_failed());
	ZN_TEST_ASSERT(tracker_ab2->has_failed());
}

void test_block_save_tracker_failed_groups() {
	const BlockSaveTracker::Block block{ Vector3i(1, 2, 3), 0, false };
	const BlockSaveTracker::Block other_block{ Vector3i(4, 5, 6), 0, false };

	struct Case {
		bool older_succeeds;
		bool newer_succeeds;
		bool older_ends_first;
		bool expected_failure;
	};
	const Case cases[] = {
		// The newer version was written
		{ false, true, true, false },
		{ false, true, false, false },
		{ true, true, true, false },
		{ true, true, false, false },
		// An older version doesn't replace the one that failed
		{ true, false, true, true },
		{ true, false, false, true },
		{ false, false, true, true },
		{ false, false, false, true },
	};
	for (const Case &c : cases) {
		BlockSaveTracker save_tracker;
		const uint64_t older_save = save_tracker.begin_save(block);
		const uint64_t newer_save = save_tracker.begin_save(block);
		std::shared_ptr<AsyncDependencyTracker> tracker = make_tracker();
		ZN_TEST_ASSERT(save_tracker.add_group(tracker));
		if (c.older_ends_first) {
			ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block, older_save, c.older_succeeds) == 0);
			ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block, newer_save, c.newer_succeeds) == 1);
		} else {
			ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block, newer_save, c.newer_succeeds) == 0);
			ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block, older_save, c.older_succeeds) == 1);
		}
		ZN_TEST_ASSERT(tracker->is_complete());
		ZN_TEST_ASSERT(tracker->has_failed() == c.expected_failure);
	}

	// Saves that began after the group don't change its result
	for (int later_save_succeeds = 0; later_save_succeeds < 2; ++later_save_succeeds) {
		BlockSaveTracker save_tracker;
		const uint64_t save = save_tracker.begin_save(block);
		std::shared_ptr<AsyncDependencyTracker> tracker = make_tracker();
		ZN_TEST_ASSERT(save_tracker.add_group(tracker));
		const uint64_t later_save = save_tracker.begin_save(block);
		const bool save_succeeds = later_save_succeeds == 0;
		ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block, save, save_succeeds) == 1);
		ZN_TEST_ASSERT(end_save_and_flush(save_tracker, block, later_save, !save_succeeds) == 0);
		ZN_TEST_ASSERT(tracker->has_failed() == !save_succeeds);
	}

	// A block that failed before the group is a failure, unless the group includes another save of it
	{
		BlockSaveTracker save_tracker;
		end_save_and_flush(save_tracker, block, save_tracker.begin_save(block), false);
		const uint64_t other_save = save_tracker.begin_save(other_block);
		std::shared_ptr<AsyncDependencyTracker> tracker_without_block = make_tracker();
		ZN_TEST_ASSERT(save_tracker.add_group(tracker_without_block));
		const uint64_t save = save_tracker.begin_save(block);
		std::shared_ptr<AsyncDependencyTracker> tracker_with_block = make_tracker();
		ZN_TEST_ASSERT(save_tracker.add_group(tracker_with_block));
		end_save_and_flush(save_tracker, block, save, true);
		ZN_TEST_ASSERT(end_save_and_flush(save_tracker, other_block, other_save, true) == 2);
		ZN_TEST_ASSERT(tracker_without_block->has_failed());
		ZN_TEST_ASSERT(!tracker_with_block->has_failed());
	}

	// Also if there is nothing to save
	{
		BlockSaveTracker save_tracker;
		end_save_and_flush(save_tracker, block, save_tracker.begin_save(block), false);
		std::shared_ptr<AsyncDependencyTracker> tracker = make_tracker();
		ZN_TEST_ASSERT(!save_tracker.add_group(tracker));
		ZN_TEST_ASSERT(tracker->has_failed());
	}
}

// One flush for each call, after all saves the call waits for
void test_voxel_terrain_save_flushes_once() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		Ref<RecordingStream> stream;
		stream.instantiate();
		SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
		const int additional_saves = tester.get_additional_save_count();

		const int edit_counts[] = { 0, 1, SaveTester::BLOCK_COUNT };
		for (const int edit_count : edit_counts) {
			const int save_count = edit_count == 0 ? 0 : edit_count + additional_saves;

			// Without waiting for anything
			tester.wait_for_io();
			stream->clear_calls();
			tester.edit(0, edit_count, 1);
			Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());
			stream->check_calls(save_count, 1);

			// Two calls wait for the same saves
			tester.wait_for_io();
			stream->clear_calls();
			tester.block_io();
			tester.edit(0, edit_count, 2);
			tracker = tester.save(save_count);
			Ref<VoxelSaveCompletionTracker> tracker2 = tester.save(save_count);
			ZN_TEST_ASSERT(!tracker->is_complete());
			tester.release_io();
			tester.wait_for_tracker(**tracker);
			tester.wait_for_tracker(**tracker2);
			ZN_TEST_ASSERT(!tracker->has_failed());
			ZN_TEST_ASSERT(!tracker2->has_failed());
			stream->check_calls(save_count, 2);
			check_saved_blocks(**stream, 0, edit_count, 2);

			// Blocks that unloaded before the call
			tester.wait_for_io();
			stream->clear_calls();
			tester.block_io();
			tester.edit(0, edit_count, 3);
			tester.unload_blocks();
			tracker = tester.save(save_count);
			tester.release_io();
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());
			stream->check_calls(save_count, 1);
			check_saved_blocks(**stream, 0, edit_count, 3);
			tester.load_blocks();
		}

		// Nor when loading
		ZN_TEST_ASSERT(!stream->was_called_by_main_thread());
	}
}

// A save that can't be done must not prevent the others from being flushed
void test_voxel_terrain_save_without_voxels_still_flushes() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<RecordingStream> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	for (int bad_save_is_last = 0; bad_save_is_last < 2; ++bad_save_is_last) {
		tester.wait_for_io();
		stream->clear_calls();
		tester.edit(1 + bad_save_is_last);
		SaveBlockDataTask *bad_save = tester.create_save_task(nullptr, false);
		Ref<VoxelSaveCompletionTracker> tracker;
		if (bad_save_is_last == 0) {
			tester.block_io();
			VoxelEngine::get_singleton().push_async_io_task(bad_save);
			tracker = tester.save_modified_blocks_with_tracker(2);
			tester.release_io();
		} else {
			tracker = tester.save_modified_blocks_with_tracker(2);
			tester.wait_for_io(1);
			ZN_TEST_ASSERT(!tracker->is_complete());
			VoxelEngine::get_singleton().push_async_io_task(bad_save);
		}
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->is_aborted());
		// The newer version was written
		ZN_TEST_ASSERT(!tracker->has_failed());
		stream->check_calls(1, 1);
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1 + bad_save_is_last);
	}

	// Nothing newer
	tester.wait_for_io();
	stream->clear_calls();
	tester.block_io();
	VoxelEngine::get_singleton().push_async_io_task(tester.create_save_task(nullptr, false));
	Ref<VoxelSaveCompletionTracker> tracker = tester.save_modified_blocks_with_tracker(1);
	tester.release_io();
	tester.wait_for_tracker(**tracker);
	ZN_TEST_ASSERT(!tracker->is_aborted());
	ZN_TEST_ASSERT(tracker->has_failed());
	stream->check_calls(0, 1);
}

// Removing the last terrain waits for all tasks, so the tracker is complete right after it
void test_voxel_terrain_removed_while_saving() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		const int edit_counts[] = { 0, 1, SaveTester::BLOCK_COUNT };
		for (const int edit_count : edit_counts) {
			Ref<RecordingStream> stream;
			stream.instantiate();
			SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
			const int save_count = edit_count == 0 ? 0 : edit_count + tester.get_additional_save_count();

			tester.wait_for_io();
			stream->clear_calls();
			// So tasks are most likely running when the terrain is removed
			stream->set_artificial_save_latency_usec(2000);
			tester.block_io();
			tester.edit(0, edit_count, 1);
			tester.unload_blocks();
			Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count);
			// It would wait forever otherwise
			tester.release_io();
			tester.remove_terrain();

			ZN_TEST_ASSERT(tracker->is_complete());
			ZN_TEST_ASSERT(!tracker->is_aborted());
			ZN_TEST_ASSERT(!tracker->has_failed());
			stream->check_calls(save_count, 1);
			ZN_TEST_ASSERT(!stream->was_called_by_main_thread());
			check_saved_blocks(**stream, 0, edit_count, 1);
		}
	}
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
	ZN_TEST_ASSERT(tester.has_failed_saves());
	// Each save tries again
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());

	tester.load_block();
	tester.edit(2);
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());

	// Saves would work now, but the block is still not saved
	stream->set_directory(test_dir.get_path());
	ZN_TEST_ASSERT(tester.has_failed_saves());
	tester.restart_stream();
	tester.load_block();
	ZN_TEST_ASSERT(tester.has_failed_saves());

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

// Restarting the terrain does not cancel its pending saves
void test_voxel_terrain_older_save_after_restart_does_not_overwrite_newer() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	SaveBlockDataTask *older_save = tester.create_save_task(create_block(1), false);
	tester.restart_stream();
	tester.load_block();
	tester.edit(2);
	// The tracker waits for the older save too
	Ref<VoxelSaveCompletionTracker> tracker = tester.save_modified_blocks_with_tracker(2);
	tester.wait_for_io(1);
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 2);
	ZN_TEST_ASSERT(!tracker->is_complete());

	VoxelEngine::get_singleton().push_async_io_task(older_save);
	tester.wait_for_tracker(**tracker);
	ZN_TEST_ASSERT(!tracker->has_failed());
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 2);
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());
}

void test_voxel_terrain_generator_output_does_not_overwrite_edit() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const int generated_value = 7;
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	{
		TerrainTester tester(*tree, stream);

		// It is saved if there is nothing else
		tester.save_generator_output(generated_value);
		tester.wait_for_io();
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == generated_value);
	}
	// In any order. An edit can be pending when the block is generated, if the terrain restarted meanwhile.
	for (int edit_first = 0; edit_first < 2; ++edit_first) {
		stream.instantiate();
		TerrainTester tester(*tree, stream);
		tester.edit(1);
		tester.block_io();
		if (edit_first == 1) {
			tester.save_modified_blocks();
			tester.save_generator_output(generated_value);
		} else {
			tester.save_generator_output(generated_value);
			tester.save_modified_blocks();
		}
		tester.release_io();
		tester.wait_for_io();
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);

		// The edit was saved between the attempt to load the block and the end of its generation
		tester.save_generator_output(generated_value);
		tester.wait_for_io();
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
	}
}

void test_voxel_terrain_generator_output_does_not_change_failures() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const int generated_value = 7;
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	// Every save fails because there is no directory to write to
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	// It can be generated again, so nothing is lost
	tester.save_generator_output(generated_value);
	tester.wait_for_io();
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait(0)->has_failed());

	// Saving it does not save an edit that failed before
	tester.edit(1);
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait()->has_failed());
	stream->set_directory(test_dir.get_path());
	tester.save_generator_output(generated_value);
	tester.wait_for_io();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == generated_value);
	ZN_TEST_ASSERT(tester.has_failed_saves());
	ZN_TEST_ASSERT(!tester.save_modified_blocks_and_wait()->has_failed());
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
}

void test_voxel_terrain_save_without_voxels_fails() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	TerrainTester tester(*tree, stream);

	VoxelEngine::get_singleton().push_async_io_task(tester.create_save_task(nullptr, false));
	tester.wait_for_io();
	ZN_TEST_ASSERT(tester.save_modified_blocks_and_wait(0)->has_failed());
}

void test_voxel_lod_terrain_older_save_does_not_overwrite_newer() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	LodTerrainTester tester(*tree, stream);

	tester.block_io();
	const int last_version = 5;
	for (int version = 1; version <= last_version; ++version) {
		// The previous ones are still pending, so they are tracked too
		tester.edit_and_save(version, version);
	}
	tester.release_io();
	tester.wait_for_io();
	ZN_TEST_ASSERT(get_saved_voxel(**stream) == last_version);
}

namespace {
const uint32_t ALL_LODS = 0xffffffff;
}

// Blocks refused by the stream are saved by the next call, without another edit
void test_voxel_terrain_saves_refused_blocks_again() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		// The second time, blocks unload before the first call
		for (const bool unload : { false, true }) {
			Ref<RecordingStream> stream;
			stream.instantiate();
			SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
			const int save_count = SaveTester::BLOCK_COUNT + tester.get_additional_save_count();

			stream->set_refused_lods(ALL_LODS);
			tester.edit(0, SaveTester::BLOCK_COUNT, 1);
			if (unload) {
				tester.unload_blocks();
				tester.wait_for_io();
			}
			Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(tracker->has_failed());

			// Refused again
			tester.wait_for_io();
			tracker = tester.save(save_count);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(tracker->has_failed());

			// Not by itself
			tester.wait_for_io();
			stream->set_refused_lods(0);
			stream->clear_calls();
			for (int i = 0; i < 10; ++i) {
				tester.process();
			}
			tester.wait_for_io();
			stream->check_calls(0, 0);

			tester.block_io();
			tracker = tester.save(save_count);
			ZN_TEST_ASSERT(!tracker->has_failed());
			// These are pending now, so they are not requested twice
			Ref<VoxelSaveCompletionTracker> tracker2 = tester.save(save_count);
			tester.release_io();
			tester.wait_for_tracker(**tracker);
			tester.wait_for_tracker(**tracker2);
			ZN_TEST_ASSERT(!tracker->has_failed());
			ZN_TEST_ASSERT(!tracker2->has_failed());
			stream->check_calls(save_count, 2);
			check_saved_blocks(**stream, 0, SaveTester::BLOCK_COUNT, 1);

			tracker = tester.save(0);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());
			tester.check_no_copy_is_left(**stream);
		}
	}
}

// Only the block of LOD 1 is refused
void test_voxel_lod_terrain_saves_refused_lod_again() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	enum Variant { LOADED, UNLOADED, LOD_COUNT_REDUCED, RESTARTED, VARIANT_COUNT };
	// LODs get one voxel out of two
	const Vector3i edit_position(2, 4, 6);

	for (int variant = 0; variant < VARIANT_COUNT; ++variant) {
		Ref<RecordingStream> stream;
		stream.instantiate();
		SaveTester tester(*tree, stream, SaveTester::VARIABLE_LOD);
		VoxelLodTerrain *terrain = Object::cast_to<VoxelLodTerrain>(&tester.get_terrain());

		stream->set_refused_lods(1 << 1);
		Ref<VoxelTool> tool = terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(edit_position, 5);
		if (variant == UNLOADED) {
			tester.unload_blocks();
			tester.wait_for_io();
		}
		// If it unloaded, the block of LOD 0 is saved already
		Ref<VoxelSaveCompletionTracker> tracker = tester.save(variant == UNLOADED ? 1 : 2);
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(tracker->has_failed());
		ZN_TEST_ASSERT(get_saved_voxel(**stream, Vector3i(), 0, edit_position) == 5);
		ZN_TEST_ASSERT(get_saved_voxel(**stream, Vector3i(), 1, edit_position / 2) == -1);

		if (variant == LOD_COUNT_REDUCED) {
			terrain->set_lod_count(1);
		} else if (variant == RESTARTED) {
			terrain->restart_stream();
		}

		tester.wait_for_io();
		stream->set_refused_lods(0);
		tracker = tester.save(1);
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		ZN_TEST_ASSERT(get_saved_voxel(**stream, Vector3i(), 1, edit_position / 2) == 5);

		if (variant == LOD_COUNT_REDUCED) {
			tester.wait_for_io();
			terrain->set_lod_count(2);
		}
		tester.load_blocks();
		tester.check_no_copy_is_left(**stream);
	}
}

// Refused blocks can have newer edits. Old copies must not overwrite them, nor be saved in addition to them.
void test_voxel_terrain_refused_blocks_do_not_overwrite_newer() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	enum Variant {
		// The newer edits are saved by the call
		MODIFIED,
		// The same, but blocks unloaded and loaded again after the failure
		RELOADED,
		// Saves of the newer edits are pending when the call is made
		PENDING,
		// The same, because blocks unloaded
		UNLOADED,
		VARIANT_COUNT
	};
	const int edited_again_count = 3;

	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		for (int variant = 0; variant < VARIANT_COUNT; ++variant) {
			Ref<RecordingStream> stream;
			stream.instantiate();
			SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
			const int save_count = SaveTester::BLOCK_COUNT + tester.get_additional_save_count();

			stream->set_refused_lods(ALL_LODS);
			tester.edit(0, SaveTester::BLOCK_COUNT, 1);
			Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(tracker->has_failed());
			tester.wait_for_io();
			if (variant == RELOADED) {
				tester.unload_blocks();
				tester.load_blocks();
			}

			stream->set_refused_lods(0);
			stream->clear_calls();
			tester.block_io();
			tester.edit(0, edited_again_count, 100);
			if (variant == PENDING) {
				tester.save(save_count);
			} else if (variant == UNLOADED) {
				tester.unload_blocks();
			}
			tracker = tester.save(save_count);
			tester.release_io();
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());

			// Each block once
			stream->check_calls(save_count, variant == PENDING ? 2 : 1);
			check_saved_blocks(**stream, 0, edited_again_count, 100);
			check_saved_blocks(**stream, edited_again_count, SaveTester::BLOCK_COUNT, 1);
			tester.load_blocks();
			tester.check_no_copy_is_left(**stream);
		}
	}
}

// A save older than the refused one runs after that one was done again
void test_voxel_terrain_older_save_does_not_overwrite_refused_block() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		Ref<RecordingStream> stream;
		stream.instantiate();
		SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
		const int save_count = 1 + tester.get_additional_save_count();

		// Not scheduled yet
		SaveBlockDataTask *older_save = ZN_NEW(SaveBlockDataTask(
				tester.get_terrain().get_volume_id(),
				Vector3i(),
				0,
				create_block(50),
				tester.get_terrain().get_streaming_dependency(),
				nullptr,
				false
		));
		stream->set_refused_lods(ALL_LODS);
		tester.edit(0, 1, 1);
		tester.save(save_count + 1);
		tester.wait_for_io(1);

		stream->set_refused_lods(0);
		Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count + 1);
		tester.wait_for_io(1);
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
		ZN_TEST_ASSERT(!tracker->is_complete());
		VoxelEngine::get_singleton().push_async_io_task(older_save);
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		ZN_TEST_ASSERT(get_saved_voxel(**stream) == 1);
	}
}

void test_voxel_terrain_refused_blocks_do_not_go_to_another_stream() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		Ref<RecordingStream> stream;
		stream.instantiate();
		SaveTester tester(*tree, stream, SaveTester::TerrainType(type));

		stream->set_refused_lods(ALL_LODS);
		tester.edit(0, SaveTester::BLOCK_COUNT, 1);
		Ref<VoxelSaveCompletionTracker> tracker =
				tester.save(SaveTester::BLOCK_COUNT + tester.get_additional_save_count());
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(tracker->has_failed());

		Ref<RecordingStream> other_stream;
		other_stream.instantiate();
		tester.get_terrain().set_stream(other_stream);
		tester.load_blocks();
		tester.wait_for_io();
		other_stream->clear_calls();
		tracker = tester.save(0);
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		other_stream->check_calls(0, 1);
	}
}

namespace {

// Loads blocks for as long as it exists. Each load adds the next one before it ends, so one is always waiting. They are
// not blocks of the tested terrain, but use the same tasks and wait in the same queue.
class EndlessLoads {
public:
	EndlessLoads() {
		_stream_dependency = make_shared_instance<StreamingDependency>();
		_stream_dependency->stream = Ref<VoxelStream>(memnew(LoadingStream(*this)));
		_voxel_data = make_shared_instance<VoxelData>();
		add_load();
	}

	~EndlessLoads() {
		_stopped = true;
		_held = false;
		wait_until_true(_ended);
	}

	// Returns once a load runs that won't end before `release` is called. The next load is added after that.
	void hold() {
		_held = true;
		wait_until_true(_is_holding);
	}

	void release() {
		_held = false;
	}

	// Waits until the runner sorted its tasks at least once, and many blocks loaded after that. Only processes the
	// engine, so terrains don't add tasks meanwhile.
	void wait_for_more() {
		wait_until_increased(_sort_count, 2);
		wait_until_increased(_count, 100);
	}

private:
	class LoadTask : public LoadBlockDataTask {
	public:
		LoadTask(EndlessLoads &loads, const PriorityDependency &priority_dependency) :
				LoadBlockDataTask(
						VolumeID(),
						Vector3i(),
						0,
						1 << constants::DEFAULT_BLOCK_SIZE_PO2,
						false,
						loads._stream_dependency,
						priority_dependency,
						false,
						false,
						loads._voxel_data,
						TaskCancellationToken()
				),
				_loads(loads) {}

		// The runner only asks when it sorts
		TaskPriority get_priority() override {
			++_loads._sort_count;
			return LoadBlockDataTask::get_priority();
		}

	private:
		EndlessLoads &_loads;
	};

	class LoadingStream : public VoxelStream {
	public:
		LoadingStream(EndlessLoads &loads) : _loads(loads) {}

		void load_voxel_block(VoxelQueryData &q) override {
			_loads.on_load();
			q.result = RESULT_BLOCK_FOUND;
		}

	private:
		EndlessLoads &_loads;
	};

	void on_load() {
		++_count;
		while (_held) {
			_is_holding = true;
			Thread::sleep_usec(100);
		}
		_is_holding = false;
		if (_stopped) {
			_ended = true;
		} else {
			add_load();
		}
	}

	void add_load() {
		PriorityDependency priority_dependency;
		priority_dependency.shared = VoxelEngine::get_singleton().get_shared_viewers_data_from_default_world();
		priority_dependency.drop_distance_squared = std::numeric_limits<float>::max();
		VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(LoadTask(*this, priority_dependency)));
	}

	static void wait_until_true(const std::atomic_bool &value) {
		for (unsigned int i = 0; i < 10'000 && !value; ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(value);
	}

	static void wait_until_increased(const std::atomic_uint32_t &value, const unsigned int amount) {
		const unsigned int begin = value;
		for (unsigned int i = 0; i < 10'000 && value - begin < amount; ++i) {
			VoxelEngine::get_singleton().process();
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(value - begin >= amount);
	}

	std::shared_ptr<StreamingDependency> _stream_dependency;
	std::shared_ptr<VoxelData> _voxel_data;
	std::atomic_uint32_t _count = { 0 };
	std::atomic_uint32_t _sort_count = { 0 };
	std::atomic_bool _held = { false };
	std::atomic_bool _is_holding = { false };
	std::atomic_bool _stopped = { false };
	std::atomic_bool _ended = { false };
};

} // namespace

// Loads have a higher priority than saves, and one is always waiting. The saves that a tracker waits for run anyway.
void test_voxel_terrain_save_while_loading_goes_on() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	enum Variant { BLOCKS_ARE_LOADED, SAVES_ARE_WAITING, NOTHING_TO_SAVE, VARIANT_COUNT };

	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		for (int variant = 0; variant < VARIANT_COUNT; ++variant) {
			Ref<RecordingStream> stream;
			stream.instantiate();
			SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
			tester.wait_for_io();
			int expected_saves = 0;
			if (variant != NOTHING_TO_SAVE) {
				tester.edit(0, SaveTester::BLOCK_COUNT, 1);
				expected_saves = SaveTester::BLOCK_COUNT + tester.get_additional_save_count();
			}
			stream->clear_calls();

			// Loads run in one thread only. When there are more, some saves can get in between: threads that look for a
			// task skip the waiting load while another one runs, and can find a save just when that ends.
			EndlessLoads loads;
			loads.hold();
			if (variant == SAVES_ARE_WAITING) {
				tester.unload_blocks();
				tester.block_other_threads();
				// The runner sorts these saves behind the loads. No tracker waits for them, so they stay there.
				loads.release();
				loads.wait_for_more();
				loads.hold();
				stream->check_calls(0, 0);
				tester.release_threads();
			}
			// The next load is added after the saves and the flush, so it is in front of them
			Ref<VoxelSaveCompletionTracker> tracker = tester.save(expected_saves);
			tester.block_other_threads();
			loads.release();

			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());
			stream->check_calls(expected_saves, 1);
			if (variant != NOTHING_TO_SAVE) {
				check_saved_blocks(**stream, 0, SaveTester::BLOCK_COUNT, 1);
			}
			// Loading goes on
			loads.wait_for_more();
			tester.release_threads();
		}
	}
}

// The order of tasks is different when a tracker waits for some of them. That must not bring back an older version.
void test_voxel_terrain_reload_while_urgent_save_waits() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		Ref<RecordingStream> stream;
		stream.instantiate();
		SaveTester tester(*tree, stream, SaveTester::TerrainType(type));
		tester.wait_for_io();

		EndlessLoads loads;
		loads.hold();
		// Two versions of each block wait, and loading them again gives the last one
		for (int first_value = 10; first_value <= 20; first_value += 10) {
			tester.edit(0, SaveTester::BLOCK_COUNT, first_value);
			tester.unload_blocks();
			tester.load_blocks();
			tester.check_loaded_blocks(first_value);
		}
		tester.unload_blocks();

		// Now the saves are urgent
		const int saves_per_version = SaveTester::BLOCK_COUNT + tester.get_additional_save_count();
		Ref<VoxelSaveCompletionTracker> tracker = tester.save(2 * saves_per_version);
		tester.load_blocks();
		tester.check_loaded_blocks(20);
		// This version is not part of the group
		tester.edit(0, SaveTester::BLOCK_COUNT, 30);
		tester.unload_blocks();
		tester.load_blocks();
		tester.check_loaded_blocks(30);
		tester.unload_blocks();

		loads.release();
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		tester.load_blocks();
		tester.check_loaded_blocks(30);

		tracker = tester.get_terrain().call("save_modified_blocks");
		tester.wait_for_tracker(**tracker);
		check_saved_blocks(**stream, 0, SaveTester::BLOCK_COUNT, 30);
		tester.unload_blocks();
		tester.load_blocks();
		tester.check_loaded_blocks(30);
	}
}

// Only what a tracker waits for is urgent
void test_save_task_priority() {
	std::shared_ptr<StreamingDependency> dependency = make_shared_instance<StreamingDependency>();
	dependency->stream = Ref<VoxelStream>(memnew(VoxelStreamMemory));

	struct L {
		static UniquePtr<SaveBlockDataTask> create(
				std::shared_ptr<StreamingDependency> dependency,
				const bool is_generator_output
		) {
			return make_unique_instance<SaveBlockDataTask>(
					VolumeID(), Vector3i(), 0, create_block(1), dependency, nullptr, false, is_generator_output
			);
		}

		static bool is_urgent(IThreadedTask &task) {
			return task.get_priority().band3 >= TaskPriority::BAND3_URGENT_MIN;
		}
	};

	UniquePtr<SaveBlockDataTask> save_1 = L::create(dependency, false);
	UniquePtr<SaveBlockDataTask> save_2 = L::create(dependency, false);
	UniquePtr<SaveBlockDataTask> generator_output = L::create(dependency, true);
	const TaskPriority normal_priority = save_1->get_priority();
	ZN_TEST_ASSERT(!L::is_urgent(*save_1));
	ZN_TEST_ASSERT(!L::is_urgent(*save_2));
	ZN_TEST_ASSERT(!L::is_urgent(*generator_output));

	std::shared_ptr<AsyncDependencyTracker> tracker = make_shared_instance<AsyncDependencyTracker>();
	ZN_TEST_ASSERT(dependency->save_tracker->add_group(tracker));
	UniquePtr<SaveBlockDataTask> later_save = L::create(dependency, false);
	ZN_TEST_ASSERT(L::is_urgent(*save_1));
	ZN_TEST_ASSERT(L::is_urgent(*save_2));
	ZN_TEST_ASSERT(!L::is_urgent(*generator_output));
	ZN_TEST_ASSERT(later_save->get_priority() == normal_priority);

	// Another terrain
	std::shared_ptr<StreamingDependency> other_dependency = make_shared_instance<StreamingDependency>();
	other_dependency->stream = dependency->stream;
	UniquePtr<SaveBlockDataTask> other_save = L::create(other_dependency, false);
	ZN_TEST_ASSERT(!L::is_urgent(*other_save));

	FlushStreamTask flush(dependency, tracker);
	ZN_TEST_ASSERT(L::is_urgent(flush));

#ifdef VOXEL_ENABLE_INSTANCER
	// Runs before other loads, but not before urgent saves
	LoadInstanceChunkTask load_instances(
			make_shared_instance<InstancerTaskOutputQueue>(),
			dependency->stream,
			Ref<VoxelGenerator>(),
			nullptr,
			Ref<VoxelInstanceLibrary>(),
			Array(),
			0,
			0,
			Vector3i(),
			0,
			16,
			16,
			UP_MODE_POSITIVE_Y,
			0,
			StdVector<uint16_t>()
	);
	ZN_TEST_ASSERT(!L::is_urgent(load_instances));
	ZN_TEST_ASSERT(
			load_instances.get_priority() >
			TaskPriority(255, 255, constants::TASK_PRIORITY_LOAD_BAND2, constants::TASK_PRIORITY_BAND3_DEFAULT)
	);
#endif
}

#ifdef VOXEL_ENABLE_INSTANCER

void test_older_instances_save_does_not_overwrite_newer() {
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	std::shared_ptr<StreamingDependency> streaming_dependency;
	StreamingDependency::reset(streaming_dependency, stream, Ref<VoxelGenerator>());
	IOTester tester;

	tester.block_io();
	const unsigned int last_version = 5;
	for (unsigned int version = 1; version <= last_version; ++version) {
		UniquePtr<InstanceBlockData> instances = make_unique_instance<InstanceBlockData>();
		instances->position_range = 16;
		// The number of layers tells which version it is
		instances->layers.resize(version);
		VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(
				SaveBlockDataTask(VolumeID(), Vector3i(), 0, std::move(instances), streaming_dependency, nullptr, false)
		));
	}
	tester.release_io();
	tester.wait_for_io();

	VoxelStream::InstancesQueryData q{ nullptr, Vector3i(), 0, VoxelStream::RESULT_ERROR };
	stream->load_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
	ZN_TEST_ASSERT(q.data != nullptr);
	ZN_TEST_ASSERT(q.data->layers.size() == last_version);
	ZN_TEST_ASSERT(!streaming_dependency->save_tracker->has_failures());
}

#endif // VOXEL_ENABLE_INSTANCER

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

namespace {

// A stream for the terrain, and another connection that reads what is really in the file. Always read it while the
// first stream still exists, because its destructor also flushes.
struct Database {
	Ref<VoxelStreamSQLite> stream;
	Ref<VoxelStreamSQLite> reader;
	String path;

	explicit Database(const zylann::testing::TestDirectory &test_dir) {
		ZN_TEST_ASSERT(test_dir.is_valid());
		path = test_dir.get_path().path_join("database.sqlite");
		stream.instantiate();
		stream->set_database_path(path);
		reader.instantiate();
		reader->set_database_path(path);
	}
};

// Other connections can't write the database while this exists
class DatabaseLock {
public:
	explicit DatabaseLock(const String &path) {
		const StdString std_path = zylann::godot::to_std_string(path);
		ZN_TEST_ASSERT(_connection.open(std_path.c_str(), sqlite::BlockLocation::FORMAT_STRING_CSD));
		ZN_TEST_ASSERT(_connection.begin_transaction());
		const uint8_t data[1] = { 42 };
		ZN_TEST_ASSERT(_connection.save_block(
				sqlite::BlockLocation{ Vector3i(1000, 0, 0), 0 },
				Span<const uint8_t>(data, 1),
				sqlite::Connection::VOXELS
		));
	}

	~DatabaseLock() {
		ZN_TEST_ASSERT(_connection.rollback_transaction());
	}

private:
	sqlite::Connection _connection;
};

} // namespace

// Blocks that unloaded before the call are only known by their pending saves
void test_voxel_terrain_save_includes_unloaded_blocks() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		zylann::testing::TestDirectory test_dir;
		Database database(test_dir);
		SaveTester tester(*tree, database.stream, SaveTester::TerrainType(type));

		tester.block_io();
		tester.edit(0, SaveTester::BLOCK_COUNT, 1);
		tester.unload_blocks();
		Ref<VoxelSaveCompletionTracker> tracker =
				tester.save(SaveTester::BLOCK_COUNT + tester.get_additional_save_count());
		tester.process();
		ZN_TEST_ASSERT(!tracker->is_complete());
		tester.release_io();
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 1);
	}
}

// Nothing is modified, but the stream didn't write everything yet
void test_voxel_terrain_save_writes_cached_blocks() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		zylann::testing::TestDirectory test_dir;
		Database database(test_dir);
		SaveTester tester(*tree, database.stream, SaveTester::TerrainType(type));

		// Nothing to write at all
		ZN_TEST_ASSERT(!tester.save(0)->has_failed());

		tester.edit(0, SaveTester::BLOCK_COUNT, 1);
		tester.wait_for_tracker(**tester.save(SaveTester::BLOCK_COUNT + tester.get_additional_save_count()));
		tester.wait_for_io();
		// Like the save of a block that unloaded
		for (int i = 0; i < SaveTester::BLOCK_COUNT; ++i) {
			std::shared_ptr<VoxelBuffer> voxels = create_block(10 + i);
			VoxelStream::VoxelQueryData q{ *voxels, SaveTester::get_block_position(i), 0, VoxelStream::RESULT_ERROR };
			database.stream->save_voxel_block(q);
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
		}
		check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 1);

		Ref<VoxelSaveCompletionTracker> tracker = tester.save(0);
		tester.wait_for_tracker(**tracker);
		ZN_TEST_ASSERT(!tracker->has_failed());
		check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 10);
	}
}

namespace {

struct OtherTerrain {
	VoxelTerrain *terrain = memnew(VoxelTerrain);

	~OtherTerrain() {
		memdelete(terrain);
	}
};

} // namespace

void test_voxel_terrain_changes_while_saving() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	enum Change { CHANGE_STREAM, NO_STREAM, RESTART, REMOVE, CHANGE_COUNT };

	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		for (int change = 0; change < CHANGE_COUNT; ++change) {
			for (int modified = 0; modified < 2; ++modified) {
				zylann::testing::TestDirectory test_dir;
				Database database(test_dir);
				// As long as there is another terrain, removing one doesn't wait for tasks
				OtherTerrain other_terrain;
				SaveTester tester(*tree, database.stream, SaveTester::TerrainType(type));

				tester.wait_for_io();
				tester.block_io();
				int save_count = 0;
				if (modified == 1) {
					tester.edit(1, SaveTester::BLOCK_COUNT, 1);
					tester.unload_blocks();
					save_count = SaveTester::BLOCK_COUNT - 1 + tester.get_additional_save_count();
				} else {
					std::shared_ptr<VoxelBuffer> voxels = create_block(2);
					VoxelStream::VoxelQueryData q{
						*voxels, SaveTester::get_block_position(1), 0, VoxelStream::RESULT_ERROR
					};
					database.stream->save_voxel_block(q);
				}
				Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count);

				switch (change) {
					case CHANGE_STREAM: {
						Ref<VoxelStreamMemory> new_stream;
						new_stream.instantiate();
						tester.get_terrain().set_stream(new_stream);
					} break;
					case NO_STREAM:
						tester.get_terrain().set_stream(Ref<VoxelStream>());
						break;
					case RESTART:
						tester.get_terrain().restart_stream();
						break;
					case REMOVE:
						tester.remove_terrain();
						break;
					default:
						ZN_TEST_ASSERT(false);
						break;
				}
				tester.process();
				ZN_TEST_ASSERT(!tracker->is_complete());

				tester.release_io();
				tester.wait_for_tracker(**tracker);
				ZN_TEST_ASSERT(!tracker->has_failed());
				check_saved_blocks(**database.reader, 1, modified == 1 ? SaveTester::BLOCK_COUNT : 2, 1);
			}
		}
	}
}

void test_voxel_terrains_save_to_the_same_stream() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		zylann::testing::TestDirectory test_dir;
		Database database(test_dir);
		SaveTester tester1(*tree, database.stream, SaveTester::TerrainType(type));
		SaveTester tester2(*tree, database.stream, SaveTester::TerrainType(type));
		const int half_count = SaveTester::BLOCK_COUNT / 2;

		tester1.block_io();
		tester1.edit(0, half_count, 1);
		tester2.edit(half_count, SaveTester::BLOCK_COUNT, 1);
		// Each tracks its own saves
		Ref<VoxelSaveCompletionTracker> tracker1 = tester1.save(half_count + tester1.get_additional_save_count());
		Ref<VoxelSaveCompletionTracker> tracker2 = tester2.save(half_count + tester2.get_additional_save_count());
		tester1.release_io();
		tester1.wait_for_tracker(**tracker1);
		tester2.wait_for_tracker(**tracker2);
		ZN_TEST_ASSERT(!tracker1->has_failed());
		ZN_TEST_ASSERT(!tracker2->has_failed());
		check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 1);
	}
}

// Terrains flush at each save, also if nothing was modified, so this must not fail or create files
void test_voxel_stream_sqlite_flush_without_cached_blocks() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();
	// No path
	ZN_TEST_ASSERT(stream->flush());

	const String path = test_dir.get_path().path_join("database.sqlite");
	stream->set_database_path(path);
	ZN_TEST_ASSERT(stream->flush());
	ZN_TEST_ASSERT(!zylann::godot::file_exists(path));
}

// The next call writes what the failed one could not write, even if nothing was modified meanwhile
void test_voxel_terrain_save_again_after_failed_flush() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		for (int full_disk = 0; full_disk < 2; ++full_disk) {
			zylann::testing::TestDirectory test_dir;
			// First, so connections are closed before it is destroyed
			SQLiteFileSimulator disk;
			Database database(test_dir);
			SaveTester tester(*tree, database.stream, SaveTester::TerrainType(type));
			const int save_count = SaveTester::BLOCK_COUNT + tester.get_additional_save_count();

			tester.edit(0, SaveTester::BLOCK_COUNT, 1);
			tester.wait_for_tracker(**tester.save(save_count));
			check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 1);

			tester.edit(0, SaveTester::BLOCK_COUNT, 10);
			{
				UniquePtr<DatabaseLock> lock;
				if (full_disk == 1) {
					disk.set_full(true);
				} else {
					lock = make_unique_instance<DatabaseLock>(database.path);
				}
				Ref<VoxelSaveCompletionTracker> tracker = tester.save(save_count);
				tester.wait_for_tracker(**tracker);
				ZN_TEST_ASSERT(tracker->has_failed());

				// Still not written
				tracker = tester.save(0);
				tester.wait_for_tracker(**tracker);
				ZN_TEST_ASSERT(tracker->has_failed());
				ZN_TEST_ASSERT((disk.get_refused_write_count() > 0) == (full_disk == 1));
				disk.set_full(false);
			}
			check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 1);

			Ref<VoxelSaveCompletionTracker> tracker = tester.save(0);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());
			check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 10);
		}
	}
}

namespace {

// Terrain with a single LOD that loads all blocks at once. Does not wait for them.
class FullLoadTester : public IOTester {
public:
	FullLoadTester(SceneTree &tree, Ref<VoxelStream> stream) {
		_terrain = memnew(VoxelLodTerrain);
		_terrain->set_lod_count(1);
		_terrain->set_voxel_bounds(Box3i(Vector3i(), Vector3iUtil::create(4 << constants::DEFAULT_BLOCK_SIZE_PO2)));
		_terrain->set_generator(Ref<VoxelGenerator>(memnew(AirGenerator)));
		_terrain->set_full_load_mode_enabled(true);
		_terrain->set_stream(stream);
		tree.get_root()->add_child(_terrain);
	}

	~FullLoadTester() override {
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	void process() override {
		_terrain->notification(Node::NOTIFICATION_PROCESS);
		VoxelEngine::get_singleton().process();
	}

	VoxelLodTerrain &get_terrain() {
		return *_terrain;
	}

	// Full loads are not counted by `wait_for_io`
	void wait_for_all_tasks() {
		wait_until([]() { return VoxelEngine::get_singleton().get_stats().general.tasks == 0; });
		// Tasks are done, but maybe their results were not applied yet
		VoxelEngine::get_singleton().process();
	}

	void wait_for_full_load() {
		wait_until([this]() { return _terrain->get_storage().is_full_load_completed(); });
	}

	static Vector3i get_voxel_position(const Vector3i bpos) {
		return bpos * (1 << constants::DEFAULT_BLOCK_SIZE_PO2) + EDIT_POSITION;
	}

	void edit(const Vector3i bpos, const int value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(get_voxel_position(bpos), value);
	}

	int get_voxel(const Vector3i bpos) const {
		return _terrain->get_storage().get_voxel(get_voxel_position(bpos), CHANNEL, VoxelSingleValue{ 0 }).i;
	}

	Ref<VoxelSaveCompletionTracker> save() {
		Ref<VoxelSaveCompletionTracker> tracker = _terrain->call("save_modified_blocks");
		ZN_TEST_ASSERT(tracker.is_valid());
		wait_until([&tracker]() { return tracker->is_complete(); });
		return tracker;
	}

private:
	VoxelLodTerrain *_terrain = nullptr;
};

void save_block(VoxelStream &stream, const Vector3i bpos, const int value) {
	std::shared_ptr<VoxelBuffer> voxels = create_block(value);
	VoxelStream::VoxelQueryData q{ *voxels, bpos, 0, VoxelStream::RESULT_ERROR };
	stream.save_voxel_block(q);
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
}

} // namespace

// If the database can't be read, a terrain in full load mode must not show generated blocks that can be edited,
// because they would be saved over the ones that were not loaded.
namespace {
void test_voxel_lod_terrain_full_load_of_locked_database(SceneTree &tree, const bool from_script) {
	const Vector3i saved_position(0, 0, 0);
	const Vector3i cached_position(1, 0, 0);
	const Vector3i empty_position(2, 0, 0);

	zylann::testing::TestDirectory test_dir;
	Database database(test_dir);
	save_block(**database.stream, saved_position, 1);
	save_block(**database.stream, cached_position, 2);
	ZN_TEST_ASSERT(database.stream->flush());
	save_block(**database.stream, cached_position, 3);

	UniquePtr<SQLiteExclusiveLock> lock = make_unique_instance<SQLiteExclusiveLock>(database.path);
	FullLoadTester tester(tree, database.stream);
	tester.wait_for_all_tasks();

	VoxelData &data = tester.get_terrain().get_storage();
	ZN_TEST_ASSERT(!data.is_full_load_completed());
	for (const Vector3i bpos : { saved_position, cached_position, empty_position }) {
		ZN_TEST_ASSERT(!data.is_area_loaded(Box3i(FullLoadTester::get_voxel_position(bpos), Vector3i(1, 1, 1))));
		tester.edit(bpos, 50);
		ZN_TEST_ASSERT(!data.has_block(bpos, 0));
	}
	// Nothing to write except what was in the cache already
	ZN_TEST_ASSERT(tester.save()->get_total_tasks() == 1);

	lock.reset();
	if (from_script) {
		// `restart_stream` is not available there
		tester.get_terrain().set("stream", Variant());
		tester.get_terrain().set("stream", database.stream);
	} else {
		tester.get_terrain().restart_stream();
	}
	tester.wait_for_full_load();
	ZN_TEST_ASSERT(tester.get_voxel(saved_position) == 1);
	ZN_TEST_ASSERT(tester.get_voxel(cached_position) == 3);
	ZN_TEST_ASSERT(tester.get_voxel(empty_position) == 0);

	tester.edit(empty_position, 4);
	ZN_TEST_ASSERT(!tester.save()->has_failed());
	ZN_TEST_ASSERT(get_saved_voxel(**database.reader, saved_position) == 1);
	ZN_TEST_ASSERT(get_saved_voxel(**database.reader, cached_position) == 3);
	ZN_TEST_ASSERT(get_saved_voxel(**database.reader, empty_position) == 4);
}
} // namespace

void test_voxel_lod_terrain_full_load_of_locked_database() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	test_voxel_lod_terrain_full_load_of_locked_database(*tree, false);
	test_voxel_lod_terrain_full_load_of_locked_database(*tree, true);
}

// The stream also writes its cache when it gets full. If that fails, the save that filled it still succeeds, because
// the block stays in the cache. Trackers must tell that it is not in the file.
void test_voxel_terrain_save_after_failed_automatic_flush() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i first_cached_position(100, 0, 0);
	const int cached_count = VoxelStreamSQLite::CACHE_SIZE - 1;

	for (int type = 0; type < SaveTester::TERRAIN_TYPE_COUNT; ++type) {
		for (int unloaded = 0; unloaded < 2; ++unloaded) {
			zylann::testing::TestDirectory test_dir;
			// First, so connections are closed before it is destroyed
			SQLiteFileSimulator disk;
			Database database(test_dir);
			SaveTester tester(*tree, database.stream, SaveTester::TerrainType(type));
			const int save_count = SaveTester::BLOCK_COUNT + tester.get_additional_save_count();
			tester.wait_for_io();

			// The next block fills the cache
			for (int i = 0; i < cached_count; ++i) {
				std::shared_ptr<VoxelBuffer> voxels = create_block(1 + i);
				VoxelStream::VoxelQueryData q{
					*voxels, first_cached_position + Vector3i(i, 0, 0), 0, VoxelStream::RESULT_ERROR
				};
				database.stream->save_voxel_block(q);
				ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			}
			disk.set_full(true);
			ZN_TEST_ASSERT(disk.get_refused_write_count() == 0);

			tester.edit(0, SaveTester::BLOCK_COUNT, 1);
			Ref<VoxelSaveCompletionTracker> tracker;
			if (unloaded == 1) {
				// No tracker waits for these saves
				tester.unload_blocks();
				tester.wait_for_io();
				ZN_TEST_ASSERT(disk.get_refused_write_count() > 0);
				tracker = tester.save(0);
			} else {
				tracker = tester.save(save_count);
			}
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(tracker->has_failed());
			ZN_TEST_ASSERT(disk.get_refused_write_count() > 0);
			ZN_TEST_ASSERT(get_saved_voxel(**database.reader, SaveTester::get_block_position(0)) == -1);

			disk.set_full(false);
			tracker = tester.save(0);
			tester.wait_for_tracker(**tracker);
			ZN_TEST_ASSERT(!tracker->has_failed());
			check_saved_blocks(**database.reader, 0, SaveTester::BLOCK_COUNT, 1);
			for (int i = 0; i < cached_count; ++i) {
				ZN_TEST_ASSERT(get_saved_voxel(**database.reader, first_cached_position + Vector3i(i, 0, 0)) == 1 + i);
			}
		}
	}
}

#endif // VOXEL_ENABLE_SQLITE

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
