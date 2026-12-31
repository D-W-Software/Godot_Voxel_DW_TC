#include "test_sqlite_database_copy.h"
#include "../../constants/voxel_constants.h"
#include "../../engine/voxel_engine.h"
#include "../../streams/sqlite/connection.h"
#include "../../streams/sqlite/copy_database_task.h"
#include "../../streams/sqlite/database_copy.h"
#include "../../streams/sqlite/voxel_stream_sqlite.h"
#include "../../streams/voxel_save_completion_tracker.h"
#include "../../thirdparty/sqlite/sqlite3.h"
#include "../../util/containers/std_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/directory.h"
#include "../../util/godot/classes/file_access.h"
#include "../../util/godot/core/string.h"
#include "../../util/io/file_functions.h"
#include "../../util/math/conv.h"
#include "../../util/math/vector3i.h"
#include "../../util/string/format.h"
#include "../../util/tasks/async_dependency_tracker.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/mutex.h"
#include "../../util/thread/thread.h"
#include "file_write_blocker.h"
#include "sqlite_file_simulator.h"
#include <atomic>
#include <thread>

namespace zylann::voxel::tests {

namespace {

constexpr unsigned int MAX_WAIT_MSEC = 20'000;

template <typename F>
void wait_until(F condition) {
	for (unsigned int i = 0; i < MAX_WAIT_MSEC && !condition(); ++i) {
		VoxelEngine::get_singleton().process();
		Thread::sleep_usec(1000);
	}
	ZN_TEST_ASSERT(condition());
}

// While this exists, no other I/O task runs
class IOBlocker {
public:
	IOBlocker() {
		_state = make_shared_instance<State>();
		VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(Task(_state)));
		const std::shared_ptr<State> state = _state;
		wait_until([state]() { return state->started.load(); });
	}

	~IOBlocker() {
		_state->released = true;
	}

private:
	struct State {
		std::atomic_bool started = { false };
		std::atomic_bool released = { false };
	};

	class Task : public IThreadedTask {
	public:
		Task(std::shared_ptr<State> state) : _task_state(state) {}

		void run(ThreadedTaskContext &ctx) override {
			_task_state->started = true;
			while (!_task_state->released) {
				Thread::sleep_usec(500);
			}
		}

	private:
		std::shared_ptr<State> _task_state;
	};

