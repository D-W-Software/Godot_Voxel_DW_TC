#include "test_stream_sqlite.h"
#include "../../streams/sqlite/block_location.h"
#include "../../streams/sqlite/connection.h"
#include "../../streams/sqlite/voxel_stream_sqlite.h"
#include "../../streams/voxel_block_serializer_gd.h"
#include "../../streams/voxel_stream_cache.h"
#include "../../thirdparty/sqlite/sqlite3.h"
#include "../../util/containers/container_funcs.h"
#include "../../util/godot/classes/file_access.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/godot/core/string.h"
#include "../../util/math/conv.h"
#include "../../util/math/vector3i.h"
#include "../../util/profiling.h"
#include "../../util/profiling_clock.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "sqlite_file_simulator.h"
#include <atomic>
#include <chrono>
#include <thread>

namespace zylann::voxel::tests {

namespace {
void test_voxel_stream_sqlite_basic(
		const bool with_key_cache,
		const VoxelStreamSQLite::CoordinateFormat coordinate_format,
		const Vector3i block_position,
		const godot::VoxelBlockSerializer::Compression compression
) {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());

	const String database_path = test_dir.get_path().path_join("database.sqlite");

	VoxelBuffer vb1(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb1.create(Vector3i(16, 16, 16));
	vb1.fill_area(1, Vector3i(5, 5, 5), Vector3i(10, 11, 12), 0);
	const Vector3i vb1_pos = block_position;

	{
		Ref<VoxelStreamSQLite> stream;
		stream.instantiate();
		stream->set_key_cache_enabled(with_key_cache);
		stream->set_database_path(database_path);
		stream->set_preferred_coordinate_format(coordinate_format);
		stream->set_compression_mode(compression);
		// Save block
		{
			VoxelStreamSQLite::VoxelQueryData q{ vb1, vb1_pos, 0, VoxelStream::RESULT_ERROR };
			stream->save_voxel_block(q);
			// Result is not set currently for saves...
			// ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
		}
		// Load it back (caching might take effect)
		{
			VoxelBuffer loaded_vb1(VoxelBuffer::ALLOCATOR_DEFAULT);
			VoxelStreamSQLite::VoxelQueryData q{ loaded_vb1, vb1_pos, 0, VoxelStream::RESULT_ERROR };
			stream->load_voxel_block(q);
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			ZN_TEST_ASSERT(loaded_vb1.equals(vb1));
		}
		// Flush before the stream object is destroyed
		stream->flush();
	}
	{
		// Create new stream object and reopen the database (avoids caching effects).
		Ref<VoxelStreamSQLite> stream;
		stream.instantiate();
		stream->set_key_cache_enabled(with_key_cache);
		stream->set_database_path(database_path);
		stream->set_compression_mode(compression);
		{
			VoxelBuffer loaded_vb1(VoxelBuffer::ALLOCATOR_DEFAULT);
			VoxelStreamSQLite::VoxelQueryData q{ loaded_vb1, vb1_pos, 0, VoxelStream::RESULT_ERROR };
			stream->load_voxel_block(q);
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			ZN_TEST_ASSERT(loaded_vb1.equals(vb1));
		}
	}
}
} // namespace

void test_voxel_stream_sqlite_basic() {
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X16_Y16_Z16_L16,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			true,
			VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X16_Y16_Z16_L16,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			true,
			VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_STRING_CSD,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			true,
			VoxelStreamSQLite::COORDINATE_FORMAT_STRING_CSD,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			true,
			VoxelStreamSQLite::COORDINATE_FORMAT_STRING_CSD,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_ZSTD
	);
	test_voxel_stream_sqlite_basic(
			true,
			VoxelStreamSQLite::COORDINATE_FORMAT_STRING_CSD,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_NONE
	);
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			true,
			VoxelStreamSQLite::COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5,
			Vector3i(1, 2, -3),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);

	// Extras with large coordinates
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7,
			Vector3i(100'000, 150'000, -200'000),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_STRING_CSD,
			Vector3i(10'000'000, -20'000'000, 30'000'000),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
	test_voxel_stream_sqlite_basic(
			false,
			VoxelStreamSQLite::COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5,
			Vector3i(10'000'000, -11'000'000, 12'000'000),
			godot::VoxelBlockSerializer::Compression::COMPRESSION_LZ4
	);
}

void test_voxel_stream_sqlite_coordinate_format(const VoxelStreamSQLite::CoordinateFormat coordinate_format) {
	ZN_PROFILE_SCOPE();

	struct BlockInfo {
		Vector3i position;
		uint8_t lod_index;
		unsigned int id;

		static bool contains_location(const std::vector<BlockInfo> &blocks, Vector3i bpos, uint8_t lod_index) {
			for (const BlockInfo &bi : blocks) {
				if (bi.position == bpos && bi.lod_index == lod_index) {
					return true;
				}
			}
			return false;
		}
	};

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());

	const String database_path = test_dir.get_path().path_join("database.sqlite");

	// Generate random locations
	RandomPCG rng;
	rng.seed(131183);
	std::vector<BlockInfo> blocks;
	blocks.resize(256);
	const int radius = 10000;
	// TODO Generate clusters/lines instead, to match what saves look like in practice?
	for (unsigned int i = 0; i < blocks.size(); ++i) {
		for (int attempt = 0; attempt < 10; ++attempt) {
			const uint8_t lod_index = rng.rand() % constants::MAX_LOD;
			const BlockInfo bi{ math::wrap(
										Vector3i(rng.rand(), rng.rand(), rng.rand()), Vector3iUtil::create(2 * radius)
								) - Vector3iUtil::create(radius),
								lod_index,
								i };
			if (!BlockInfo::contains_location(blocks, bi.position, bi.lod_index)) {
				blocks[i] = bi;
				break;
			}
		}
	}

	// Create a database populated with a lot of blocks
	{
		Ref<VoxelStreamSQLite> stream;
		stream.instantiate();
		stream->set_preferred_coordinate_format(coordinate_format);
		stream->set_database_path(database_path);

		ProfilingClock pclock;

		for (unsigned int i = 0; i < blocks.size(); ++i) {
			const BlockInfo block = blocks[i];
			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			vb.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));

			// The bottom layer will be filled by the index of the block
			vb.fill(i, 0);
			// A random amount of layers above will be random
			const int h = rng.rand() % (vb.get_size().y - 1) + 1;
			Vector3i rpos;
			for (rpos.z = 0; rpos.z < vb.get_size().z; ++rpos.z) {
				for (rpos.x = 0; rpos.x < vb.get_size().x; ++rpos.x) {
					for (rpos.y = 1; rpos.y < h; ++rpos.y) {
						const int rv = rng.rand() % 256;
						vb.set_voxel(rv, rpos, 0);
					}
				}
			}

			VoxelStreamSQLite::VoxelQueryData q{ vb, block.position, block.lod_index, VoxelStreamSQLite::RESULT_ERROR };
			stream->save_voxel_block(q);
		}

		stream->flush();

		const uint64_t elapsed_us = pclock.get_elapsed_microseconds();
		ZN_PRINT_VERBOSE(format("Writes time with coordinate format {}: {} us", coordinate_format, elapsed_us));
	}

	// Roughly shuffle locations
	for (unsigned int i = 0; i < blocks.size(); ++i) {
		const unsigned int j = rng.rand() % blocks.size();
		const BlockInfo &temp = blocks[i];
		blocks[i] = blocks[j];
		blocks[j] = temp;
	}

	// Reopen and read them all
	{
		Ref<VoxelStreamSQLite> stream;
		stream.instantiate();
		stream->set_key_cache_enabled(true);
		stream->set_database_path(database_path);

		VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);

		ZN_PROFILE_SCOPE();
		ProfilingClock pclock;

		for (unsigned int i = 0; i < blocks.size(); ++i) {
			const BlockInfo block = blocks[i];
			VoxelStreamSQLite::VoxelQueryData q{ vb, block.position, block.lod_index, VoxelStreamSQLite::RESULT_ERROR };
			{
				ZN_PROFILE_SCOPE();
				stream->load_voxel_block(q);
			}
			ZN_TEST_ASSERT(q.result == VoxelStreamSQLite::RESULT_BLOCK_FOUND);

			const unsigned int v = vb.get_voxel(Vector3i(vb.get_size().x / 2, 0, vb.get_size().z / 2), 0);
			ZN_TEST_ASSERT(v == block.id);
		}

		const uint64_t elapsed_us = pclock.get_elapsed_microseconds();
		ZN_PRINT_VERBOSE(format("Reads time with coordinate format {}: {} us", coordinate_format, elapsed_us));
	}
}

