#include "test_unreadable_blocks.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../streams/load_block_data_task.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../terrain/unreadable_blocks.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#include "../../terrain/voxel_save_completion_tracker.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/time.h"
#include "../../util/godot/classes/window.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/mutex.h"
#include "../../util/thread/semaphore.h"
#include "../../util/thread/thread.h"
#include "sqlite_file_simulator.h"

#ifdef VOXEL_ENABLE_INSTANCER
#include "../../streams/instance_data.h"
#endif

#ifdef VOXEL_ENABLE_SQLITE
#include "../../streams/sqlite/voxel_stream_sqlite.h"
#include "../../util/godot/classes/file_access.h"
#endif

// Fork patch: blocks that the stream fails to read must never appear as empty blocks that can be edited and saved

namespace zylann::voxel::tests {

void test_unreadable_blocks_schedule() {
	const Vector3i pos1(1, 2, 3);
	const Vector3i pos2(-4, 5, 6);

	UnreadableBlocks blocks;
	StdVector<Vector3i> due;
	const auto get_due = [&blocks, &due](const uint64_t now) -> const StdVector<Vector3i> & {
		due.clear();
		blocks.process_due_blocks(now, [&due](const Vector3i pos) { due.push_back(pos); });
		return due;
	};

	ZN_TEST_ASSERT(blocks.size() == 0);
	ZN_TEST_ASSERT(get_due(100000).size() == 0);

	// The time before each attempt gets longer, up to a limit
	uint64_t now = 1000;
	bool first = true;
	for (const unsigned int delay : { 500, 1000, 2000, 4000, 5000, 5000, 5000 }) {
		ZN_TEST_ASSERT(blocks.add_failure(pos1, now) == first);
		first = false;
		ZN_TEST_ASSERT(blocks.has(pos1));
		ZN_TEST_ASSERT(get_due(now).size() == 0);
		// Failures of older requests don't change anything
		ZN_TEST_ASSERT(!blocks.add_failure(pos1, now + delay - 1));
		ZN_TEST_ASSERT(get_due(now + delay - 1).size() == 0);
		now += delay;
		ZN_TEST_ASSERT(get_due(now).size() == 1);
		ZN_TEST_ASSERT(due[0] == pos1);
		// Only once per failure
		ZN_TEST_ASSERT(get_due(now + 1000000).size() == 0);
		// Still unreadable while it is read again
		ZN_TEST_ASSERT(blocks.has(pos1));
		// Reading takes some time too
		now += 123;
	}

	// Each block has its own times
	ZN_TEST_ASSERT(blocks.add_failure(pos2, now));
	ZN_TEST_ASSERT(!blocks.add_failure(pos1, now));
	ZN_TEST_ASSERT(blocks.size() == 2);
	ZN_TEST_ASSERT(get_due(now + 500).size() == 1);
	ZN_TEST_ASSERT(due[0] == pos2);
	ZN_TEST_ASSERT(get_due(now + 5000).size() == 1);
	ZN_TEST_ASSERT(due[0] == pos1);

	// Blocks start over once they were loaded or not needed
	blocks.remove(pos1);
	ZN_TEST_ASSERT(!blocks.has(pos1));
	ZN_TEST_ASSERT(blocks.add_failure(pos1, now));
	ZN_TEST_ASSERT(get_due(now + 500).size() == 1);
	blocks.remove_unneeded([pos2](const Vector3i pos) { return pos == pos2; });
	ZN_TEST_ASSERT(!blocks.has(pos1));
	ZN_TEST_ASSERT(blocks.has(pos2));
	ZN_TEST_ASSERT(blocks.size() == 1);
	blocks.clear();
	ZN_TEST_ASSERT(blocks.size() == 0);
	ZN_TEST_ASSERT(blocks.add_failure(pos2, now));
}

void test_unreadable_blocks_report() {
	UnreadableBlocksReport report;
	ZN_TEST_ASSERT(!report.process(0));
	report.add(Vector3i(1, 2, 3), 1);
	report.add(Vector3i(4, 5, 6), 0);
	ZN_TEST_ASSERT(report.process(1000));
	ZN_TEST_ASSERT(!report.process(1001));
	// The next ones are told together
	report.add(Vector3i(7, 8, 9), 0);
	ZN_TEST_ASSERT(!report.process(2000));
	report.add(Vector3i(7, 8, 10), 0);
	ZN_TEST_ASSERT(!report.process(5999));
	ZN_TEST_ASSERT(report.process(6000));
	// Nothing new
	ZN_TEST_ASSERT(!report.process(100000));
	report.add(Vector3i(7, 8, 9), 0);
	ZN_TEST_ASSERT(report.process(100001));
}

namespace {

const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_TYPE;
constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
// Voxels in each saved block. Edits only change the first.
const Vector3i EDIT_POSITION(1, 2, 3);
const Vector3i OTHER_POSITION(9, 8, 7);
constexpr int OTHER_VALUE = 7;
constexpr int LOD1_VALUE = 50;
// Far enough to unload everything
const Vector3 AWAY(10000, 0, 0);

uint64_t get_time_msec() {
	return Time::get_singleton()->get_ticks_msec();
}

std::shared_ptr<VoxelBuffer> create_block(const int value) {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(BLOCK_SIZE));
	voxels->set_voxel(value, EDIT_POSITION, CHANNEL);
	voxels->set_voxel(OTHER_VALUE, OTHER_POSITION, CHANNEL);
	return voxels;
}

int get_saved_voxel(VoxelStream &stream, const Vector3i bpos, const unsigned int lod_index, const Vector3i rpos) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(BLOCK_SIZE));
	VoxelStream::VoxelQueryData q{ voxels, bpos, static_cast<uint8_t>(lod_index), VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
	return voxels.get_voxel(rpos, CHANNEL);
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

// Fails to read or save the chosen blocks, and remembers when blocks were read
class UnreliableStream : public VoxelStreamMemory {
public:
	// The functions for single blocks call these
	void load_voxel_blocks(Span<VoxelQueryData> p_blocks) override {
		for (VoxelQueryData &q : p_blocks) {
			if (begin_read(q)) {
				VoxelStreamMemory::load_voxel_blocks(Span<VoxelQueryData>(&q, 1));
			}
		}
	}

	void save_voxel_blocks(Span<VoxelQueryData> p_blocks) override {
		for (VoxelQueryData &q : p_blocks) {
			if (are_saves_failing()) {
				q.result = RESULT_ERROR;
			} else {
				VoxelStreamMemory::save_voxel_blocks(Span<VoxelQueryData>(&q, 1));
			}
		}
	}

	void set_block_failing(const Vector3i bpos, const unsigned int lod_index) {
		MutexLock mlock(_mutex);
		_failing_blocks.push_back(Block{ bpos, lod_index });
	}

	void set_all_failing() {
		MutexLock mlock(_mutex);
		_all_failing = true;
	}

	void set_saves_failing(const bool failing) {
		MutexLock mlock(_mutex);
		_saves_failing = failing;
	}

	// From now on, attempts to read a failing block start, but only end once `allow_failure` was called for them. The
	// stream can't read other blocks meanwhile.
	void hold_failures() {
		MutexLock mlock(_mutex);
		_failures_held = true;
	}

	void allow_failure() {
		_allowed_failures.post();
	}

	bool is_holding_failure() const {
		MutexLock mlock(_mutex);
		return _is_holding_failure;
	}

	void repair() {
		MutexLock mlock(_mutex);
		_failing_blocks.clear();
		_all_failing = false;
	}

	StdVector<uint64_t> get_read_times(const Vector3i bpos, const unsigned int lod_index) const {
		MutexLock mlock(_mutex);
		StdVector<uint64_t> times;
		for (const Read &read : _reads) {
			if (read.block == Block{ bpos, lod_index }) {
				times.push_back(read.time);
			}
		}
		return times;
	}

	unsigned int get_read_count() const {
		MutexLock mlock(_mutex);
		return _reads.size();
	}

private:
	struct Block {
		Vector3i position;
		unsigned int lod_index;

		bool operator==(const Block &other) const {
			return position == other.position && lod_index == other.lod_index;
		}
	};

	struct Read {
		Block block;
		uint64_t time;
	};

	bool are_saves_failing() const {
		MutexLock mlock(_mutex);
		return _saves_failing;
	}

	// Returns false if the block can't be read
	bool begin_read(VoxelQueryData &q) {
		const Block block{ q.position_in_blocks, q.lod_index };
		bool held;
		{
			MutexLock mlock(_mutex);
			_reads.push_back(Read{ block, get_time_msec() });
			if (!_all_failing &&
				std::find(_failing_blocks.begin(), _failing_blocks.end(), block) == _failing_blocks.end()) {
				return true;
			}
			held = _failures_held;
			_is_holding_failure = held;
		}
		if (held) {
			_allowed_failures.wait();
			MutexLock mlock(_mutex);
			_is_holding_failure = false;
		}
		// What is in the buffer must not matter
		q.voxel_buffer.set_voxel(1, EDIT_POSITION, CHANNEL);
		q.result = RESULT_ERROR;
		return false;
	}

	StdVector<Block> _failing_blocks;
	StdVector<Read> _reads;
	bool _all_failing = false;
	bool _saves_failing = false;
	bool _failures_held = false;
	bool _is_holding_failure = false;
	Semaphore _allowed_failures;
	mutable Mutex _mutex;
};

class AirGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelGenerator::VoxelQueryData input) override {
		return Result();
	}

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}
};