	std::shared_ptr<State> _state;
};

void save_block(VoxelStreamSQLite &stream, const Vector3i position, const int value) {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb.create(Vector3iUtil::create(16));
	vb.fill(value, 0);
	// Not uniform, so there is more than one value to compare
	vb.set_voxel(value + 1, Vector3i(1, 2, 3), 0);
	VoxelStream::VoxelQueryData q{ vb, position, 0, VoxelStream::RESULT_BLOCK_FOUND };
	stream.save_voxel_block(q);
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
}

// Returns -1 if the block is not found. All voxels must belong to the same version of the block.
int load_block(VoxelStreamSQLite &stream, const Vector3i position) {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	VoxelStream::VoxelQueryData q{ vb, position, 0, VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	if (q.result == VoxelStream::RESULT_BLOCK_NOT_FOUND) {
		return -1;
	}
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
	const int value = vb.get_voxel(Vector3i(), 0);
	VoxelBuffer expected(VoxelBuffer::ALLOCATOR_DEFAULT);
	expected.create(Vector3iUtil::create(16));
	expected.fill(value, 0);
	expected.set_voxel(value + 1, Vector3i(1, 2, 3), 0);
	ZN_TEST_ASSERT(vb.equals(expected));
	return value;
}

Ref<VoxelStreamSQLite> open_stream(const String &database_path) {
	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();
	stream->set_database_path(database_path);
	return stream;
}

int load_block(const String &database_path, const Vector3i position) {
	return load_block(**open_stream(database_path), position);
}

void save_and_flush(VoxelStreamSQLite &stream, const Vector3i position, const int value) {
	save_block(stream, position, value);
	ZN_TEST_ASSERT(stream.flush());
}

class Database {
public:
	explicit Database(const String &path) {
		ZN_TEST_ASSERT(sqlite3_open(zylann::godot::to_std_string(path).c_str(), &_db) == SQLITE_OK);
		sqlite3_busy_timeout(_db, 1000);
	}

	~Database() {
		ZN_TEST_ASSERT(sqlite3_close(_db) == SQLITE_OK);
	}

	void execute(const StdString &sql) {
		ZN_TEST_ASSERT(sqlite3_exec(_db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
	}

	// Returns the first column of the first row
	StdString query(const StdString &sql) {
		sqlite3_stmt *statement = nullptr;
		ZN_TEST_ASSERT(sqlite3_prepare_v2(_db, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK);
		ZN_TEST_ASSERT(sqlite3_step(statement) == SQLITE_ROW);
		const StdString value = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
		sqlite3_finalize(statement);
		return value;
	}

private:
	sqlite3 *_db = nullptr;
};

void check_integrity(const String &path) {
	Database db(path);
	ZN_TEST_ASSERT(db.query("PRAGMA integrity_check") == "ok");
}

bool has_same_rows(const String &path_a, const String &path_b) {
	Database db(path_a);
	db.execute(format("ATTACH '{}' AS other", zylann::godot::to_std_string(path_b)));
	for (const char *table : { "meta", "channels", "blocks" }) {
		const StdString a = format("SELECT * FROM main.{}", table);
		const StdString b = format("SELECT * FROM other.{}", table);
		if (db.query(format("SELECT count(*) FROM ({} EXCEPT {})", a, b)) != "0" ||
			db.query(format("SELECT count(*) FROM ({} EXCEPT {})", b, a)) != "0") {
			return false;
		}
	}
	return true;
}

void check_copy(const String &database_path, const String &copy_path) {
	check_integrity(copy_path);
	ZN_TEST_ASSERT(has_same_rows(database_path, copy_path));
}

typedef StdMap<StdString, StdVector<uint8_t>> DirectoryContents;

// All files with their data. Directories and hidden files (which `TestDirectory` creates) are not included.
DirectoryContents get_contents(const String &directory) {
	DirectoryContents contents;
	Ref<DirAccess> da = zylann::godot::open_directory(directory, nullptr);
	ZN_TEST_ASSERT(da.is_valid());
	da->list_dir_begin();
	for (String name = da->get_next(); name != ""; name = da->get_next()) {
		if (da->current_is_dir() || name.begins_with(".")) {
			continue;
		}
		Error error;
		Ref<FileAccess> f = zylann::godot::open_file(directory.path_join(name), FileAccess::READ, error);
		ZN_TEST_ASSERT(f.is_valid());
		StdVector<uint8_t> data;
		data.resize(f->get_length());
		ZN_TEST_ASSERT(zylann::godot::get_buffer(**f, to_span(data)) == data.size());
		contents[zylann::godot::to_std_string(name)] = std::move(data);
	}
	da->list_dir_end();
	return contents;
}

StdVector<StdString> get_file_names(const String &directory) {
	StdVector<StdString> names;
	for (const auto &item : get_contents(directory)) {
		names.push_back(item.first);
	}
	return names;
}

void create_directory(const String &path) {
	ZN_TEST_ASSERT(DirAccess::make_dir_recursive_absolute(path) == OK);
}

void create_file(const String &path, const char *text) {
	Error error;
	Ref<FileAccess> f = zylann::godot::open_file(path, FileAccess::WRITE, error);
	ZN_TEST_ASSERT(f.is_valid());
	f->store_string(text);
}

void delete_file(const String &path) {
	ZN_TEST_ASSERT(DirAccess::remove_absolute(path) == OK);
}

// Waits until the copy is made or failed, and returns if it was made
bool wait_for_copy(const Ref<VoxelSaveCompletionTracker> &tracker) {
	ZN_TEST_ASSERT(tracker.is_valid());
	ZN_TEST_ASSERT(tracker->get_total_tasks() == 1);
	wait_until([&tracker]() { return tracker->is_complete(); });
	ZN_TEST_ASSERT(tracker->get_remaining_tasks() == 0);
	ZN_TEST_ASSERT(!tracker->is_aborted());
	return !tracker->has_failed();
}

bool copy_and_wait(VoxelStreamSQLite &stream, const String &path) {
	return wait_for_copy(stream.copy_database(path));
}

bool copy_now(VoxelStreamSQLite &stream, const String &path) {
	return stream.copy_database_now(
			zylann::godot::to_std_string(stream.get_database_path()),
			sqlite::get_full_database_path(zylann::godot::to_std_string(path))
	);
}

// A directory with a database and an earlier copy of it. The database has got more blocks since then.
struct CopyTester {
	static constexpr int EARLIER_VALUE = 10;
	static constexpr int VALUE = 20;
	const Vector3i position = Vector3i(1, -2, 3);

	zylann::testing::TestDirectory test_dir;
	String directory;
	String database_path;
	String copy_path;
	Ref<VoxelStreamSQLite> stream;

	CopyTester() {
		ZN_TEST_ASSERT(test_dir.is_valid());
		directory = test_dir.get_path();
		database_path = directory.path_join("database.sqlite");
		copy_path = directory.path_join("copy.sqlite");
		stream = open_stream(database_path);
		save_block(**stream, position, EARLIER_VALUE);
		ZN_TEST_ASSERT(copy_and_wait(**stream, copy_path));
		ZN_TEST_ASSERT(load_block(copy_path, position) == EARLIER_VALUE);
		for (int i = 0; i < 20; ++i) {
			save_block(**stream, Vector3i(i, 100, 0), i);
		}
		save_and_flush(**stream, position, VALUE);
	}

	// To be called after the reason of a failure is gone
	void check_new_copy() {
		ZN_TEST_ASSERT(copy_and_wait(**stream, copy_path));
		check_copy(database_path, copy_path);
		ZN_TEST_ASSERT(load_block(copy_path, position) == VALUE);
		ZN_TEST_ASSERT(get_file_names(directory) == StdVector<StdString>({ "copy.sqlite", "database.sqlite" }));
	}
};

} // namespace

void test_sqlite_database_copy_cached_blocks() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path();
	const String database_path = directory.path_join("database.sqlite");
	// Also shows that such paths are supported. The working directory is the one of the project.
	const String copy_path = String("res://").path_join(directory).path_join("copy.sqlite");
	const String copy_file_path = directory.path_join("copy.sqlite");

	const int flushed_count = 10;
	const int block_count = 40;
	static_assert(block_count < static_cast<int>(VoxelStreamSQLite::CACHE_SIZE));

	Ref<VoxelStreamSQLite> stream = open_stream(database_path);
	for (int i = 0; i < block_count; ++i) {
		save_block(**stream, Vector3i(i, 0, -i), i + 1);
#ifdef VOXEL_ENABLE_INSTANCER
		UniquePtr<InstanceBlockData> data = make_unique_instance<InstanceBlockData>();
		data->position_range = 16.f;
		InstanceBlockData::LayerData layer;
		layer.id = 1;
		layer.scale_min = 0.5f;
		layer.scale_max = 2.f;
		layer.instances.resize(i + 1);
		data->layers.push_back(std::move(layer));
		VoxelStream::InstancesQueryData q{ std::move(data), Vector3i(i, 0, -i), 0, VoxelStream::RESULT_ERROR };
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
		ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
#endif
		if (i + 1 == flushed_count) {
			ZN_TEST_ASSERT(stream->flush());
		}
	}
	{
		Database db(database_path);
		ZN_TEST_ASSERT(db.query("SELECT count(*) FROM blocks") == format("{}", flushed_count));
	}

	ZN_TEST_ASSERT(copy_and_wait(**stream, copy_path));

	check_copy(database_path, copy_file_path);
	{
		Database db(copy_file_path);
		ZN_TEST_ASSERT(db.query("SELECT count(*) FROM blocks") == format("{}", block_count));
	}
	{
		Ref<VoxelStreamSQLite> copy = open_stream(copy_file_path);
		for (int i = 0; i < block_count; ++i) {
			ZN_TEST_ASSERT(load_block(**copy, Vector3i(i, 0, -i)) == i + 1);
#ifdef VOXEL_ENABLE_INSTANCER
			VoxelStream::InstancesQueryData q{ nullptr, Vector3i(i, 0, -i), 0, VoxelStream::RESULT_ERROR };
			copy->load_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			ZN_TEST_ASSERT(q.data != nullptr && q.data->layers.size() == 1);
			ZN_TEST_ASSERT(static_cast<int>(q.data->layers[0].instances.size()) == i + 1);
#endif
		}
	}

	// The stream still works, and later saves only go to the original
	const DirectoryContents contents = get_contents(directory);
	const Vector3i new_position(0, 50, 0);
	save_block(**stream, Vector3i(), 100);
	save_and_flush(**stream, new_position, 101);
	ZN_TEST_ASSERT(load_block(**stream, Vector3i(1, 0, -1)) == 2);
	ZN_TEST_ASSERT(load_block(database_path, Vector3i()) == 100);
	ZN_TEST_ASSERT(load_block(database_path, new_position) == 101);
	ZN_TEST_ASSERT(get_contents(directory).at("copy.sqlite") == contents.at("copy.sqlite"));

	// The next copy replaces the first one, and copying does not change the original
	const DirectoryContents contents2 = get_contents(directory);
	ZN_TEST_ASSERT(copy_and_wait(**stream, copy_path));
	check_copy(database_path, copy_file_path);
	ZN_TEST_ASSERT(load_block(copy_file_path, new_position) == 101);
	const DirectoryContents contents3 = get_contents(directory);
	ZN_TEST_ASSERT(contents3.at("database.sqlite") == contents2.at("database.sqlite"));
	ZN_TEST_ASSERT(contents3.size() == 2);
}

void test_sqlite_database_copy_between_saves() {
	// More than the cache can have
	static constexpr int BLOCK_COUNT = VoxelStreamSQLite::CACHE_SIZE + 30;

	struct Saves {
		Mutex mutex;
		// Null until the copy was requested
		Ref<VoxelSaveCompletionTracker> copy_tracker;
		// Last version of each block that was saved before the copy was made
		StdVector<int> copied_values;
		// Last version of each block that was saved
		StdVector<int> last_values;
		std::atomic_int remaining_count = { 0 };
	};

	class SaveTask : public IThreadedTask {
	public:
		SaveTask(Ref<VoxelStreamSQLite> stream, const int index, const int value, std::shared_ptr<Saves> saves) :
				_stream(stream), _index(index), _value(value), _saves(saves) {
			++_saves->remaining_count;
		}

		~SaveTask() {
			--_saves->remaining_count;
		}

		void run(ThreadedTaskContext &ctx) override {
			save_block(**_stream, Vector3i(_index, 0, 0), _value);
			// I/O tasks run one after another, so the copy was either complete before this task began, or it is made
			// after this task
			MutexLock lock(_saves->mutex);
			_saves->last_values[_index] = _value;
			if (_saves->copy_tracker.is_null() || !_saves->copy_tracker->is_complete()) {
				_saves->copied_values[_index] = _value;
			}
		}

		TaskPriority get_priority() override {
			TaskPriority p;
			p.band2 = constants::TASK_PRIORITY_SAVE_BAND2;
			p.band3 = constants::TASK_PRIORITY_BAND3_DEFAULT;
			return p;
		}

	private:
		Ref<VoxelStreamSQLite> _stream;
		int _index;
		int _value;
		std::shared_ptr<Saves> _saves;
	};

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const String copy_path = test_dir.get_path().path_join("copy.sqlite");
	Ref<VoxelStreamSQLite> stream = open_stream(database_path);
	std::shared_ptr<Saves> saves = make_shared_instance<Saves>();

	const auto push_saves = [&](const int first_value) {
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(SaveTask(stream, i, first_value + i, saves)));
		}
	};

	const auto request_copy = [&]() {
		MutexLock lock(saves->mutex);
		saves->copy_tracker = stream->copy_database(copy_path);
	};

	// The copy must have the version of each block that was the last one when it was made
	const auto check_blocks = [&]() {
		ZN_TEST_ASSERT(wait_for_copy(saves->copy_tracker));
		wait_until([&]() { return saves->remaining_count == 0; });
		check_integrity(copy_path);
		Ref<VoxelStreamSQLite> copy = open_stream(copy_path);
		for (int i = 0; i < BLOCK_COUNT; ++i) {
			ZN_TEST_ASSERT(load_block(**copy, Vector3i(i, 0, 0)) == saves->copied_values[i]);
		}
		Database db(copy_path);
		ZN_TEST_ASSERT(db.query("SELECT count(*) FROM blocks") == format("{}", BLOCK_COUNT));
	};

	// This version is saved before the call, so the copy must have it or a later one
	for (int i = 0; i < BLOCK_COUNT; ++i) {
		save_block(**stream, Vector3i(i, 0, 0), 1000 + i);
		saves->copied_values.push_back(1000 + i);
	}
	saves->last_values = saves->copied_values;
	{
		IOBlocker blocker;
		push_saves(2000);
		request_copy();
		push_saves(3000);
		ZN_TEST_ASSERT(!saves->copy_tracker->is_complete());
		ZN_TEST_ASSERT(saves->copy_tracker->get_remaining_tasks() == 1);
	}
	check_blocks();

	// Again while saves are running, without holding them. No task runs now, so this needs no lock.
	saves->copy_tracker.unref();
	saves->copied_values = saves->last_values;
	push_saves(4000);
	push_saves(5000);
	wait_until([&]() { return saves->remaining_count < 2 * BLOCK_COUNT - 10; });
	request_copy();
	push_saves(6000);
	check_blocks();
}

void test_sqlite_database_copy_while_loads_wait() {
	struct Loads {
		std::atomic_bool stopped = { false };
		std::atomic_int pending_count = { 0 };
	};

	// Adds another one before it ends, so there is always one waiting
	class LoadTask : public IThreadedTask {
	public:
		LoadTask(std::shared_ptr<Loads> loads) : _loads(loads) {
			++_loads->pending_count;
		}

		void run(ThreadedTaskContext &ctx) override {
			if (!_loads->stopped) {
				VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(LoadTask(_loads)));
				Thread::sleep_usec(1000);
			}
			--_loads->pending_count;
		}

		TaskPriority get_priority() override {
			TaskPriority p;
			p.band2 = constants::TASK_PRIORITY_LOAD_BAND2;
			p.band3 = constants::TASK_PRIORITY_BAND3_DEFAULT;
			return p;
		}

	private:
		std::shared_ptr<Loads> _loads;
	};