void test_voxel_stream_sqlite_coordinate_format() {
	test_voxel_stream_sqlite_coordinate_format(VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X16_Y16_Z16_L16);
	test_voxel_stream_sqlite_coordinate_format(VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7);
	test_voxel_stream_sqlite_coordinate_format(VoxelStreamSQLite::COORDINATE_FORMAT_STRING_CSD);
	test_voxel_stream_sqlite_coordinate_format(VoxelStreamSQLite::COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5);
}

void test_voxel_stream_sqlite_key_string_csd_encoding(Vector3i pos, uint8_t lod_index, std::string_view expected) {
	using namespace sqlite;

	FixedArray<uint8_t, STRING_LOCATION_MAX_LENGTH> buffer;
	const BlockLocation loc{ pos, lod_index };
	std::string_view sv = loc.encode_string_csd(buffer);
	ZN_ASSERT(sv == expected);
	BlockLocation loc2;
	ZN_ASSERT(loc.decode_string_csd(sv, loc2));
	ZN_ASSERT(loc == loc2);
}

void test_voxel_stream_sqlite_key_string_csd_encoding() {
	test_voxel_stream_sqlite_key_string_csd_encoding(Vector3i(0, 0, 0), 0, "0,0,0,0");
	test_voxel_stream_sqlite_key_string_csd_encoding(Vector3i(1, 0, 0), 1, "1,0,0,1");
	test_voxel_stream_sqlite_key_string_csd_encoding(Vector3i(-1, 4, -1), 2, "-1,4,-1,2");
	test_voxel_stream_sqlite_key_string_csd_encoding(Vector3i(6, -9, 21), 5, "6,-9,21,5");
	test_voxel_stream_sqlite_key_string_csd_encoding(Vector3i(123, -456, 789), 20, "123,-456,789,20");
}

void test_voxel_stream_sqlite_key_blob80_encoding(Vector3i position, uint8_t lod_index) {
	using namespace sqlite;

	FixedArray<uint8_t, BLOB80_LENGTH> buffer;
	const BlockLocation loc{ position, lod_index };
	loc.encode_blob80(to_span(buffer));
	const BlockLocation loc2 = BlockLocation::decode_blob80(to_span(buffer));
	ZN_ASSERT(loc == loc2);
}

void test_voxel_stream_sqlite_key_blob80_encoding() {
	using namespace sqlite;

	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(0, 0, 0), 0);
	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(1, 0, 0), 1);
	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(-1, 4, -1), 2);
	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(6, -9, 21), 5);
	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(123, -456, 789), 20);

	const BlockLocation::CoordinateFormat format = BlockLocation::FORMAT_BLOB80_X25_Y25_Z25_L5;
	const Box3i limits = BlockLocation::get_coordinate_range(format);
	const uint8_t max_lod_index = BlockLocation::get_lod_count(format) - 1;
	const Vector3i min_pos = limits.position;
	const Vector3i max_pos = limits.position + limits.size - Vector3i(1, 1, 1);
	test_voxel_stream_sqlite_key_blob80_encoding(min_pos, max_lod_index);
	test_voxel_stream_sqlite_key_blob80_encoding(max_pos, max_lod_index);
	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(min_pos.x, max_pos.y, min_pos.z), max_lod_index);
	test_voxel_stream_sqlite_key_blob80_encoding(Vector3i(max_pos.x, min_pos.y, max_pos.z), max_lod_index);
}

// When COMMIT fails (typically with SQLITE_BUSY, if another connection on the same file holds the write lock),
// SQLite does not roll the transaction back: the connection is left inside it. Every later BEGIN on that connection
// then fails with "cannot start a transaction within a transaction". Since connections are pooled and reused, such a
// connection would keep failing for the rest of the session. This checks it can be brought back to a usable state.
void test_voxel_stream_sqlite_transaction_recovery() {
	using namespace sqlite;

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());

	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const StdString database_path_str = zylann::godot::to_std_string(database_path);

	Connection con;
	ZN_TEST_ASSERT(con.open(database_path_str.c_str(), BlockLocation::FORMAT_STRING_CSD));

	// Rolling back with no transaction active is a no-op, not an error.
	ZN_TEST_ASSERT(con.rollback_transaction());

	ZN_TEST_ASSERT(con.begin_transaction());

	// Reproduces the state a failed COMMIT leaves behind: still inside a transaction, so this must fail.
	// Note this legitimately prints "cannot start a transaction within a transaction" while the test passes;
	// it is the very error being reproduced here.
	ZN_TEST_ASSERT(con.begin_transaction() == false);

	ZN_TEST_ASSERT(con.rollback_transaction());

	// The connection has to be usable again. This also covers `sqlite3_reset` returning the error code of the
	// previous evaluation of a statement, which would otherwise make this first BEGIN fail once more.
	ZN_TEST_ASSERT(con.begin_transaction());
	ZN_TEST_ASSERT(con.end_transaction());
}