enum TerrainType { FIXED_LOD, LOD_OCTREE, LOD_CLIPBOX, TERRAIN_TYPE_COUNT };

// Terrain of 2x2x2 blocks (or more along X), and those of a second LOD if it supports it
class Tester {
public:
	static constexpr int BLOCK_COUNT = 8;

	// Lighting is enabled if there is a mesher
	Tester(SceneTree &tree,
		   Ref<VoxelStream> stream,
		   const TerrainType type,
		   const int size_x_in_blocks = 2,
		   Ref<VoxelMesher> mesher = Ref<VoxelMesher>()) :
			_type(type) {
		const Box3i bounds = get_bounds(size_x_in_blocks);
		if (type == FIXED_LOD) {
			_fixed_terrain = memnew(VoxelTerrain);
			_fixed_terrain->set_bounds(bounds);
			_fixed_terrain->set_light_enabled(mesher.is_valid());
			_terrain = _fixed_terrain;
		} else {
			_lod_terrain = memnew(VoxelLodTerrain);
			_lod_terrain->set_streaming_system(
					type == LOD_OCTREE ? VoxelLodTerrain::STREAMING_SYSTEM_LEGACY_OCTREE
									   : VoxelLodTerrain::STREAMING_SYSTEM_CLIPBOX
			);
			_lod_terrain->set_lod_count(2);
			_lod_terrain->set_voxel_bounds(bounds);
			_terrain = _lod_terrain;
		}
		// With octrees, blocks of the first LOD only load once those of the second one have a mesh
		if (mesher.is_null()) {
			mesher = Ref<VoxelMesher>(memnew(VoxelMesherCubes));
		}
		_terrain->set_mesher(mesher);
		_terrain->set_generator(Ref<VoxelGenerator>(memnew(AirGenerator)));
		_terrain->set_stream(stream);
		tree.get_root()->add_child(_terrain);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ 64, 64 });
		come_back();
	}

	~Tester() {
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

	void process() {
		if (_terrain != nullptr) {
			_terrain->notification(Node::NOTIFICATION_PROCESS);
		}
		VoxelEngine::get_singleton().process();
	}

	// The limit only ends tests that failed already
	template <typename F>
	void wait_until(F condition) {
		const uint64_t end_time = get_time_msec() + 60'000;
		while (!condition() && get_time_msec() < end_time) {
			process();
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(condition());
	}

	// To check that something doesn't happen, there is nothing else to wait for than the time when it would
	void process_until_time(const uint64_t time) {
		wait_until([time]() { return get_time_msec() >= time; });
		wait_for_io();
	}

	// Time passes, but the terrain doesn't update
	void wait_without_updates(const uint64_t duration) {
		const uint64_t end_time = get_time_msec() + duration;
		while (get_time_msec() < end_time) {
			VoxelEngine::get_singleton().process();
			Thread::sleep_usec(1000);
		}
	}

	void wait_for_io() {
		wait_until([]() { return VoxelEngine::get_singleton().get_stats().streaming_tasks == 0; });
	}

	// Until the block was read this many times without success
	void wait_for_failed_reads(
			const UnreliableStream &stream,
			const Vector3i bpos,
			const unsigned int lod_index,
			const unsigned int count
	) {
		for (unsigned int i = 1; i <= count; ++i) {
			wait_until([&]() { return stream.get_read_times(bpos, lod_index).size() >= i; });
			wait_for_io();
			ZN_TEST_ASSERT(!has_block(bpos, lod_index));
		}
		ZN_TEST_ASSERT(stream.get_read_times(bpos, lod_index).size() == count);
	}

	void wait_for_block(const Vector3i bpos, const unsigned int lod_index) {
		wait_until([this, bpos, lod_index]() { return has_block(bpos, lod_index); });
	}

	void wait_for_blocks_except(const Vector3i missing_position) {
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			if (get_block_position(i) != missing_position) {
				wait_for_block(get_block_position(i), 0);
			}
		}
	}

	void wait_for_all_blocks() {
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			wait_for_block(get_block_position(i), 0);
		}
		if (_type != FIXED_LOD) {
			wait_for_block(Vector3i(), 1);
		}
	}

	void come_back() {
		move_viewer(Vector3(16, 16, 16));
	}

	void leave() {
		move_viewer(AWAY);
		wait_until([this]() { return !_terrain->get_storage().has_block(Vector3i(), 0); });
	}

	static Box3i get_bounds(const int size_x_in_blocks) {
		return Box3i(Vector3i(), Vector3i(size_x_in_blocks, 2, 2) * BLOCK_SIZE);
	}

	static Vector3i get_block_position(const int i) {
		return Vector3i(i & 1, (i >> 1) & 1, i >> 2);
	}

	bool has_block(const Vector3i bpos, const unsigned int lod_index) const {
		return _terrain->get_storage().has_block(bpos, lod_index);
	}

	int get_voxel(const Vector3i bpos, const unsigned int lod_index, const Vector3i rpos) const {
		int value = -1;
		_terrain->get_storage().for_each_block_at_lod_r(
				[bpos, rpos, &value](const Vector3i pos, const VoxelDataBlock &block) {
					if (pos == bpos && block.has_voxels()) {
						value = block.get_voxels_const().get_voxel(rpos, CHANNEL);
					}
				},
				lod_index
		);
		return value;
	}

	bool is_editable(const Vector3i bpos) const {
		return _terrain->get_voxel_tool()->is_area_editable(
				Box3i(bpos * BLOCK_SIZE + EDIT_POSITION, Vector3i(1, 1, 1))
		);
	}

	void edit(const Vector3i bpos, const int value) {
		Ref<VoxelTool> tool = _terrain->get_voxel_tool();
		tool->set_channel(CHANNEL);
		tool->set_voxel(bpos * BLOCK_SIZE + EDIT_POSITION, value);
	}

	void wait_for_light() {
		wait_until([this]() {
			const Dictionary stats = _terrain->call("get_statistics");
			return int(stats["light_queued_blocks"]) == 0 && int(stats["light_unlit_blocks"]) == 0 &&
					int(stats["light_tasks_running"]) == 0;
		});
	}

	// Light of all voxels of a block
	StdVector<uint8_t> get_light(const Vector3i bpos) const {
		StdVector<uint8_t> values;
		const Vector3i origin = bpos * BLOCK_SIZE;
		for (int z = 0; z < BLOCK_SIZE; ++z) {
			for (int x = 0; x < BLOCK_SIZE; ++x) {
				for (int y = 0; y < BLOCK_SIZE; ++y) {
					const light::Levels levels = light::get_levels(_terrain->get_storage(), origin + Vector3i(x, y, z));
					values.push_back(light::pack(levels.sky, levels.get_block()));
				}
			}
		}
		return values;
	}

	void save() {
		Ref<VoxelSaveCompletionTracker> tracker = _terrain->call("save_modified_blocks");
		ZN_TEST_ASSERT(tracker.is_valid());
		wait_until([&tracker]() { return tracker->is_complete(); });
		ZN_TEST_ASSERT(!tracker->is_aborted());
		ZN_TEST_ASSERT(!tracker->has_failed());
	}

	int get_unreadable_block_count() const {
		const Dictionary stats = _terrain->call("get_statistics");
		return stats.get("unreadable_blocks", 0);
	}

	// Answers to requests that the terrain ignored. The one with LODs only counts those of the last `process`.
	int get_dropped_load_count() const {
		const Dictionary stats = _terrain->call("get_statistics");
		return stats["dropped_block_loads"];
	}

	void check_saved_values(const int first_value) const {
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			ZN_TEST_ASSERT(get_voxel(get_block_position(i), 0, EDIT_POSITION) == first_value + i);
			ZN_TEST_ASSERT(get_voxel(get_block_position(i), 0, OTHER_POSITION) == OTHER_VALUE);
		}
		if (_type != FIXED_LOD) {
			ZN_TEST_ASSERT(get_voxel(Vector3i(), 1, EDIT_POSITION) == LOD1_VALUE);
		}
	}

	VoxelNode &get_terrain() {
		return *_terrain;
	}

	VoxelTerrain &get_fixed_terrain() {
		return *_fixed_terrain;
	}

	VoxelLodTerrain &get_lod_terrain() {
		return *_lod_terrain;
	}

	void set_bounds(const int size_x_in_blocks) {
		if (_type == FIXED_LOD) {
			_fixed_terrain->set_bounds(get_bounds(size_x_in_blocks));
		} else {
			_lod_terrain->set_voxel_bounds(get_bounds(size_x_in_blocks));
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

	TerrainType _type;
	VoxelNode *_terrain = nullptr;
	VoxelTerrain *_fixed_terrain = nullptr;
	VoxelLodTerrain *_lod_terrain = nullptr;
	ViewerID _viewer_id;
};

void save_block(VoxelStream &stream, const Vector3i bpos, const unsigned int lod_index, const int value) {
	std::shared_ptr<VoxelBuffer> voxels = create_block(value);
	VoxelStream::VoxelQueryData q{ *voxels, bpos, static_cast<uint8_t>(lod_index), VoxelStream::RESULT_ERROR };
	stream.save_voxel_block(q);
}

// Every block of the terrain has something to lose
void fill_stream(VoxelStream &stream, const int first_value) {
	for (int i = 0; i < Tester::BLOCK_COUNT; ++i) {
		save_block(stream, Tester::get_block_position(i), 0, first_value + i);
	}
	save_block(stream, Vector3i(), 1, LOD1_VALUE);
}

Ref<UnreliableStream> create_stream(const int first_value = 10) {
	Ref<UnreliableStream> stream(memnew(UnreliableStream));
	fill_stream(**stream, first_value);
	return stream;
}

// Attempts must be further apart after each failure
void check_read_times(const StdVector<uint64_t> &times) {
	uint64_t min_delay = UnreadableBlocks::FIRST_DELAY_MSEC;
	for (unsigned int i = 1; i < times.size(); ++i) {
		ZN_TEST_ASSERT(times[i] - times[i - 1] >= min_delay);
		min_delay = math::min<uint64_t>(min_delay * 2, UnreadableBlocks::MAX_DELAY_MSEC);
	}
}

template <typename F>
void for_each_terrain_type(F f) {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	for (int type = 0; type < TERRAIN_TYPE_COUNT; ++type) {
		f(*tree, static_cast<TerrainType>(type));
	}
}

} // namespace