	CopyTester tester;
	// Tasks added last run first until they are sorted by priority, so when the copy is requested makes a difference
	for (const bool loads_first : { false, true }) {
		std::shared_ptr<Loads> loads = make_shared_instance<Loads>();
		Ref<VoxelSaveCompletionTracker> tracker;
		{
			IOBlocker blocker;
			if (!loads_first) {
				tracker = tester.stream->copy_database(tester.copy_path);
			}
			for (unsigned int i = 0; i < 10; ++i) {
				VoxelEngine::get_singleton().push_async_io_task(ZN_NEW(LoadTask(loads)));
			}
		}
		if (loads_first) {
			tracker = tester.stream->copy_database(tester.copy_path);
		}
		const bool success = wait_for_copy(tracker);
		ZN_TEST_ASSERT(loads->pending_count > 0);
		loads->stopped = true;
		wait_until([&loads]() { return loads->pending_count == 0; });
		ZN_TEST_ASSERT(success);
		check_copy(tester.database_path, tester.copy_path);
	}
}

void test_sqlite_database_copy_invalid_paths() {
	CopyTester tester;
	const String subdirectory = tester.directory.path_join("subdirectory");
	create_directory(subdirectory);
	const DirectoryContents contents = get_contents(tester.directory);

	const String paths[] = { String(),
							 tester.directory.path_join("missing").path_join("copy.sqlite"),
							 subdirectory,
							 subdirectory + String("/"),
							 // The parent is not a directory
							 tester.copy_path.path_join("copy.sqlite") };
	for (const String &path : paths) {
		const Ref<VoxelSaveCompletionTracker> tracker = tester.stream->copy_database(path);
		// Known at once
		ZN_TEST_ASSERT(tracker.is_valid());
		ZN_TEST_ASSERT(tracker->is_complete());
		ZN_TEST_ASSERT(!wait_for_copy(tracker));
		ZN_TEST_ASSERT(get_contents(tester.directory) == contents);
		ZN_TEST_ASSERT(get_file_names(subdirectory).size() == 0);
	}

	Ref<VoxelStreamSQLite> stream_without_path;
	stream_without_path.instantiate();
	ZN_TEST_ASSERT(!copy_and_wait(**stream_without_path, tester.copy_path));
	ZN_TEST_ASSERT(get_contents(tester.directory) == contents);

	tester.check_new_copy();
}