namespace {

void save_test_block(VoxelStreamSQLite &stream, const Vector3i position, const int value) {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb.create(Vector3iUtil::create(16));
	vb.fill(value, 0);
	// Like the terrain does: not all streams report a result, so it is a success unless they tell otherwise
	VoxelStream::VoxelQueryData q{ vb, position, 0, VoxelStream::RESULT_BLOCK_FOUND };
	stream.save_voxel_block(q);
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
}

// Returns -1 if the block is not found
int load_test_block(VoxelStreamSQLite &stream, const Vector3i position) {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	VoxelStream::VoxelQueryData q{ vb, position, 0, VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	if (q.result == VoxelStream::RESULT_BLOCK_NOT_FOUND) {
		return -1;
	}
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
	return vb.get_voxel(Vector3i(1, 2, 3), 0);
}

Ref<VoxelStreamSQLite> open_test_stream(const String &database_path) {
	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();
	stream->set_database_path(database_path);
	return stream;
}

void execute_sql(const String &database_path, const char *sql) {
	const StdString path = zylann::godot::to_std_string(database_path);
	sqlite3 *db = nullptr;
	ZN_TEST_ASSERT(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
	ZN_TEST_ASSERT(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
	sqlite3_close(db);
}

enum LockType {
	// The first write of the flush fails
	LOCK_TYPE_WRITE,
	// Writes of the flush succeed, but its commit fails
	LOCK_TYPE_READ
};

// Holds a lock on the database with another connection, until `rollback_transaction` is called on it
void lock_database(sqlite::Connection &con, const String &database_path, const LockType lock_type) {
	using namespace sqlite;
	const StdString path = zylann::godot::to_std_string(database_path);
	ZN_TEST_ASSERT(con.open(path.c_str(), BlockLocation::FORMAT_STRING_CSD));
	ZN_TEST_ASSERT(con.begin_transaction());
	const BlockLocation loc{ Vector3i(1000, 0, 0), 0 };
	if (lock_type == LOCK_TYPE_WRITE) {
		const uint8_t data[1] = { 42 };
		ZN_TEST_ASSERT(con.save_block(loc, Span<const uint8_t>(data, 1), Connection::VOXELS));
	} else {
		StdVector<uint8_t> data;
		ZN_TEST_ASSERT(con.load_block(loc, data, Connection::VOXELS) == VoxelStream::RESULT_BLOCK_NOT_FOUND);
	}
}

void test_voxel_stream_sqlite_flush_failure(const LockType lock_type) {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	// Enough to also cause an automatic flush
	const int block_count = VoxelStreamSQLite::CACHE_SIZE + 6;
	const Vector3i edited_position(3, 0, 0);
	const int edited_value = 200;

	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);

		sqlite::Connection other_connection;
		lock_database(other_connection, database_path, lock_type);

		for (int i = 0; i < block_count; ++i) {
			save_test_block(**stream, Vector3i(i, 0, 0), i + 1);
		}
		ZN_TEST_ASSERT(stream->flush_cache() == false);

		// Nothing is lost
		for (int i = 0; i < block_count; ++i) {
			ZN_TEST_ASSERT(load_test_block(**stream, Vector3i(i, 0, 0)) == i + 1);
		}

		save_test_block(**stream, edited_position, edited_value);
		ZN_TEST_ASSERT(load_test_block(**stream, edited_position) == edited_value);

		ZN_TEST_ASSERT(other_connection.rollback_transaction());
		ZN_TEST_ASSERT(stream->flush_cache());

		// Check the database while the first stream still exists, so its destructor can't be what wrote the blocks
		Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
		for (int i = 0; i < block_count; ++i) {
			const Vector3i position(i, 0, 0);
			const int expected_value = position == edited_position ? edited_value : i + 1;
			ZN_TEST_ASSERT(load_test_block(**stream2, position) == expected_value);
		}
	}
}

// `action` is what SQLite does when the block fails: "ABORT" only undoes the block, "ROLLBACK" undoes the transaction
void test_voxel_stream_sqlite_flush_block_failure(const char *action, const bool other_blocks_written) {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	const int block_count = 8;
	const int failing_block_index = 3;

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	for (int i = 0; i < block_count; ++i) {
		save_test_block(**stream, Vector3i(i, 0, 0), i + 1);
	}

	const StdString sql =
			format("CREATE TRIGGER test_trigger BEFORE INSERT ON blocks WHEN NEW.loc = '{},0,0,0' "
				   "BEGIN SELECT RAISE({}, 'test_block_failure'); END",
				   failing_block_index,
				   action);
	execute_sql(database_path, sql.c_str());

	ZN_TEST_ASSERT(stream->flush_cache() == false);
	{
		Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
		for (int i = 0; i < block_count; ++i) {
			const bool expected = other_blocks_written && i != failing_block_index;
			ZN_TEST_ASSERT(load_test_block(**stream2, Vector3i(i, 0, 0)) == (expected ? i + 1 : -1));
		}
	}
	for (int i = 0; i < block_count; ++i) {
		ZN_TEST_ASSERT(load_test_block(**stream, Vector3i(i, 0, 0)) == i + 1);
	}

	execute_sql(database_path, "DROP TRIGGER test_trigger");

	ZN_TEST_ASSERT(stream->flush_cache());
	{
		Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
		for (int i = 0; i < block_count; ++i) {
			ZN_TEST_ASSERT(load_test_block(**stream2, Vector3i(i, 0, 0)) == i + 1);
		}
	}
}

} // namespace

// Blocks must stay available when the cache can't be written to the database, and the next flush must write them.
void test_voxel_stream_sqlite_flush_failure() {
	test_voxel_stream_sqlite_flush_failure(LOCK_TYPE_WRITE);
	test_voxel_stream_sqlite_flush_failure(LOCK_TYPE_READ);
}

// Loading all blocks must not miss blocks that are not written to the database yet
void test_voxel_stream_sqlite_load_all_cached_blocks() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamSQLite> stream = open_test_stream(test_dir.get_path().path_join("database.sqlite"));

	const Vector3i edited_position(1, 0, 0);
	const Vector3i new_position(2, 0, 0);
	save_test_block(**stream, edited_position, 1);
	ZN_TEST_ASSERT(stream->flush_cache());
	save_test_block(**stream, edited_position, 2);
	save_test_block(**stream, new_position, 3);

	VoxelStream::FullLoadingResult result;
	stream->load_all_blocks(result);
	ZN_TEST_ASSERT(result.blocks.size() == 2);
	for (const VoxelStream::FullLoadingResult::Block &block : result.blocks) {
		ZN_TEST_ASSERT(block.position == edited_position || block.position == new_position);
		ZN_TEST_ASSERT(block.voxels != nullptr);
		ZN_TEST_ASSERT(block.voxels->get_voxel(Vector3i(1, 2, 3), 0) == (block.position == edited_position ? 2 : 3));
	}
}

namespace {

int query_int(const String &database_path, const char *sql) {
	const StdString path = zylann::godot::to_std_string(database_path);
	sqlite3 *db = nullptr;
	ZN_TEST_ASSERT(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
	sqlite3_stmt *statement = nullptr;
	ZN_TEST_ASSERT(sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) == SQLITE_OK);
	ZN_TEST_ASSERT(sqlite3_step(statement) == SQLITE_ROW);
	const int value = sqlite3_column_int(statement, 0);
	sqlite3_finalize(statement);
	sqlite3_close(db);
	return value;
}

// Returns -1 if the block is not in the result, or has no voxels
int get_loaded_value(const VoxelStream::FullLoadingResult &result, const Vector3i position) {
	int value = -1;
	unsigned int count = 0;
	for (const VoxelStream::FullLoadingResult::Block &block : result.blocks) {
		if (block.position == position && block.lod == 0) {
			++count;
			if (block.voxels != nullptr) {
				value = block.voxels->get_voxel(Vector3i(1, 2, 3), 0);
			}
		}
	}
	ZN_TEST_ASSERT(count <= 1);
	return value;
}

} // namespace