// Tells what the task gives to its volume
void test_load_block_data_task_results() {
	struct Volume {
		StdVector<VoxelEngine::BlockDataOutput> outputs;

		static void on_mesh_output(void *, VoxelEngine::BlockMeshOutput &) {}

		static void on_data_output(void *data, VoxelEngine::BlockDataOutput &ob) {
			static_cast<Volume *>(data)->outputs.push_back(std::move(ob));
		}
	};
	Volume volume;
	VoxelEngine::VolumeCallbacks callbacks;
	callbacks.mesh_output_callback = Volume::on_mesh_output;
	callbacks.data_output_callback = Volume::on_data_output;
	callbacks.data = &volume;
	VoxelEngine &engine = VoxelEngine::get_singleton();
	const VolumeID volume_id = engine.add_volume(callbacks);

	Ref<UnreliableStream> stream = create_stream();
	const Vector3i unreadable_position(1, 0, 0);
	const Vector3i missing_position(100, 0, 0);
	stream->set_block_failing(unreadable_position, 0);
#ifdef VOXEL_ENABLE_INSTANCER
	for (const Vector3i bpos : { Vector3i(), unreadable_position, missing_position }) {
		UniquePtr<InstanceBlockData> instances = make_unique_instance<InstanceBlockData>();
		instances->position_range = 16.f;
		VoxelStream::InstancesQueryData q{ std::move(instances), bpos, 0, VoxelStream::RESULT_ERROR };
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
	}
#endif

	std::shared_ptr<StreamingDependency> dependency;
	StreamingDependency::reset(dependency, stream, Ref<VoxelGenerator>());
	std::shared_ptr<VoxelData> data = make_shared_instance<VoxelData>();
	PriorityDependency priority_dependency;
	priority_dependency.shared = make_shared_instance<PriorityDependency::ViewersData>();

	const auto load = [&](const Vector3i bpos, const bool cancel) -> VoxelEngine::BlockDataOutput & {
		volume.outputs.clear();
		TaskCancellationToken token = TaskCancellationToken::create();
		LoadBlockDataTask task(
				volume_id, bpos, 0, BLOCK_SIZE, true, dependency, priority_dependency, false, false, data, token
		);
		ThreadedTaskContext context(0, TaskPriority());
		task.run(context);
		if (cancel) {
			token.cancel();
		}
		task.apply_result();
		ZN_TEST_ASSERT(volume.outputs.size() == 1);
		ZN_TEST_ASSERT(volume.outputs[0].position == bpos);
		return volume.outputs[0];
	};

	{
		VoxelEngine::BlockDataOutput &ob = load(Vector3i(), false);
		ZN_TEST_ASSERT(!ob.dropped);
		ZN_TEST_ASSERT(!ob.read_failed);
		ZN_TEST_ASSERT(ob.voxels != nullptr);
		ZN_TEST_ASSERT(ob.voxels->get_voxel(EDIT_POSITION, CHANNEL) == 10);
#ifdef VOXEL_ENABLE_INSTANCER
		ZN_TEST_ASSERT(ob.instances != nullptr);
#endif
	}
	{
		VoxelEngine::BlockDataOutput &ob = load(unreadable_position, false);
		ZN_TEST_ASSERT(ob.dropped);
		ZN_TEST_ASSERT(ob.read_failed);
		ZN_TEST_ASSERT(ob.voxels == nullptr);
#ifdef VOXEL_ENABLE_INSTANCER
		ZN_TEST_ASSERT(ob.instances == nullptr);
#endif
	}
	{
		// The block was requested again in the meantime, or is not needed anymore
		VoxelEngine::BlockDataOutput &ob = load(unreadable_position, true);
		ZN_TEST_ASSERT(ob.dropped);
		ZN_TEST_ASSERT(!ob.read_failed);
		ZN_TEST_ASSERT(ob.voxels == nullptr);
	}
	{
		// Without voxels there can still be instances
		VoxelEngine::BlockDataOutput &ob = load(missing_position, false);
		ZN_TEST_ASSERT(!ob.dropped);
		ZN_TEST_ASSERT(!ob.read_failed);
		ZN_TEST_ASSERT(ob.voxels == nullptr);
#ifdef VOXEL_ENABLE_INSTANCER
		ZN_TEST_ASSERT(ob.instances != nullptr);
#endif
	}

	engine.remove_volume(volume_id);
}