void test_sqlite_database_copy_to_itself() {
	CopyTester tester;
	create_directory(tester.directory.path_join("subdirectory"));
	const String link_path = tester.directory.path_join("link.sqlite");
	const bool has_link = create_hard_link(tester.database_path, link_path);

	StdVector<String> paths;
	paths.push_back(tester.database_path);
	paths.push_back(String("res://").path_join(tester.database_path));
	paths.push_back(tester.directory.path_join("subdirectory/.././database.sqlite"));
	paths.push_back(
			zylann::godot::to_godot(sqlite::get_full_database_path(zylann::godot::to_std_string(tester.database_path)))
	);
	if (has_link) {
		paths.push_back(link_path);
	}
#ifdef _WIN32
	paths.push_back(tester.database_path.replace("/", "\\"));
	paths.push_back(tester.directory.path_join("DATABASE.sqlite"));
	paths.push_back(tester.directory.path_join("DATABASE.sqlite-WAL"));
	// The system ignores a dot at the end
	paths.push_back(tester.database_path + String("."));
#endif
	paths.push_back(tester.database_path + String("-journal"));
	paths.push_back(tester.database_path + String("-wal"));
	paths.push_back(tester.database_path + String("-shm"));

	const DirectoryContents contents = get_contents(tester.directory);
	for (const String &path : paths) {
		const Ref<VoxelSaveCompletionTracker> tracker = tester.stream->copy_database(path);
		ZN_TEST_ASSERT(tracker->is_complete());
		ZN_TEST_ASSERT(!wait_for_copy(tracker));
		ZN_TEST_ASSERT(get_contents(tester.directory) == contents);
	}

	if (has_link) {
		delete_file(link_path);
	}
	tester.check_new_copy();

	// The target becomes the database while the copy waits
	if (has_link) {
		Ref<VoxelSaveCompletionTracker> tracker;
		{
			IOBlocker blocker;
			tracker = tester.stream->copy_database(link_path);
			ZN_TEST_ASSERT(!tracker->is_complete());
			ZN_TEST_ASSERT(create_hard_link(tester.database_path, link_path));
		}
		const DirectoryContents linked_contents = get_contents(tester.directory);
		ZN_TEST_ASSERT(!wait_for_copy(tracker));
		ZN_TEST_ASSERT(get_contents(tester.directory) == linked_contents);
		ZN_TEST_ASSERT(sqlite::check_copy_target("missing", zylann::godot::to_std_string(link_path)));
		ZN_TEST_ASSERT(!sqlite::check_copy_target(
				zylann::godot::to_std_string(tester.database_path), zylann::godot::to_std_string(link_path)
		));
	}
}