// If writing fails, cached blocks are still newer than those of the database
void test_voxel_stream_sqlite_load_all_while_write_locked() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);

	const Vector3i saved_position(1, 0, 0);
	const Vector3i edited_position(2, 0, 0);
	const Vector3i new_position(3, 0, 0);
	save_test_block(**stream, saved_position, 1);
	save_test_block(**stream, edited_position, 2);
	ZN_TEST_ASSERT(stream->flush_cache());

	{
		sqlite::Connection other_connection;
		lock_database(other_connection, database_path, LOCK_TYPE_WRITE);
		save_test_block(**stream, edited_position, 20);
		save_test_block(**stream, new_position, 30);

		// The second time to check that nothing was taken out of the cache
		for (int i = 0; i < 2; ++i) {
			VoxelStream::FullLoadingResult result;
			stream->load_all_blocks(result);
			ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
			ZN_TEST_ASSERT(result.blocks.size() == 3);
			ZN_TEST_ASSERT(get_loaded_value(result, saved_position) == 1);
			ZN_TEST_ASSERT(get_loaded_value(result, edited_position) == 20);
			ZN_TEST_ASSERT(get_loaded_value(result, new_position) == 30);
		}
		ZN_TEST_ASSERT(other_connection.rollback_transaction());
	}

	ZN_TEST_ASSERT(stream->flush_cache());
	Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
	ZN_TEST_ASSERT(load_test_block(**stream2, edited_position) == 20);
	ZN_TEST_ASSERT(load_test_block(**stream2, new_position) == 30);
}

// If reading fails, the result must tell it, and the next time works
void test_voxel_stream_sqlite_load_all_while_read_locked() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const Vector3i saved_position(1, 0, 0);
	const Vector3i cached_position(2, 0, 0);

	// With a connection that is already open, and with one that has to be opened
	for (int with_connection = 0; with_connection < 2; ++with_connection) {
		{
			Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
			save_test_block(**stream, saved_position, 1);
		}
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		if (with_connection == 1) {
			save_test_block(**stream, cached_position, 2);
		}
		{
			SQLiteExclusiveLock lock(database_path);
			VoxelStream::FullLoadingResult result;
			stream->load_all_blocks(result);
			ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_ERROR);
			ZN_TEST_ASSERT(result.blocks.size() == 0);
		}
		VoxelStream::FullLoadingResult result;
		stream->load_all_blocks(result);
		ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
		ZN_TEST_ASSERT(get_loaded_value(result, saved_position) == 1);
		ZN_TEST_ASSERT(get_loaded_value(result, cached_position) == (with_connection == 1 ? 2 : -1));
	}
}

// Whenever reading fails, there must be no incomplete result, and the next time works
void test_voxel_stream_sqlite_load_all_with_failed_read() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const unsigned int block_count = 12;

	SQLiteFileSimulator files;
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		// Not compressed, so SQLite can't read them all at once
		stream->set_compression_mode(godot::VoxelBlockSerializer::COMPRESSION_NONE);
		for (unsigned int i = 0; i < block_count; ++i) {
			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			vb.create(Vector3iUtil::create(16));
			// Otherwise the channel would be stored as a single value
			vb.set_voxel(1, Vector3i(0, 0, 0), 0);
			VoxelStream::VoxelQueryData q{ vb, Vector3i(i, 0, 0), 0, VoxelStream::RESULT_ERROR };
			stream->save_voxel_block(q);
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
		}
	}

	bool all_reads_failed_once = false;
	unsigned int error_count = 0;
	for (int read_index = 0; !all_reads_failed_once; ++read_index) {
		ZN_TEST_ASSERT(read_index < 1000);
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		{
			VoxelStream::FullLoadingResult result;
			files.fail_read_after(read_index);
			stream->load_all_blocks(result);
			all_reads_failed_once = !files.stop_failing_reads();
			if (result.result == VoxelStream::RESULT_ERROR) {
				ZN_TEST_ASSERT(!all_reads_failed_once);
				ZN_TEST_ASSERT(result.blocks.size() == 0);
				++error_count;
			} else {
				// SQLite can do without some reads
				ZN_TEST_ASSERT(result.blocks.size() == block_count);
			}
		}
		VoxelStream::FullLoadingResult result;
		stream->load_all_blocks(result);
		ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
		ZN_TEST_ASSERT(result.blocks.size() == block_count);
		// The connection is not left in a transaction, which would keep others from writing
		execute_sql(database_path, "UPDATE meta SET version = version");
	}
	// At least one for each block
	ZN_TEST_ASSERT(error_count >= block_count);
}

// Without a path there is nothing to load, which is not an error: the terrain uses its generator
void test_voxel_stream_sqlite_load_all_without_path() {
	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();
	VoxelStream::FullLoadingResult result;
	stream->load_all_blocks(result);
	ZN_TEST_ASSERT(result.result != VoxelStream::RESULT_ERROR);
	ZN_TEST_ASSERT(result.blocks.size() == 0);
}

// Blocks move from the cache to the database while others are being loaded. None may be missing or older than what was
// saved before.
void test_voxel_stream_sqlite_load_all_while_flushing() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamSQLite> stream = open_test_stream(test_dir.get_path().path_join("database.sqlite"));

	const Vector3i position(1, 0, 0);
	save_test_block(**stream, position, 1);
	std::atomic_int saved_value = { 1 };
	std::atomic_bool stop = { false };

	std::thread thread([&stream, &saved_value, &stop, position]() {
		for (int value = 2; !stop && value < 60000; ++value) {
			save_test_block(**stream, position, value);
			saved_value = value;
			// Can fail if the database is being read for too long. The block stays in the cache then.
			stream->flush_cache();
		}
	});

	for (int i = 0; i < 300; ++i) {
		const int oldest_value = saved_value;
		VoxelStream::FullLoadingResult result;
		stream->load_all_blocks(result);
		ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
		ZN_TEST_ASSERT(get_loaded_value(result, position) >= oldest_value);
	}
	stop = true;
	thread.join();
}

namespace {

// Saves and flushes blocks with another thread, in the middle of something the stream does with the database
class ConcurrentFlush {
public:
	ConcurrentFlush(Ref<VoxelStreamSQLite> stream, const Vector3i position1, const Vector3i position2) :
			_stream(stream), _position1(position1), _position2(position2) {}

	~ConcurrentFlush() {
		if (_thread.joinable()) {
			_thread.join();
		}
	}