// One block can't be read for some time
void test_terrain_unreadable_block() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		const Vector3i bpos = Tester::get_block_position(3);
		const Vector3i other_bpos = Tester::get_block_position(0);
		Ref<UnreliableStream> stream = create_stream();
		stream->set_block_failing(bpos, 0);

		Tester tester(tree, stream, type);
		tester.wait_for_blocks_except(bpos);
		tester.wait_for_failed_reads(**stream, bpos, 0, 3);
		tester.wait_for_io();

		ZN_TEST_ASSERT(!tester.has_block(bpos, 0));
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 1);
		ZN_TEST_ASSERT(!tester.is_editable(bpos));
		ZN_TEST_ASSERT(tester.is_editable(other_bpos));
		tester.edit(bpos, 100);
		tester.edit(other_bpos, 101);
		tester.save();
		ZN_TEST_ASSERT(!tester.has_block(bpos, 0));
		ZN_TEST_ASSERT(tester.get_voxel(other_bpos, 0, EDIT_POSITION) == 101);

		stream->repair();
		tester.wait_for_all_blocks();
		check_read_times(stream->get_read_times(bpos, 0));
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
		ZN_TEST_ASSERT(tester.get_voxel(bpos, 0, EDIT_POSITION) == 13);
		ZN_TEST_ASSERT(tester.get_voxel(bpos, 0, OTHER_POSITION) == OTHER_VALUE);
		ZN_TEST_ASSERT(get_saved_voxel(**stream, bpos, 0, EDIT_POSITION) == 13);
		ZN_TEST_ASSERT(get_saved_voxel(**stream, other_bpos, 0, EDIT_POSITION) == 101);

		ZN_TEST_ASSERT(tester.is_editable(bpos));
		tester.edit(bpos, 102);
		tester.save();
		ZN_TEST_ASSERT(get_saved_voxel(**stream, bpos, 0, EDIT_POSITION) == 102);
		ZN_TEST_ASSERT(get_saved_voxel(**stream, bpos, 0, OTHER_POSITION) == OTHER_VALUE);
	});
}