void test_sqlite_database_copy_of_missing_database() {
	CopyTester tester;
	const DirectoryContents contents = get_contents(tester.directory);
	const String missing_path = tester.directory.path_join("missing.sqlite");
	{
		Ref<VoxelStreamSQLite> stream = open_stream(missing_path);
		ZN_TEST_ASSERT(!copy_and_wait(**stream, tester.copy_path));
	}
	// The earlier copy was not replaced by an empty database, and none was created
	ZN_TEST_ASSERT(get_contents(tester.directory) == contents);

	// Without a file
	{
		Ref<VoxelStreamSQLite> stream = open_stream(":memory:");
		save_block(**stream, Vector3i(), 5);
		ZN_TEST_ASSERT(!copy_and_wait(**stream, tester.copy_path));
	}
	{
		sqlite::Connection connection;
		ZN_TEST_ASSERT(connection.open(":memory:", sqlite::BlockLocation::FORMAT_INT64_X16_Y16_Z16_L16));
		ZN_TEST_ASSERT(!sqlite::copy_database(connection, zylann::godot::to_std_string(tester.copy_path)));
	}
	ZN_TEST_ASSERT(get_contents(tester.directory) == contents);
}

void test_sqlite_database_copy_while_locked() {
	CopyTester tester;
	const DirectoryContents contents = get_contents(tester.directory);
	{
		SQLiteExclusiveLock lock(tester.database_path);
		// Nothing has to be flushed, so copying itself fails
		ZN_TEST_ASSERT(!copy_and_wait(**tester.stream, tester.copy_path));
		// Here the flush fails
		save_block(**tester.stream, Vector3i(), 30);
		ZN_TEST_ASSERT(!copy_and_wait(**tester.stream, tester.copy_path));
	}
	{
		// Others can read the database, but not write into it. So it could be copied, but without the cached block.
		Database db(tester.database_path);
		db.execute("BEGIN IMMEDIATE");
		ZN_TEST_ASSERT(!copy_and_wait(**tester.stream, tester.copy_path));
		db.execute("ROLLBACK");
	}
	ZN_TEST_ASSERT(get_contents(tester.directory) == contents);

	tester.check_new_copy();
	// The block is not lost
	ZN_TEST_ASSERT(load_block(tester.copy_path, Vector3i()) == 30);
}