	// To be called by `SQLiteFileSimulator`
	static void start(void *data) {
		ConcurrentFlush &self = *static_cast<ConcurrentFlush *>(data);
		self._thread = std::thread([&self]() {
			save_test_block(**self._stream, self._position1, 3);
			save_test_block(**self._stream, self._position2, 3);
			self._saved = true;
			self._stream->flush_cache();
			self._flushed = true;
		});
		while (!self._saved) {
			std::this_thread::yield();
		}
		// If the stream keeps flushes out at this moment, that thread waits for the current one. This limit can't make
		// the test fail. If it is too short, the test may only miss a mistake.
		for (int i = 0; i < 300 && !self._flushed; ++i) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}

private:
	Ref<VoxelStreamSQLite> _stream;
	const Vector3i _position1;
	const Vector3i _position2;
	std::atomic_bool _saved = { false };
	std::atomic_bool _flushed = { false };
	std::thread _thread;
};

// Returns how many times a flush was made during a full load, each time at a later moment
int test_voxel_stream_sqlite_load_all_with_flush(const bool while_reading) {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const Vector3i stored_position(1, 0, 0);
	const Vector3i cached_position(2, 0, 0);
	const Vector3i new_position(3, 0, 0);

	SQLiteFileSimulator files;
	for (int read_index = 0;; ++read_index) {
		ZN_TEST_ASSERT(read_index < 1000);
		const String database_path =
				test_dir.get_path().path_join(String("database{0}.sqlite").format(varray(read_index)));
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		if (while_reading) {
			// Users can choose this, it is stored in the file. With the default journal, nobody can write while the
			// database is being read.
			ZN_TEST_ASSERT(stream->flush_cache());
			execute_sql(database_path, "PRAGMA journal_mode = WAL");
		}
		save_test_block(**stream, stored_position, 1);
		save_test_block(**stream, cached_position, 1);
		ZN_TEST_ASSERT(stream->flush_cache());
		save_test_block(**stream, cached_position, 2);
		save_test_block(**stream, new_position, 2);
		// Another connection writes, so that of the stream has to read everything again
		execute_sql(database_path, "UPDATE meta SET version = version");

		VoxelStream::FullLoadingResult result;
		bool interrupted;
		{
			ConcurrentFlush concurrent_flush(stream, stored_position, cached_position);
			if (while_reading) {
				files.call_before_page_read(read_index, ConcurrentFlush::start, &concurrent_flush);
			} else {
				files.call_before_read(read_index, ConcurrentFlush::start, &concurrent_flush);
			}
			stream->load_all_blocks(result);
			interrupted = files.stop_callback();
		}
		ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
		ZN_TEST_ASSERT(result.blocks.size() == 3);
		ZN_TEST_ASSERT(get_loaded_value(result, new_position) == 2);
		if (!interrupted) {
			ZN_TEST_ASSERT(get_loaded_value(result, stored_position) == 1);
			ZN_TEST_ASSERT(get_loaded_value(result, cached_position) == 2);
			return read_index;
		}
		if (while_reading) {
			// Blocks may be those from before or after the flush
			ZN_TEST_ASSERT(get_loaded_value(result, stored_position) >= 1);
			ZN_TEST_ASSERT(get_loaded_value(result, cached_position) >= 2);
		} else {
			// They were saved before the database was read
			ZN_TEST_ASSERT(get_loaded_value(result, stored_position) == 3);
			ZN_TEST_ASSERT(get_loaded_value(result, cached_position) == 3);
		}
	}
}

} // namespace

// Blocks are saved again and flushed right before a full load starts reading the database. The versions from before
// must not be used.
void test_voxel_stream_sqlite_load_all_with_flush_before_reading() {
	ZN_TEST_ASSERT(test_voxel_stream_sqlite_load_all_with_flush(false) > 0);
}

// Blocks move from the cache to the database after a full load started reading, so it doesn't see them there
void test_voxel_stream_sqlite_load_all_with_flush_while_reading() {
	ZN_TEST_ASSERT(test_voxel_stream_sqlite_load_all_with_flush(true) > 0);
}

// SQLite doesn't end the transaction by itself after this error. It must not stay open, otherwise others could not
// write.
void test_voxel_stream_sqlite_load_all_with_damaged_page() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		save_test_block(**stream, Vector3i(1, 0, 0), 1);
		save_test_block(**stream, Vector3i(2, 0, 0), 2);
	}
	// Large enough to need more pages, which come last in the file
	execute_sql(database_path, "UPDATE blocks SET vb = zeroblob(20000) WHERE loc = (SELECT MAX(loc) FROM blocks)");
	const int page_size = query_int(database_path, "PRAGMA page_size");
	const int page_count = query_int(database_path, "PRAGMA page_count");
	{
		// Each of these pages starts with the number of the next one
		Ref<FileAccess> f = FileAccess::open(database_path, FileAccess::READ_WRITE);
		ZN_TEST_ASSERT(f.is_valid());
		for (int page_index = page_count - 3; page_index < page_count; ++page_index) {
			f->seek(static_cast<uint64_t>(page_index) * page_size);
			f->store_32(0xffffffff);
		}
	}

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	for (int i = 0; i < 2; ++i) {
		VoxelStream::FullLoadingResult result;
		stream->load_all_blocks(result);
		ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_ERROR);
		ZN_TEST_ASSERT(result.blocks.size() == 0);
		execute_sql(database_path, "UPDATE meta SET version = version");
	}
}

// Whenever a lock fails while a database is being opened, the stream must tell that it could not read, and must not
// treat the database like a new one.
void test_voxel_stream_sqlite_failed_lock_while_opening() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const Vector3i position(1, 0, 0);

	SQLiteFileSimulator files;
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		// Not the format that streams use for new databases
		stream->set_preferred_coordinate_format(VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7);
		save_test_block(**stream, position, 7);
	}

	for (int with_key_cache = 0; with_key_cache < 2; ++with_key_cache) {
		bool all_locks_failed_once = false;
		for (int lock_index = 0; !all_locks_failed_once; ++lock_index) {
			ZN_TEST_ASSERT(lock_index < 100);
			Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
			stream->set_key_cache_enabled(with_key_cache == 1);

			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			VoxelStream::VoxelQueryData q{ vb, position, 0, VoxelStream::RESULT_BLOCK_NOT_FOUND };
			files.fail_lock_after(lock_index);
			stream->load_voxel_block(q);
			all_locks_failed_once = !files.stop_failing_locks();

			ZN_TEST_ASSERT(
					q.result == (all_locks_failed_once ? VoxelStream::RESULT_BLOCK_FOUND : VoxelStream::RESULT_ERROR)
			);
			ZN_TEST_ASSERT(load_test_block(**stream, position) == 7);
			ZN_TEST_ASSERT(
					stream->get_current_coordinate_format() == VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7
			);
			ZN_TEST_ASSERT(query_int(database_path, "SELECT COUNT(*) FROM meta") == 1);
		}
	}
}

// Same with a database that does not exist yet. If it can't be set up, nothing can be saved into it.
void test_voxel_stream_sqlite_failed_lock_while_creating() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const Vector3i position(1, 0, 0);

	SQLiteFileSimulator files;
	bool all_locks_failed_once = false;
	for (int lock_index = 0; !all_locks_failed_once; ++lock_index) {
		ZN_TEST_ASSERT(lock_index < 100);
		const String database_path =
				test_dir.get_path().path_join(String("database{0}.sqlite").format(varray(lock_index)));
		{
			sqlite::Connection con;
			const StdString path = zylann::godot::to_std_string(database_path);
			files.fail_lock_after(lock_index);
			const bool opened = con.open(path.c_str(), sqlite::BlockLocation::FORMAT_STRING_CSD);
			all_locks_failed_once = !files.stop_failing_locks();
			ZN_TEST_ASSERT(opened == all_locks_failed_once);
		}
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		save_test_block(**stream, position, 7);
		ZN_TEST_ASSERT(stream->flush_cache());
		ZN_TEST_ASSERT(query_int(database_path, "SELECT COUNT(*) FROM meta") == 1);
		Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
		ZN_TEST_ASSERT(load_test_block(**stream2, position) == 7);
	}
}