// Damaged blocks stay unreadable. The terrain has to live with it.
void test_terrain_always_unreadable_block() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		// With several LODs, also a block of the last one
		for (unsigned int lod_index = 0; lod_index < (type == FIXED_LOD ? 1u : 2u); ++lod_index) {
			Ref<UnreliableStream> stream = create_stream();
			stream->set_block_failing(Vector3i(), lod_index);

			Tester tester(tree, stream, type);
			// Octrees need the last LOD first
			if (lod_index == 0 || type == LOD_CLIPBOX) {
				tester.wait_for_blocks_except(lod_index == 0 ? Vector3i() : Vector3i(-1, -1, -1));
				tester.edit(Vector3i(1, 1, 1), 100);
			}
			tester.wait_for_failed_reads(**stream, Vector3i(), lod_index, 2);
			tester.save();
			ZN_TEST_ASSERT(!tester.has_block(Vector3i(), lod_index));
			ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 1);
			if (lod_index == 0 || type == LOD_CLIPBOX) {
				ZN_TEST_ASSERT(get_saved_voxel(**stream, Vector3i(1, 1, 1), 0, EDIT_POSITION) == 100);
			}

			// Wait until the block is requested again, so the terrain is removed while the task may still be running
			tester.wait_until([&]() { return stream->get_read_times(Vector3i(), lod_index).size() == 3; });
			tester.remove_terrain();
			const unsigned int read_count = stream->get_read_count();
			tester.process_until_time(get_time_msec() + UnreadableBlocks::FIRST_DELAY_MSEC);
			ZN_TEST_ASSERT(stream->get_read_count() == read_count);
			check_read_times(stream->get_read_times(Vector3i(), lod_index));

			stream->repair();
			ZN_TEST_ASSERT(
					get_saved_voxel(**stream, Vector3i(), lod_index, EDIT_POSITION) ==
					(lod_index == 0 ? 10 : LOD1_VALUE)
			);
		}
	});
}