void test_sqlite_database_copy_to_full_disk() {
	// Has to be destroyed last
	SQLiteFileSimulator simulator;
	CopyTester tester;
	const DirectoryContents contents = get_contents(tester.directory);

	simulator.set_full(true);
	ZN_TEST_ASSERT(!copy_and_wait(**tester.stream, tester.copy_path));
	ZN_TEST_ASSERT(simulator.get_refused_write_count() > 0);
	simulator.set_full(false);
	ZN_TEST_ASSERT(get_contents(tester.directory) == contents);

	tester.check_new_copy();
}

void test_sqlite_database_copy_with_io_errors() {
	SQLiteFileSimulator simulator;
	CopyTester tester;
	const DirectoryContents contents = get_contents(tester.directory);

	enum Operation { READ, WRITE, SYNC, LOCK, OPERATION_COUNT };

	for (unsigned int operation = 0; operation < OPERATION_COUNT; ++operation) {
		unsigned int failed_count = 0;
		// Each of them fails once
		for (unsigned int i = 0;; ++i) {
			ZN_TEST_ASSERT(i < 200);
			// A new stream has nothing in the cache of SQLite
			Ref<VoxelStreamSQLite> stream = open_stream(tester.database_path);
			ZN_TEST_ASSERT(load_block(**stream, tester.position) == CopyTester::VALUE);
			switch (operation) {
				case READ:
					simulator.fail_read_after(i);
					break;
				case WRITE:
					simulator.fail_write_after(i);
					break;
				case SYNC:
					simulator.fail_sync_after(i);
					break;
				default:
					simulator.fail_lock_after(i);
					break;
			}
			const bool success = copy_now(**stream, tester.copy_path);
			bool all_succeeded = false;
			switch (operation) {
				case READ:
					all_succeeded = !simulator.stop_failing_reads();
					break;
				case WRITE:
					all_succeeded = !simulator.stop_failing_writes();
					break;
				case SYNC:
					all_succeeded = !simulator.stop_failing_syncs();
					break;
				default:
					all_succeeded = !simulator.stop_failing_locks();
					break;
			}
			if (all_succeeded) {
				ZN_TEST_ASSERT(success);
				check_copy(tester.database_path, tester.copy_path);
				break;
			}
			ZN_TEST_ASSERT(!success);
			++failed_count;
			ZN_TEST_ASSERT(get_contents(tester.directory) == contents);
		}
		ZN_TEST_ASSERT(failed_count > 0);
		// Put the earlier copy back
		Error error;
		Ref<FileAccess> f = zylann::godot::open_file(tester.copy_path, FileAccess::WRITE, error);
		ZN_TEST_ASSERT(f.is_valid());
		zylann::godot::store_buffer(**f, to_span(contents.at("copy.sqlite")));
	}
	tester.check_new_copy();
}

void test_sqlite_database_copy_failed_replacement() {
	CopyTester tester;
	const DirectoryContents contents = get_contents(tester.directory);

	// Something that can't be replaced appears while the copy waits
	const String blocked_path = tester.directory.path_join("blocked.sqlite");
	Ref<VoxelSaveCompletionTracker> tracker;
	{
		IOBlocker blocker;
		tracker = tester.stream->copy_database(blocked_path);
		create_directory(blocked_path.path_join("subdirectory"));
	}
	ZN_TEST_ASSERT(!wait_for_copy(tracker));
	ZN_TEST_ASSERT(zylann::godot::directory_exists(blocked_path.path_join("subdirectory")));
	ZN_TEST_ASSERT(get_contents(tester.directory) == contents);

#ifdef _WIN32
	// Open files can't be replaced. Other systems allow it.
	{
		Database db(tester.copy_path);
		ZN_TEST_ASSERT(db.query("PRAGMA integrity_check") == "ok");
		ZN_TEST_ASSERT(!copy_and_wait(**tester.stream, tester.copy_path));
		ZN_TEST_ASSERT(get_contents(tester.directory) == contents);
	}
#endif
	tester.check_new_copy();
}

void test_sqlite_database_copy_beside_files_of_earlier_copy() {
	CopyTester tester;
	for (const char *suffix : { "-journal", "-wal" }) {
		const String path = tester.copy_path + String(suffix);
		create_file(path, "Changes of the earlier copy");
		const DirectoryContents contents = get_contents(tester.directory);
		ZN_TEST_ASSERT(!copy_and_wait(**tester.stream, tester.copy_path));
		ZN_TEST_ASSERT(get_contents(tester.directory) == contents);
		delete_file(path);
	}

	// Same if it appears during the copy
	{
		SQLiteFileSimulator simulator;
		Ref<VoxelStreamSQLite> stream = open_stream(tester.database_path);
		ZN_TEST_ASSERT(load_block(**stream, tester.position) == CopyTester::VALUE);
		const DirectoryContents contents = get_contents(tester.directory);
		String path = tester.copy_path + String("-wal");
		simulator.call_before_page_read(
				1,
				[](void *data) { create_file(*static_cast<const String *>(data), "Changes of the earlier copy"); },
				&path
		);
		ZN_TEST_ASSERT(!copy_now(**stream, tester.copy_path));
		ZN_TEST_ASSERT(simulator.stop_callback());
		delete_file(path);
		ZN_TEST_ASSERT(get_contents(tester.directory) == contents);

		// If it is there from the beginning, nothing is copied in vain
		create_file(path, "Changes of the earlier copy");
		simulator.set_full(true);
		ZN_TEST_ASSERT(!copy_now(**stream, tester.copy_path));
		ZN_TEST_ASSERT(simulator.get_refused_write_count() == 0);
		simulator.set_full(false);
		delete_file(path);
	}
	tester.check_new_copy();
}