// Another connection can set up the same new database at any moment. It must be done only once, and both must use the
// same format.
void test_voxel_stream_sqlite_create_with_several_connections() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const Vector3i position1(1, 0, 0);
	const Vector3i position2(2, 0, 0);

	struct OtherConnection {
		String database_path;

		static void create_database(void *data) {
			Ref<VoxelStreamSQLite> stream = open_test_stream(static_cast<OtherConnection *>(data)->database_path);
			stream->set_preferred_coordinate_format(VoxelStreamSQLite::COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7);
			save_test_block(**stream, Vector3i(1, 0, 0), 1);
			ZN_TEST_ASSERT(stream->flush_cache());
		}
	};

	SQLiteFileSimulator files;
	bool all_reads_interrupted_once = false;
	for (int read_index = 0; !all_reads_interrupted_once; ++read_index) {
		ZN_TEST_ASSERT(read_index < 100);
		OtherConnection other_connection;
		other_connection.database_path =
				test_dir.get_path().path_join(String("database{0}.sqlite").format(varray(read_index)));
		VoxelStreamSQLite::CoordinateFormat format;
		{
			Ref<VoxelStreamSQLite> stream = open_test_stream(other_connection.database_path);
			files.call_before_read(read_index, OtherConnection::create_database, &other_connection);
			format = stream->get_current_coordinate_format();
			all_reads_interrupted_once = !files.stop_callback();
			if (all_reads_interrupted_once) {
				ZN_TEST_ASSERT(format == stream->get_preferred_coordinate_format());
				break;
			}
			save_test_block(**stream, position2, 2);
			ZN_TEST_ASSERT(stream->flush_cache());
		}
		ZN_TEST_ASSERT(query_int(other_connection.database_path, "SELECT COUNT(*) FROM meta") == 1);
		Ref<VoxelStreamSQLite> stream = open_test_stream(other_connection.database_path);
		ZN_TEST_ASSERT(stream->get_current_coordinate_format() == format);
		ZN_TEST_ASSERT(load_test_block(**stream, position1) == 1);
		ZN_TEST_ASSERT(load_test_block(**stream, position2) == 2);
	}
}

// Databases that were set up twice because of the errors above can still be read, if both formats are the same.
// Otherwise blocks could have been saved with either of them.
void test_voxel_stream_sqlite_several_meta_rows() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const Vector3i saved_position(1, 0, 0);
	const Vector3i new_position(2, 0, 0);

	const String database_path = test_dir.get_path().path_join("database.sqlite");
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		save_test_block(**stream, saved_position, 1);
	}
	execute_sql(database_path, "INSERT INTO meta SELECT * FROM meta");
	execute_sql(database_path, "INSERT INTO meta SELECT * FROM meta");
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		ZN_TEST_ASSERT(load_test_block(**stream, saved_position) == 1);
		save_test_block(**stream, new_position, 2);
		ZN_TEST_ASSERT(stream->flush_cache());
	}
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		ZN_TEST_ASSERT(load_test_block(**stream, saved_position) == 1);
		ZN_TEST_ASSERT(load_test_block(**stream, new_position) == 2);
	}
	ZN_TEST_ASSERT(query_int(database_path, "SELECT COUNT(*) FROM meta") == 4);

	const char *changes[] = {
		"UPDATE meta SET coordinate_format = coordinate_format + 1 WHERE rowid = 4",
		"UPDATE meta SET coordinate_format = coordinate_format + 1",
		"UPDATE meta SET block_size_po2 = block_size_po2 + 1 WHERE rowid = 2",
	};
	const bool same_formats[] = { false, true, false };
	for (unsigned int i = 0; i < 3; ++i) {
		execute_sql(database_path, changes[i]);
		sqlite::Connection con;
		const StdString path = zylann::godot::to_std_string(database_path);
		ZN_TEST_ASSERT(con.open(path.c_str(), sqlite::BlockLocation::FORMAT_STRING_CSD) == same_formats[i]);
		con.close();
		if (i == 0) {
			execute_sql(database_path, "UPDATE meta SET coordinate_format = coordinate_format - 1 WHERE rowid = 4");
		}
	}
	ZN_TEST_ASSERT(query_int(database_path, "SELECT COUNT(*) FROM meta") == 4);
}

void test_voxel_stream_sqlite_flush_block_failure() {
	test_voxel_stream_sqlite_flush_block_failure("ABORT", true);
	test_voxel_stream_sqlite_flush_block_failure("ROLLBACK", false);
}

// Blocks that could not be written to a database must not be written into the next one.
void test_voxel_stream_sqlite_change_path_after_flush_failure() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path1 = test_dir.get_path().path_join("database1.sqlite");
	const String database_path2 = test_dir.get_path().path_join("database2.sqlite");

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path1);
	save_test_block(**stream, Vector3i(), 1);
	{
		sqlite::Connection other_connection;
		lock_database(other_connection, database_path1, LOCK_TYPE_WRITE);
		stream->set_database_path(database_path2);
	}
	ZN_TEST_ASSERT(load_test_block(**stream, Vector3i()) == -1);

	save_test_block(**stream, Vector3i(), 2);
	ZN_TEST_ASSERT(stream->flush_cache());
	Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path2);
	ZN_TEST_ASSERT(load_test_block(**stream2, Vector3i()) == 2);
}

void test_voxel_stream_sqlite_no_database_path() {
	Ref<VoxelStreamSQLite> stream;
	stream.instantiate();

	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb.create(Vector3iUtil::create(16));
	{
		VoxelStream::VoxelQueryData q{ vb, Vector3i(), 0, VoxelStream::RESULT_BLOCK_FOUND };
		stream->save_voxel_block(q);
		ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_ERROR);
	}
	{
		// Not an error: the terrain uses its generator
		VoxelStream::VoxelQueryData q{ vb, Vector3i(), 0, VoxelStream::RESULT_BLOCK_FOUND };
		stream->load_voxel_block(q);
		ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_NOT_FOUND);
	}
#ifdef VOXEL_ENABLE_INSTANCER
	{
		VoxelStream::InstancesQueryData q{
			make_unique_instance<InstanceBlockData>(), Vector3i(), 0, VoxelStream::RESULT_BLOCK_FOUND
		};
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
		ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_ERROR);
		// The caller can still do something with it
		ZN_TEST_ASSERT(q.data != nullptr);
	}
#endif
}

// A block saved again while the cache is being written elsewhere must not be removed.
void test_voxel_stream_cache_erase_blocks() {
	VoxelStreamCache cache;

	struct L {
		static void save(VoxelStreamCache &cache, const Vector3i position, const int value) {
			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			vb.create(Vector3iUtil::create(16));
			vb.fill(value, 0);
			ZN_TEST_ASSERT(cache.save_voxel_block(position, 0, vb));
		}
	};

	const Vector3i position1(1, 0, 0);
	const Vector3i position2(2, 0, 0);
	L::save(cache, position1, 1);
	L::save(cache, position2, 1);

	StdVector<VoxelStreamCache::BlockVersion> versions;
	cache.for_each_block([&versions](const VoxelStreamCache::Block &block) {
		versions.push_back({ block.position, static_cast<uint8_t>(block.lod), block.version });
		return true;
	});
	ZN_TEST_ASSERT(versions.size() == 2);

	L::save(cache, position2, 2);
	cache.erase_blocks(to_span_const(versions));

	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(!cache.load_voxel_block(position1, 0, vb));
	ZN_TEST_ASSERT(cache.load_voxel_block(position2, 0, vb));
	ZN_TEST_ASSERT(vb.get_voxel(Vector3i(), 0) == 2);
	ZN_TEST_ASSERT(cache.get_indicative_block_count() == 1);

	// Versions are not used again when a block is removed and comes back
	cache.clear();
	ZN_TEST_ASSERT(cache.get_indicative_block_count() == 0);
	L::save(cache, position1, 3);
	cache.erase_blocks(to_span_const(versions));
	ZN_TEST_ASSERT(cache.load_voxel_block(position1, 0, vb));
}

#ifdef VOXEL_ENABLE_INSTANCER