// As when another program locks a file
void test_terrain_all_blocks_unreadable() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		Ref<UnreliableStream> stream = create_stream();
		stream->set_all_failing();

		Tester tester(tree, stream, type);
		const Vector3i bpos;
		// Octrees need the last LOD first
		const unsigned int lod_index = type == LOD_OCTREE ? 1 : 0;
		tester.wait_for_failed_reads(**stream, bpos, lod_index, 2);
		tester.wait_for_io();
		for (int i = 0; i < Tester::BLOCK_COUNT; ++i) {
			const Vector3i pos = Tester::get_block_position(i);
			ZN_TEST_ASSERT(!tester.has_block(pos, 0));
			ZN_TEST_ASSERT(!tester.is_editable(pos));
			tester.edit(pos, 100);
			check_read_times(stream->get_read_times(pos, 0));
		}
		const int block_count = tester.get_unreadable_block_count();
		ZN_TEST_ASSERT(block_count == (type == FIXED_LOD ? 8 : type == LOD_CLIPBOX ? 9 : 1));
		tester.save();

		stream->repair();
		tester.wait_for_all_blocks();
		tester.check_saved_values(10);
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
		tester.save();
		for (int i = 0; i < Tester::BLOCK_COUNT; ++i) {
			ZN_TEST_ASSERT(get_saved_voxel(**stream, Tester::get_block_position(i), 0, EDIT_POSITION) == 10 + i);
		}
	});
}

// Blocks that no viewer needs are not read again, until a viewer comes back
void test_terrain_unreadable_block_leaves_view() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		const Vector3i bpos = Tester::get_block_position(5);
		Ref<UnreliableStream> stream = create_stream();
		stream->set_block_failing(bpos, 0);

		Tester tester(tree, stream, type);
		tester.wait_for_blocks_except(bpos);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });
		tester.leave();
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 0; });
		tester.wait_for_io();
		const unsigned int read_count = stream->get_read_times(bpos, 0).size();
		tester.process_until_time(get_time_msec() + 2 * UnreadableBlocks::FIRST_DELAY_MSEC);
		ZN_TEST_ASSERT(stream->get_read_times(bpos, 0).size() == read_count);

		// Still unreadable. It starts over, without waiting for the time of an earlier attempt.
		tester.come_back();
		tester.wait_for_blocks_except(bpos);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });
		ZN_TEST_ASSERT(!tester.has_block(bpos, 0));

		stream->repair();
		tester.wait_for_all_blocks();
		tester.check_saved_values(10);
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
	});
}

void test_terrain_unreadable_block_stream_change() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		const Vector3i bpos = Tester::get_block_position(6);
		Ref<UnreliableStream> stream = create_stream();
		stream->set_block_failing(bpos, 0);

		Tester tester(tree, stream, type);
		tester.wait_for_blocks_except(bpos);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });

		// Restart with the same stream
		tester.get_terrain().restart_stream();
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
		tester.wait_for_blocks_except(bpos);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });
		ZN_TEST_ASSERT(!tester.has_block(bpos, 0));

		// Change
		Ref<UnreliableStream> other_stream = create_stream(20);
		tester.get_terrain().set_stream(other_stream);
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
		tester.wait_for_all_blocks();
		tester.check_saved_values(20);
		tester.wait_for_io();
		const unsigned int read_count = stream->get_read_count();
		tester.process_until_time(get_time_msec() + 2 * UnreadableBlocks::FIRST_DELAY_MSEC);
		ZN_TEST_ASSERT(stream->get_read_count() == read_count);

		// The first one works again, and has its own blocks
		stream->repair();
		tester.get_terrain().set_stream(stream);
		tester.wait_for_all_blocks();
		tester.check_saved_values(10);
	});
}