void test_sqlite_database_copy_of_write_ahead_log() {
	CopyTester tester;
	{
		// While this is open, the content of the log stays there
		Database db(tester.database_path);
		ZN_TEST_ASSERT(db.query("PRAGMA journal_mode=WAL") == "wal");
		db.execute("PRAGMA wal_autocheckpoint=0");
		// It only counts as a user of the log once it has read something
		ZN_TEST_ASSERT(db.query("SELECT count(*) FROM blocks") == "21");
		const DirectoryContents contents = get_contents(tester.directory);
		{
			Ref<VoxelStreamSQLite> stream = open_stream(tester.database_path);
			save_and_flush(**stream, Vector3i(7, 7, 7), 70);
			save_block(**stream, Vector3i(8, 8, 8), 80);
			ZN_TEST_ASSERT(copy_and_wait(**stream, tester.copy_path));
		}
		const DirectoryContents new_contents = get_contents(tester.directory);
		ZN_TEST_ASSERT(new_contents.at("database.sqlite") == contents.at("database.sqlite"));
		ZN_TEST_ASSERT(new_contents.at("database.sqlite-wal").size() > 0);
		ZN_TEST_ASSERT(new_contents.count("copy.sqlite-wal") == 0);
		ZN_TEST_ASSERT(new_contents.count("copy.sqlite-shm") == 0);

		check_copy(tester.database_path, tester.copy_path);
		ZN_TEST_ASSERT(load_block(tester.copy_path, Vector3i(7, 7, 7)) == 70);
		ZN_TEST_ASSERT(load_block(tester.copy_path, Vector3i(8, 8, 8)) == 80);
	}
}

void test_sqlite_database_copy_while_another_connection_writes() {
	SQLiteFileSimulator simulator;
	CopyTester tester;
	Database db(tester.database_path);
	ZN_TEST_ASSERT(db.query("PRAGMA journal_mode=WAL") == "wal");
	db.execute("UPDATE blocks SET vb = zeroblob(9000)");

	struct Writer {
		Database &db;
		int count = 0;
	};
	Writer writer{ db };

	for (const int previous_reads : { 0, 1, 2, 5, 10, 20, 40 }) {
		Ref<VoxelStreamSQLite> stream = open_stream(tester.database_path);
		ZN_TEST_ASSERT(load_block(**stream, Vector3i(500, 0, 0)) == -1);
		simulator.call_before_page_read(
				previous_reads,
				[](void *data) {
					Writer &w = *static_cast<Writer *>(data);
					++w.count;
					// All blocks in one transaction
					w.db.execute(format("UPDATE blocks SET vb = zeroblob({})", 9000 + w.count));
				},
				&writer
		);
		ZN_TEST_ASSERT(copy_now(**stream, tester.copy_path));
		ZN_TEST_ASSERT(simulator.stop_callback());
		check_integrity(tester.copy_path);
		// Blocks of before and after that transaction are not mixed
		Database copy(tester.copy_path);
		ZN_TEST_ASSERT(copy.query("SELECT count(DISTINCT length(vb)) FROM blocks") == "1");
		ZN_TEST_ASSERT(copy.query("SELECT count(*) FROM blocks") == "21");
	}
	ZN_TEST_ASSERT(writer.count == 7);
}

void test_sqlite_database_copy_after_changing_path() {
	CopyTester tester;
	const DirectoryContents contents = get_contents(tester.directory);
	const String other_path = tester.directory.path_join("other.sqlite");
	Ref<VoxelSaveCompletionTracker> tracker;
	{
		IOBlocker blocker;
		tracker = tester.stream->copy_database(tester.copy_path);
		tester.stream->set_database_path(other_path);
		save_block(**tester.stream, Vector3i(9, 9, 9), 90);
	}
	ZN_TEST_ASSERT(!wait_for_copy(tracker));
	DirectoryContents new_contents = get_contents(tester.directory);
	ZN_TEST_ASSERT(new_contents.at("copy.sqlite") == contents.at("copy.sqlite"));
	// The block for the other database did not get into this one
	ZN_TEST_ASSERT(new_contents.at("database.sqlite") == contents.at("database.sqlite"));

	ZN_TEST_ASSERT(copy_and_wait(**tester.stream, tester.copy_path));
	check_copy(other_path, tester.copy_path);
	ZN_TEST_ASSERT(load_block(tester.copy_path, Vector3i(9, 9, 9)) == 90);
}