namespace {

void save_test_instances(VoxelStreamSQLite &stream, const Vector3i position, UniquePtr<InstanceBlockData> data) {
	VoxelStream::InstancesQueryData q{ std::move(data), position, 0, VoxelStream::RESULT_ERROR };
	stream.save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
}

UniquePtr<InstanceBlockData> make_test_instances(const unsigned int count) {
	UniquePtr<InstanceBlockData> data = make_unique_instance<InstanceBlockData>();
	data->position_range = 16.f;
	if (count > 0) {
		InstanceBlockData::LayerData layer;
		layer.id = 1;
		layer.scale_min = 0.5f;
		layer.scale_max = 2.f;
		layer.instances.resize(count);
		data->layers.push_back(std::move(layer));
	}
	return data;
}

// Returns -1 if instances are not found
int load_test_instance_count(VoxelStreamSQLite &stream, const Vector3i position) {
	VoxelStream::InstancesQueryData q{ nullptr, position, 0, VoxelStream::RESULT_ERROR };
	stream.load_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
	if (q.result == VoxelStream::RESULT_BLOCK_NOT_FOUND) {
		return -1;
	}
	ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(q.data != nullptr);
	int count = 0;
	for (const InstanceBlockData::LayerData &layer : q.data->layers) {
		count += layer.instances.size();
	}
	return count;
}

void test_voxel_stream_sqlite_instances_kept_when_saving_voxels(const bool instances_first, const bool load_between) {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	const Vector3i position(1, 2, 3);
	const int voxel_value = 7;
	const int instance_count = 5;

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);

	for (unsigned int step = 0; step < 2; ++step) {
		if ((step == 0) == instances_first) {
			save_test_instances(**stream, position, make_test_instances(instance_count));
		} else {
			save_test_block(**stream, position, voxel_value);
		}
		if (load_between) {
			// What was not saved yet is not found, and what was saved in the previous step comes from the database
			const bool both_saved = step == 1;
			ZN_TEST_ASSERT(
					load_test_instance_count(**stream, position) ==
					(both_saved || instances_first ? instance_count : -1)
			);
			ZN_TEST_ASSERT(load_test_block(**stream, position) == (both_saved || !instances_first ? voxel_value : -1));
		}
		ZN_TEST_ASSERT(stream->flush_cache());
	}

	Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
	ZN_TEST_ASSERT(load_test_instance_count(**stream2, position) == instance_count);
	ZN_TEST_ASSERT(load_test_block(**stream2, position) == voxel_value);
}

} // namespace

// Voxels and instances of a block can be saved separately. Saving one must not erase the other.
void test_voxel_stream_sqlite_instances_kept_when_saving_voxels() {
	test_voxel_stream_sqlite_instances_kept_when_saving_voxels(true, false);
	test_voxel_stream_sqlite_instances_kept_when_saving_voxels(true, true);
	test_voxel_stream_sqlite_instances_kept_when_saving_voxels(false, false);
	test_voxel_stream_sqlite_instances_kept_when_saving_voxels(false, true);
}

// Unlike instances that were not saved, empty or null ones must replace what is in the database.
void test_voxel_stream_sqlite_save_empty_instances() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	const Vector3i position1(1, 0, 0);
	const Vector3i position2(2, 0, 0);

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	save_test_instances(**stream, position1, make_test_instances(5));
	save_test_instances(**stream, position2, make_test_instances(5));
	ZN_TEST_ASSERT(stream->flush_cache());

	// All instances were removed
	save_test_instances(**stream, position1, make_test_instances(0));
	// Reverts to unmodified
	save_test_instances(**stream, position2, nullptr);
	ZN_TEST_ASSERT(stream->flush_cache());

	Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
	ZN_TEST_ASSERT(load_test_instance_count(**stream2, position1) == 0);
	ZN_TEST_ASSERT(load_test_instance_count(**stream2, position2) == -1);
}

// When a flush fails and only voxels or only instances are saved again, the next flush must write the newest of both.
void test_voxel_stream_sqlite_instances_after_flush_failure() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	const Vector3i position1(1, 0, 0);
	const Vector3i position2(2, 0, 0);

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	{
		sqlite::Connection other_connection;
		lock_database(other_connection, database_path, LOCK_TYPE_READ);
		for (const Vector3i position : { position1, position2 }) {
			save_test_block(**stream, position, 1);
			save_test_instances(**stream, position, make_test_instances(1));
		}
		ZN_TEST_ASSERT(stream->flush_cache() == false);
	}
	save_test_block(**stream, position1, 2);
	save_test_instances(**stream, position2, make_test_instances(2));
	ZN_TEST_ASSERT(stream->flush_cache());

	Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
	ZN_TEST_ASSERT(load_test_block(**stream2, position1) == 2);
	ZN_TEST_ASSERT(load_test_instance_count(**stream2, position1) == 1);
	ZN_TEST_ASSERT(load_test_block(**stream2, position2) == 1);
	ZN_TEST_ASSERT(load_test_instance_count(**stream2, position2) == 2);
}

// Instances that can't be decoded are reported as damaged, unless they could come from a newer version. Such a block
// can be saved again.
void test_voxel_stream_sqlite_damaged_instances() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	const Vector3i damaged_position(1, 0, 0);
	const Vector3i newer_position(2, 0, 0);
	const Vector3i valid_position(3, 0, 0);
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		save_test_instances(**stream, valid_position, make_test_instances(3));
		ZN_TEST_ASSERT(stream->flush_cache());
	}
	{
		using namespace sqlite;
		const StdString path = zylann::godot::to_std_string(database_path);
		Connection con;
		ZN_TEST_ASSERT(con.open(path.c_str(), BlockLocation::FORMAT_STRING_CSD));
		// LZ4 without anything after the header, and a compression that does not exist
		const uint8_t damaged_data[] = { 2, 10, 0, 0, 0 };
		const uint8_t newer_data[] = { 100, 1, 2, 3 };
		const BlockLocation damaged_location{ damaged_position, 0 };
		const BlockLocation newer_location{ newer_position, 0 };
		ZN_TEST_ASSERT(con.save_block(damaged_location, Span<const uint8_t>(damaged_data, 5), Connection::INSTANCES));
		ZN_TEST_ASSERT(con.save_block(newer_location, Span<const uint8_t>(newer_data, 4), Connection::INSTANCES));
	}

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	VoxelStream::InstancesQueryData queries[] = {
		{ nullptr, damaged_position, 0, VoxelStream::RESULT_BLOCK_FOUND },
		{ nullptr, newer_position, 0, VoxelStream::RESULT_BLOCK_FOUND },
		{ nullptr, valid_position, 0, VoxelStream::RESULT_ERROR },
	};
	stream->load_instance_blocks(Span<VoxelStream::InstancesQueryData>(queries, 3));
	ZN_TEST_ASSERT(queries[0].result == VoxelStream::RESULT_ERROR && queries[0].is_damaged);
	ZN_TEST_ASSERT(queries[0].data == nullptr);
	ZN_TEST_ASSERT(queries[1].result == VoxelStream::RESULT_ERROR && !queries[1].is_damaged);
	ZN_TEST_ASSERT(queries[1].data == nullptr);
	ZN_TEST_ASSERT(queries[2].result == VoxelStream::RESULT_BLOCK_FOUND && !queries[2].is_damaged);
	ZN_TEST_ASSERT(queries[2].data != nullptr);

	save_test_instances(**stream, damaged_position, make_test_instances(5));
	ZN_TEST_ASSERT(stream->flush_cache());
	Ref<VoxelStreamSQLite> stream2 = open_test_stream(database_path);
	ZN_TEST_ASSERT(load_test_instance_count(**stream2, damaged_position) == 5);
}