void test_terrain_unreadable_block_outside_new_bounds() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		// With several LODs, the block of the last one, because the first one might not be needed there
		const unsigned int lod_index = type == FIXED_LOD ? 0 : 1;
		const Vector3i bpos = type == FIXED_LOD ? Vector3i(3, 0, 0) : Vector3i(1, 0, 0);
		Ref<UnreliableStream> stream = create_stream();
		save_block(**stream, bpos, lod_index, 30);
		stream->set_block_failing(bpos, lod_index);

		Tester tester(tree, stream, type, 4);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });

		// The block has to be read again in the same update that finds the new bounds
		tester.wait_without_updates(UnreadableBlocks::FIRST_DELAY_MSEC);
		const unsigned int read_count = stream->get_read_times(bpos, lod_index).size();
		tester.set_bounds(2);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 0; });
		tester.wait_for_all_blocks();
		tester.wait_for_io();
		tester.process_until_time(get_time_msec() + 2 * UnreadableBlocks::FIRST_DELAY_MSEC);
		ZN_TEST_ASSERT(stream->get_read_times(bpos, lod_index).size() == read_count);

		tester.set_bounds(4);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });
		ZN_TEST_ASSERT(!tester.has_block(bpos, lod_index));
		stream->repair();
		tester.wait_for_block(bpos, lod_index);
		ZN_TEST_ASSERT(tester.get_voxel(bpos, lod_index, EDIT_POSITION) == 30);
	});
}

void test_terrain_unreadable_block_lod_count_change() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		if (type == FIXED_LOD) {
			return;
		}
		Ref<UnreliableStream> stream = create_stream();
		stream->set_block_failing(Vector3i(), 1);

		Tester tester(tree, stream, type);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });

		tester.get_lod_terrain().set_lod_count(1);
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
		tester.wait_for_blocks_except(Vector3i(-1, -1, -1));
		tester.wait_for_io();
		const unsigned int read_count = stream->get_read_times(Vector3i(), 1).size();
		tester.process_until_time(get_time_msec() + 2 * UnreadableBlocks::FIRST_DELAY_MSEC);
		ZN_TEST_ASSERT(stream->get_read_times(Vector3i(), 1).size() == read_count);

		tester.get_lod_terrain().set_lod_count(2);
		tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });
		ZN_TEST_ASSERT(!tester.has_block(Vector3i(), 1));
		stream->repair();
		tester.wait_for_all_blocks();
		tester.check_saved_values(10);
	});
}

// The terrain has a newer version than the stream, which must not be read
void test_terrain_unreadable_block_waiting_to_be_saved() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		const Vector3i bpos = Tester::get_block_position(2);
		Ref<UnreliableStream> stream = create_stream();
		Tester tester(tree, stream, type);
		tester.wait_for_all_blocks();

		tester.edit(bpos, 100);
		stream->set_saves_failing(true);
		tester.leave();
		tester.wait_for_io();
		stream->set_block_failing(bpos, 0);
		const unsigned int read_count = stream->get_read_times(bpos, 0).size();

		tester.come_back();
		tester.wait_for_all_blocks();
		ZN_TEST_ASSERT(tester.get_voxel(bpos, 0, EDIT_POSITION) == 100);
		ZN_TEST_ASSERT(tester.get_voxel(bpos, 0, OTHER_POSITION) == OTHER_VALUE);
		ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
		ZN_TEST_ASSERT(stream->get_read_times(bpos, 0).size() == read_count);

		stream->set_saves_failing(false);
		stream->repair();
		tester.save();
		ZN_TEST_ASSERT(get_saved_voxel(**stream, bpos, 0, EDIT_POSITION) == 100);
	});
}

// A viewer leaves and comes back while the block is being read again. What the older request gives must not count as the
// answer to the newer one.
void test_voxel_lod_terrain_late_answer_about_unreadable_block() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i bpos = Tester::get_block_position(5);
	Ref<UnreliableStream> stream = create_stream();
	stream->set_block_failing(bpos, 0);

	// Only clipbox streaming cancels requests
	Tester tester(*tree, stream, LOD_CLIPBOX);
	tester.wait_for_blocks_except(bpos);
	tester.wait_for_block(Vector3i(), 1);
	stream->hold_failures();
	tester.wait_until([&]() { return stream->is_holding_failure(); });
	const unsigned int read_count = stream->get_read_times(bpos, 0).size();

	tester.leave();
	tester.wait_until([&]() { return tester.get_unreadable_block_count() == 0; });
	tester.come_back();

	// The older request ends. The newer one can't, because its failure is held too.
	stream->allow_failure();
	tester.wait_until([&]() {
		return tester.get_dropped_load_count() > 0 || tester.get_unreadable_block_count() > 0;
	});
	ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);

	// The newer one ends
	stream->allow_failure();
	tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });
	ZN_TEST_ASSERT(stream->get_read_times(bpos, 0).size() == read_count + 1);

	stream->repair();
	// In case that the next attempt began before
	stream->allow_failure();
	tester.wait_for_all_blocks();
	tester.check_saved_values(10);
}

// As with blocks received from a server
void test_voxel_terrain_unreadable_block_set_directly() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i bpos = Tester::get_block_position(4);
	Ref<UnreliableStream> stream = create_stream();
	stream->set_block_failing(bpos, 0);

	Tester tester(*tree, stream, FIXED_LOD);
	tester.wait_for_blocks_except(bpos);
	tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });

	std::shared_ptr<VoxelBuffer> voxels = create_block(100);
	ZN_TEST_ASSERT(tester.get_fixed_terrain().try_set_block_data(bpos, voxels));
	ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
	ZN_TEST_ASSERT(tester.is_editable(bpos));

	// It is not read anymore
	tester.wait_for_io();
	const unsigned int read_count = stream->get_read_times(bpos, 0).size();
	tester.process_until_time(get_time_msec() + 2 * UnreadableBlocks::FIRST_DELAY_MSEC);
	ZN_TEST_ASSERT(stream->get_read_times(bpos, 0).size() == read_count);
	ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
	ZN_TEST_ASSERT(tester.get_voxel(bpos, 0, EDIT_POSITION) == 100);
}