void test_sqlite_database_copy_after_releasing_stream() {
	CopyTester tester;
	Ref<VoxelSaveCompletionTracker> tracker;
	{
		IOBlocker blocker;
		save_block(**tester.stream, Vector3i(9, 9, 9), 90);
		tracker = tester.stream->copy_database(tester.copy_path);
		tester.stream.unref();
	}
	// Not processing, which would delete the task
	for (unsigned int i = 0; i < MAX_WAIT_MSEC && !tracker->is_complete(); ++i) {
		Thread::sleep_usec(1000);
	}
	ZN_TEST_ASSERT(tracker->is_complete());
	ZN_TEST_ASSERT(!tracker->has_failed());
	check_copy(tester.database_path, tester.copy_path);
	ZN_TEST_ASSERT(load_block(tester.copy_path, Vector3i(9, 9, 9)) == 90);
	// The stream is gone: on Windows, open databases can't be renamed
	const StdString database_path = zylann::godot::to_std_string(tester.database_path);
	ZN_TEST_ASSERT(rename_or_replace_file(database_path.c_str(), (database_path + "2").c_str()));
	wait_until([]() { return CopyDatabaseTask::debug_get_running_count() == 0; });
}

void test_sqlite_database_copy_twice_at_once() {
	CopyTester tester;
	const String other_path = tester.directory.path_join("other.sqlite");
	Ref<VoxelStreamSQLite> other_stream = open_stream(other_path);
	for (int i = 0; i < 40; ++i) {
		save_block(**other_stream, Vector3i(i, 0, 0), i);
	}
	ZN_TEST_ASSERT(other_stream->flush());

	// Tasks run one after another, but the same can happen with two processes
	std::atomic_int success_count = { 0 };
	const auto copy_repeatedly = [&](VoxelStreamSQLite &stream) {
		for (unsigned int i = 0; i < 20; ++i) {
			if (copy_now(stream, tester.copy_path)) {
				++success_count;
			}
		}
	};
	std::thread thread([&]() { copy_repeatedly(**other_stream); });
	copy_repeatedly(**tester.stream);
	thread.join();

	ZN_TEST_ASSERT(success_count > 0);
	check_integrity(tester.copy_path);
	ZN_TEST_ASSERT(
			has_same_rows(tester.database_path, tester.copy_path) != has_same_rows(other_path, tester.copy_path)
	);
	ZN_TEST_ASSERT(get_contents(tester.directory).size() == 3);
}

void test_sqlite_database_copy_during_another_copy() {
	SQLiteFileSimulator simulator;
	CopyTester tester;
	{
		// More pages, so there are enough reads while the copy is being written
		Database db(tester.database_path);
		db.execute("UPDATE blocks SET vb = zeroblob(9000)");
	}
	const String other_path = tester.directory.path_join("other.sqlite");
	Ref<VoxelStreamSQLite> other_stream = open_stream(other_path);
	save_and_flush(**other_stream, tester.position, 40);

	struct OtherCopy {
		VoxelStreamSQLite &stream;
		const String &path;
		bool success = false;
	};
	OtherCopy other_copy{ **other_stream, tester.copy_path };

	// A new stream has nothing in the cache of SQLite
	Ref<VoxelStreamSQLite> stream = open_stream(tester.database_path);
	ZN_TEST_ASSERT(load_block(**stream, Vector3i(500, 0, 0)) == -1);
	// The first reads are done before the temporary file is locked
	simulator.call_before_page_read(
			3,
			[](void *data) {
				OtherCopy &c = *static_cast<OtherCopy *>(data);
				c.success = copy_now(c.stream, c.path) && load_block(c.path, Vector3i(1, -2, 3)) == 40;
			},
			&other_copy
	);
	// Both have the same target, but each has its own temporary file. The one that ends last stays.
	ZN_TEST_ASSERT(copy_now(**stream, tester.copy_path));
	ZN_TEST_ASSERT(simulator.stop_callback());
	ZN_TEST_ASSERT(other_copy.success);
	check_copy(tester.database_path, tester.copy_path);
	ZN_TEST_ASSERT(get_contents(tester.directory).size() == 3);
}

void test_sqlite_database_copy_task_never_run() {
	// Tasks of previous tests are only deleted when the engine processes them
	wait_until([]() { return CopyDatabaseTask::debug_get_running_count() == 0; });
	std::shared_ptr<AsyncDependencyTracker> tracker = make_shared_instance<AsyncDependencyTracker>(1);
	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();
	CopyDatabaseTask *task = ZN_NEW(CopyDatabaseTask(stream, "a", "b", tracker));
	ZN_TEST_ASSERT(CopyDatabaseTask::debug_get_running_count() == 1);
	// Loads that wait at the same time never have this priority
	ZN_TEST_ASSERT(task->get_priority().band3 >= TaskPriority::BAND3_URGENT_MIN);
	ZN_DELETE(task);
	ZN_TEST_ASSERT(CopyDatabaseTask::debug_get_running_count() == 0);
	ZN_TEST_ASSERT(tracker->is_aborted());
}

} // namespace zylann::voxel::tests