namespace {

// Returns -1 if the block is not in the result, or has no instances
int get_loaded_instance_count(const VoxelStream::FullLoadingResult &result, const Vector3i position) {
	for (const VoxelStream::FullLoadingResult::Block &block : result.blocks) {
		if (block.position == position && block.instances_data != nullptr) {
			int count = 0;
			for (const InstanceBlockData::LayerData &layer : block.instances_data->layers) {
				count += layer.instances.size();
			}
			return count;
		}
	}
	return -1;
}

} // namespace

// Same as `test_voxel_stream_sqlite_load_all_while_write_locked`. Voxels and instances of a block can be saved without
// the other.
void test_voxel_stream_sqlite_load_all_cached_instances() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);

	const Vector3i saved_position(1, 0, 0);
	const Vector3i edited_position(2, 0, 0);
	const Vector3i new_position(3, 0, 0);
	const Vector3i removed_position(4, 0, 0);
	const Vector3i only_removed_position(5, 0, 0);
	for (const Vector3i position : { saved_position, edited_position, removed_position }) {
		save_test_block(**stream, position, position.x);
		save_test_instances(**stream, position, make_test_instances(position.x));
	}
	save_test_instances(**stream, only_removed_position, make_test_instances(5));
	ZN_TEST_ASSERT(stream->flush_cache());

	sqlite::Connection other_connection;
	lock_database(other_connection, database_path, LOCK_TYPE_WRITE);
	// Of the first block only voxels are in the cache, of the others only instances
	save_test_block(**stream, saved_position, 10);
	save_test_instances(**stream, edited_position, make_test_instances(20));
	save_test_instances(**stream, new_position, make_test_instances(30));
	save_test_instances(**stream, removed_position, nullptr);
	save_test_instances(**stream, only_removed_position, nullptr);

	VoxelStream::FullLoadingResult result;
	stream->load_all_blocks(result);
	ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(result.blocks.size() == 4);
	ZN_TEST_ASSERT(get_loaded_value(result, saved_position) == 10);
	ZN_TEST_ASSERT(get_loaded_instance_count(result, saved_position) == 1);
	ZN_TEST_ASSERT(get_loaded_value(result, edited_position) == 2);
	ZN_TEST_ASSERT(get_loaded_instance_count(result, edited_position) == 20);
	ZN_TEST_ASSERT(get_loaded_value(result, new_position) == -1);
	ZN_TEST_ASSERT(get_loaded_instance_count(result, new_position) == 30);
	ZN_TEST_ASSERT(get_loaded_value(result, removed_position) == 4);
	ZN_TEST_ASSERT(get_loaded_instance_count(result, removed_position) == -1);

	ZN_TEST_ASSERT(other_connection.rollback_transaction());
}

// Instances that can't be read must not take the voxels of the block with them: the terrain would generate the block,
// and save it over the edited one.
void test_voxel_stream_sqlite_load_all_with_damaged_instances() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const Vector3i undecompressible_position(1, 0, 0);
	const Vector3i undecodable_position(2, 0, 0);
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		save_test_block(**stream, undecompressible_position, 1);
		save_test_block(**stream, undecodable_position, 2);
	}
	{
		using namespace sqlite;
		const StdString path = zylann::godot::to_std_string(database_path);
		Connection con;
		ZN_TEST_ASSERT(con.open(path.c_str(), BlockLocation::FORMAT_STRING_CSD));
		// LZ4 without anything after the header, and uncompressed data of a single byte
		const uint8_t data1[] = { 2, 10, 0, 0, 0 };
		const uint8_t data2[] = { 0, 1 };
		const BlockLocation location1{ undecompressible_position, 0 };
		const BlockLocation location2{ undecodable_position, 0 };
		ZN_TEST_ASSERT(con.save_block(location1, Span<const uint8_t>(data1, 5), Connection::INSTANCES));
		ZN_TEST_ASSERT(con.save_block(location2, Span<const uint8_t>(data2, 2), Connection::INSTANCES));
	}
	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	VoxelStream::FullLoadingResult result;
	stream->load_all_blocks(result);
	ZN_TEST_ASSERT(result.result == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(get_loaded_value(result, undecompressible_position) == 1);
	ZN_TEST_ASSERT(get_loaded_value(result, undecodable_position) == 2);
	ZN_TEST_ASSERT(get_loaded_instance_count(result, undecompressible_position) == -1);
	ZN_TEST_ASSERT(get_loaded_instance_count(result, undecodable_position) == -1);
}

// A database locked by another program is not damaged, and reading works as soon as it is unlocked
void test_voxel_stream_sqlite_locked_while_loading_instances() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");

	const Vector3i position(1, 0, 0);
	{
		Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
		save_test_instances(**stream, position, make_test_instances(3));
		ZN_TEST_ASSERT(stream->flush_cache());
	}

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	// Opens the connection, which is used again below
	ZN_TEST_ASSERT(load_test_instance_count(**stream, Vector3i()) == -1);

	const StdString path = zylann::godot::to_std_string(database_path);
	sqlite3 *other_db = nullptr;
	ZN_TEST_ASSERT(sqlite3_open(path.c_str(), &other_db) == SQLITE_OK);
	ZN_TEST_ASSERT(sqlite3_exec(other_db, "BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) == SQLITE_OK);

	// The first block waits until the timeout, others fail at once
	VoxelStream::InstancesQueryData queries[] = {
		{ nullptr, position, 0, VoxelStream::RESULT_BLOCK_FOUND },
		{ nullptr, Vector3i(2, 0, 0), 0, VoxelStream::RESULT_BLOCK_FOUND },
		{ nullptr, Vector3i(3, 0, 0), 0, VoxelStream::RESULT_BLOCK_FOUND },
	};
	stream->load_instance_blocks(Span<VoxelStream::InstancesQueryData>(queries, 3));
	for (const VoxelStream::InstancesQueryData &query : queries) {
		ZN_TEST_ASSERT(query.result == VoxelStream::RESULT_ERROR);
		ZN_TEST_ASSERT(!query.is_damaged);
		ZN_TEST_ASSERT(query.data == nullptr);
	}

	ZN_TEST_ASSERT(sqlite3_exec(other_db, "ROLLBACK", nullptr, nullptr, nullptr) == SQLITE_OK);
	sqlite3_close(other_db);

	ZN_TEST_ASSERT(load_test_instance_count(**stream, position) == 3);
}

// A block with more instances than the format can have fails to save, and the saved ones stay
void test_voxel_stream_sqlite_too_many_instances() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String database_path = test_dir.get_path().path_join("database.sqlite");
	const Vector3i position(1, 0, 0);

	Ref<VoxelStreamSQLite> stream = open_test_stream(database_path);
	save_test_instances(**stream, position, make_test_instances(3));
	ZN_TEST_ASSERT(stream->flush_cache());

	VoxelStream::InstancesQueryData query{ make_test_instances(65536), position, 0, VoxelStream::RESULT_BLOCK_FOUND };
	stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&query, 1));
	ZN_TEST_ASSERT(query.result == VoxelStream::RESULT_ERROR);
	// Nothing is left in the cache that would make this fail
	ZN_TEST_ASSERT(stream->flush_cache());
	ZN_TEST_ASSERT(load_test_instance_count(**stream, position) == 3);
}

#endif // VOXEL_ENABLE_INSTANCER

} // namespace zylann::voxel::tests