void test_voxel_terrain_unreadable_block_while_loading_is_off() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Vector3i bpos = Tester::get_block_position(4);
	Ref<UnreliableStream> stream = create_stream();
	stream->set_block_failing(bpos, 0);

	Tester tester(*tree, stream, FIXED_LOD);
	tester.wait_for_blocks_except(bpos);
	tester.wait_until([&]() { return tester.get_unreadable_block_count() == 1; });

	tester.get_fixed_terrain().set_automatic_loading_enabled(false);
	tester.wait_for_io();
	stream->repair();
	const unsigned int read_count = stream->get_read_times(bpos, 0).size();
	tester.process_until_time(get_time_msec() + 3 * UnreadableBlocks::FIRST_DELAY_MSEC);
	ZN_TEST_ASSERT(stream->get_read_times(bpos, 0).size() == read_count);
	ZN_TEST_ASSERT(!tester.has_block(bpos, 0));

	tester.get_fixed_terrain().set_automatic_loading_enabled(true);
	tester.wait_for_all_blocks();
	tester.wait_for_io();
	tester.check_saved_values(10);
	ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
	ZN_TEST_ASSERT(stream->get_read_times(bpos, 0).size() == read_count + 1);
}

// Light of a block waits for the blocks above it to load, but not forever
void test_voxel_terrain_light_below_unreadable_block() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->add_model(Ref<VoxelBlockyModel>(memnew(VoxelBlockyModelEmpty)));
	const int cube_id = library->add_model(Ref<VoxelBlockyModel>(memnew(VoxelBlockyModelCube)));
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);

	const Vector3i top_position(0, 1, 0);
	const Vector3i bottom_position(0, 0, 0);
	Ref<UnreliableStream> stream(memnew(UnreliableStream));
	{
		// A roof
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels->create(Vector3iUtil::create(BLOCK_SIZE));
		voxels->fill_area(cube_id, Vector3i(0, 5, 0), Vector3i(BLOCK_SIZE, 6, BLOCK_SIZE), CHANNEL);
		VoxelStream::VoxelQueryData q{ *voxels, top_position, 0, VoxelStream::RESULT_ERROR };
		stream->save_voxel_block(q);
	}

	StdVector<uint8_t> expected_light;
	{
		Tester tester(*tree, stream, FIXED_LOD, 2, mesher);
		tester.wait_for_all_blocks();
		tester.wait_for_light();
		expected_light = tester.get_light(bottom_position);
	}

	stream->set_block_failing(top_position, 0);
	Tester tester(*tree, stream, FIXED_LOD, 2, mesher);
	tester.wait_for_blocks_except(top_position);
	tester.wait_until([&tester]() { return tester.get_unreadable_block_count() == 1; });
	tester.wait_for_light();
	ZN_TEST_ASSERT(!tester.has_block(top_position, 0));
	ZN_TEST_ASSERT(tester.get_light(bottom_position) != expected_light);

	// The light below follows when the block is there
	stream->repair();
	tester.wait_for_all_blocks();
	tester.wait_for_light();
	ZN_TEST_ASSERT(tester.get_light(bottom_position) == expected_light);
}

#ifdef VOXEL_ENABLE_SQLITE

void test_terrain_locked_database() {
	for_each_terrain_type([](SceneTree &tree, const TerrainType type) {
		zylann::testing::TestDirectory test_dir;
		ZN_TEST_ASSERT(test_dir.is_valid());
		const String path = test_dir.get_path().path_join("database.sqlite");
		Ref<VoxelStreamSQLite> stream;
		stream.instantiate();
		stream->set_database_path(path);
		fill_stream(**stream, 10);
		ZN_TEST_ASSERT(stream->flush());
		// Without anything in its cache
		stream.instantiate();
		stream->set_database_path(path);
		const PackedByteArray bytes_before = FileAccess::get_file_as_bytes(path);
		ZN_TEST_ASSERT(bytes_before.size() > 0);

		{
			UniquePtr<SQLiteExclusiveLock> lock = make_unique_instance<SQLiteExclusiveLock>(path);
			Tester tester(tree, stream, type);
			tester.wait_until([&]() { return tester.get_unreadable_block_count() > 0; });
			for (int i = 0; i < Tester::BLOCK_COUNT; ++i) {
				ZN_TEST_ASSERT(!tester.is_editable(Tester::get_block_position(i)));
				tester.edit(Tester::get_block_position(i), 100);
			}

			lock.reset();
			tester.wait_for_all_blocks();
			tester.check_saved_values(10);
			ZN_TEST_ASSERT(tester.get_unreadable_block_count() == 0);
			tester.save();
			tester.leave();
			tester.wait_for_io();
		}

		stream->set_database_path("");
		ZN_TEST_ASSERT(FileAccess::get_file_as_bytes(path) == bytes_before);
	});
}

#endif

} // namespace zylann::voxel::tests
