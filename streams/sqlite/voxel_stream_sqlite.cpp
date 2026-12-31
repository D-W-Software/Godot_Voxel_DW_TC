#include "voxel_stream_sqlite.h"
#include "../../engine/voxel_engine.h"
#include "../../util/godot/classes/directory.h"
#include "../../util/godot/classes/project_settings.h"
#include "../../util/godot/core/string.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "../../util/string/std_string.h"
#include "../../util/tasks/async_dependency_tracker.h"
#include "../compressed_data.h"
#include "../voxel_save_completion_tracker.h"
#include "connection.h"
#include "copy_database_task.h"
#include "database_copy.h"

#ifdef ZN_GODOT
#include "../../util/godot/core/class_db.h"
#endif

#include <string_view>
#include <unordered_set>

namespace zylann::voxel {

using namespace sqlite;

namespace {
StdVector<uint8_t> &get_tls_temp_block_data() {
	thread_local StdVector<uint8_t> tls_temp_block_data;
	return tls_temp_block_data;
}
StdVector<uint8_t> &get_tls_temp_compressed_block_data() {
	thread_local StdVector<uint8_t> tls_temp_compressed_block_data;
	return tls_temp_compressed_block_data;
}

BlockLocation::CoordinateFormat to_internal_coordinate_format(VoxelStreamSQLite::CoordinateFormat format) {
	return static_cast<BlockLocation::CoordinateFormat>(format);
}

VoxelStreamSQLite::CoordinateFormat to_exposed_coordinate_format(BlockLocation::CoordinateFormat format) {
	return static_cast<VoxelStreamSQLite::CoordinateFormat>(format);
}

// Brings a connection back to a usable state after a transaction failed on it, and tells whether it may be reused.
// A failed COMMIT notably leaves the transaction open, and SQLite has no nested transactions, so without this every
// later `begin_transaction` on that connection would fail with "cannot start a transaction within a transaction".
bool recover_after_failed_transaction(sqlite::Connection &con) {
	if (con.rollback_transaction()) {
		ZN_PRINT_VERBOSE("VoxelStreamSQLite: recovered connection after a failed transaction");
		return true;
	}
	ZN_PRINT_ERROR("VoxelStreamSQLite: could not recover connection after a failed transaction, dropping it");
	return false;
}

bool validate_range(Vector3i pos, unsigned int lod_index, const Box3i coordinate_range, unsigned int lod_count) {
	if (!coordinate_range.contains(pos)) {
		ZN_PRINT_ERROR(format("Block position {} is outside of supported range {}", pos, coordinate_range));
		return false;
	}
	if (lod_index >= lod_count) {
		ZN_PRINT_ERROR(format("Block LOD {} is outside of supported range [0..{})", lod_index, lod_count));
		return false;
	}
	return true;
}

} // namespace

VoxelStreamSQLite::VoxelStreamSQLite() {}

VoxelStreamSQLite::~VoxelStreamSQLite() {
	ZN_PRINT_VERBOSE("~VoxelStreamSQLite");
	if (!_globalized_connection_path.empty() && _cache.get_indicative_block_count() > 0) {
		ZN_PRINT_VERBOSE("~VoxelStreamSQLite flushy flushy");
		if (!flush_cache()) {
			// Last chance to save that data: past this point it is lost.
			ZN_PRINT_ERROR("VoxelStreamSQLite: final flush failed in destructor, unsaved cached data was lost");
		}
		ZN_PRINT_VERBOSE("~VoxelStreamSQLite flushy done");
	}
	for (auto it = _connection_pool.begin(); it != _connection_pool.end(); ++it) {
		delete *it;
	}
	_connection_pool.clear();
	ZN_PRINT_VERBOSE("~VoxelStreamSQLite done");
}

void VoxelStreamSQLite::set_database_path(String path) {
	MutexLock lock(_connection_mutex);
	if (path == _user_specified_connection_path) {
		return;
	}
	// To support Godot shortcuts like `user://` and `res://` (though the latter won't work on exported builds)
	const StdString globalized_path =
			zylann::godot::to_std_string(ProjectSettings::get_singleton()->globalize_path(path));
	if (globalized_path == _globalized_connection_path) {
		// Same database, written differently
		_user_specified_connection_path = path;
		return;
	}
	if (!_globalized_connection_path.empty() && _cache.get_indicative_block_count() > 0) {
		// Save cached data before changing the path.
		// Not using get_connection() because it locks, we are already locked.
		sqlite::Connection con;
		// Note, the path could be invalid,
		// Since Godot helpfully sets the property for every character typed in the inspector.
		// So there can be lots of errors in the editor if you type it.
		if (con.open(_globalized_connection_path.data(), to_internal_coordinate_format(_preferred_coordinate_format))) {
			// The connection is local and destroyed right after, so there is nothing to recover if this fails.
			// Repeat because other threads can finish saving blocks into the cache during the flush.
			while (flush_cache_to_connection(&con) && _cache.get_indicative_block_count() > 0) {
			}
		}
		const unsigned int remaining_count = _cache.get_indicative_block_count();
		if (remaining_count > 0) {
			// These blocks belong to the previous database, they must not end up in the new one.
			ZN_PRINT_ERROR(format(
					"VoxelStreamSQLite: failed to save cached data to the previous database before changing the path, "
					"{} unsaved blocks were lost",
					remaining_count
			));
			_cache.clear();
		}
	}
	for (auto it = _connection_pool.begin(); it != _connection_pool.end(); ++it) {
		delete *it;
	}
	_block_keys_cache.clear();
	_connection_pool.clear();

	_user_specified_connection_path = path;
	_globalized_connection_path = globalized_path;

	// Don't actually open anything here. We'll do it only when necessary
}

String VoxelStreamSQLite::get_database_path() const {
	MutexLock lock(_connection_mutex);
	return _user_specified_connection_path;
}

void VoxelStreamSQLite::load_voxel_block(VoxelStream::VoxelQueryData &q) {
	load_voxel_blocks(Span<VoxelStream::VoxelQueryData>(&q, 1));
}

void VoxelStreamSQLite::save_voxel_block(VoxelStream::VoxelQueryData &q) {
	save_voxel_blocks(Span<VoxelStream::VoxelQueryData>(&q, 1));
}

static void set_result_codes(Span<VoxelStream::VoxelQueryData> p_blocks, VoxelStream::ResultCode code) {
	for (VoxelStream::VoxelQueryData &q : p_blocks) {
		q.result = code;
	}
}

#ifdef VOXEL_ENABLE_INSTANCER
static void set_result_codes(Span<VoxelStream::InstancesQueryData> p_blocks, VoxelStream::ResultCode code) {
	for (VoxelStream::InstancesQueryData &q : p_blocks) {
		q.result = code;
	}
}
#endif

// Only sets the given subset, leaving blocks already resolved from the cache untouched.
template <typename TBlockQueryData>
static void set_result_codes(
		Span<TBlockQueryData> p_blocks,
		const StdVector<unsigned int> &p_indices,
		const VoxelStream::ResultCode code
) {
	for (const unsigned int i : p_indices) {
		p_blocks[i].result = code;
	}
}

void VoxelStreamSQLite::load_voxel_blocks(Span<VoxelStream::VoxelQueryData> p_blocks) {
	ZN_PROFILE_SCOPE();

	// Getting connection first to allow the key cache to load if enabled.
	// This should be quick after the first call because the connection is cached.
	const ConnectionResult con_res = get_connection();

	switch (con_res.code) {
		case ConnectionResult::SUCCESS:
			break;
		case ConnectionResult::NOT_CONFIGURED:
			set_result_codes(p_blocks, VoxelStream::RESULT_BLOCK_NOT_FOUND);
			return;
		default:
			// Blocks that could not be written to the database yet are still available
			for (VoxelStream::VoxelQueryData &q : p_blocks) {
				const bool cached = _cache.load_voxel_block(q.position_in_blocks, q.lod_index, q.voxel_buffer);
				q.result = cached ? RESULT_BLOCK_FOUND : RESULT_ERROR;
			}
			return;
	}

	sqlite::Connection *con = con_res.connection;

	ScopeRecycle con_scope(this, con);

	// Check the cache first
	StdVector<unsigned int> blocks_to_load;
	for (unsigned int i = 0; i < p_blocks.size(); ++i) {
		VoxelStream::VoxelQueryData &q = p_blocks[i];
		const Vector3i pos = q.position_in_blocks;

		if (_block_keys_cache_enabled && !_block_keys_cache.contains(pos, q.lod_index)) {
			q.result = RESULT_BLOCK_NOT_FOUND;
			continue;
		}

		if (_cache.load_voxel_block(pos, q.lod_index, q.voxel_buffer)) {
			q.result = RESULT_BLOCK_FOUND;

		} else {
			blocks_to_load.push_back(i);
		}
	}

	if (blocks_to_load.size() == 0) {
		// Everything was cached, no need to query the database
		return;
	}

	if (con->begin_transaction() == false) {
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to begin transaction, blocks were not loaded");
		set_result_codes(p_blocks, blocks_to_load, RESULT_ERROR);
		con_scope.broken = !recover_after_failed_transaction(*con);
		return;
	}

	for (unsigned int i = 0; i < blocks_to_load.size(); ++i) {
		const unsigned int ri = blocks_to_load[i];
		VoxelStream::VoxelQueryData &q = p_blocks[ri];

		BlockLocation loc;
		loc.position = q.position_in_blocks;
		loc.lod = q.lod_index;

		StdVector<uint8_t> &temp_block_data = get_tls_temp_block_data();

		ResultCode res = con->load_block(loc, temp_block_data, sqlite::Connection::VOXELS);

		if (res == RESULT_BLOCK_FOUND) {
			// TODO Not sure if we should actually expect non-null. There can be legit not found blocks.
			if (!BlockSerializer::decompress_and_deserialize(to_span_const(temp_block_data), q.voxel_buffer)) {
				ZN_PRINT_ERROR(format("Failed to deserialize voxel block at {} lod {}", loc.position, loc.lod));
				res = RESULT_ERROR;
			}
		}

		q.result = res;
	}

	if (con->end_transaction() == false) {
		// The transaction only read data, and results were already copied out above, so they remain valid.
		// Only the connection needs attention.
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to end read transaction, recovering the connection");
		con_scope.broken = !recover_after_failed_transaction(*con);
	}
}

void VoxelStreamSQLite::save_voxel_blocks(Span<VoxelStream::VoxelQueryData> p_blocks) {
	const ConnectionResult con_res = get_connection();
	switch (con_res.code) {
		case ConnectionResult::SUCCESS:
			break;
		default:
			// This includes streams that have no database path: nothing can be saved
			set_result_codes(p_blocks, VoxelStream::RESULT_ERROR);
			return;
	}

	sqlite::Connection *con = con_res.connection;

	const BlockLocation::CoordinateFormat coordinate_format = con->get_meta().coordinate_format;
	recycle_connection(con);

	const Box3i coordinate_range = BlockLocation::get_coordinate_range(coordinate_format);
	const unsigned int lod_count = BlockLocation::get_lod_count(coordinate_format);

	// First put in cache
	for (unsigned int i = 0; i < p_blocks.size(); ++i) {
		VoxelStream::VoxelQueryData &q = p_blocks[i];
		const Vector3i pos = q.position_in_blocks;

		if (!validate_range(pos, q.lod_index, coordinate_range, lod_count)) {
			q.result = RESULT_ERROR;
			continue;
		}

		if (!_cache.save_voxel_block(pos, q.lod_index, q.voxel_buffer)) {
			q.result = RESULT_ERROR;
			continue;
		}
		q.result = RESULT_BLOCK_FOUND;
		if (_block_keys_cache_enabled) {
			_block_keys_cache.add(pos, q.lod_index);
		}
	}

	// TODO We should consider using a serialized cache, and measure the threshold in bytes
	flush_cache_if_full();
}

#ifdef VOXEL_ENABLE_INSTANCER

bool VoxelStreamSQLite::supports_instance_blocks() const {
	return true;
}

void VoxelStreamSQLite::load_instance_blocks(Span<VoxelStream::InstancesQueryData> out_blocks) {
	ZN_PROFILE_SCOPE();

	// TODO Get block size from database
	// const int bs_po2 = constants::DEFAULT_BLOCK_SIZE_PO2;

	// Check the cache first
	StdVector<unsigned int> blocks_to_load;
	for (size_t i = 0; i < out_blocks.size(); ++i) {
		VoxelStream::InstancesQueryData &q = out_blocks[i];

		if (_cache.load_instance_block(q.position_in_blocks, q.lod_index, q.data)) {
			q.result = RESULT_BLOCK_FOUND;

		} else {
			blocks_to_load.push_back(i);
		}
	}

	if (blocks_to_load.size() == 0) {
		// Everything was cached, no need to query the database
		return;
	}

	ConnectionResult con_res = get_connection();
	switch (con_res.code) {
		case ConnectionResult::SUCCESS:
			break;
		case ConnectionResult::NOT_CONFIGURED:
			set_result_codes(out_blocks, blocks_to_load, VoxelStream::RESULT_BLOCK_NOT_FOUND);
			return;
		default:
			set_result_codes(out_blocks, blocks_to_load, VoxelStream::RESULT_ERROR);
			return;
	}

	sqlite::Connection *con = con_res.connection;
	ScopeRecycle con_scope(this, con);

	if (con->begin_transaction() == false) {
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to begin transaction, instance blocks were not loaded");
		set_result_codes(out_blocks, blocks_to_load, RESULT_ERROR);
		con_scope.broken = !recover_after_failed_transaction(*con);
		return;
	}

	for (unsigned int i = 0; i < blocks_to_load.size(); ++i) {
		const unsigned int ri = blocks_to_load[i];
		VoxelStream::InstancesQueryData &q = out_blocks[ri];

		BlockLocation loc;
		loc.position = q.position_in_blocks;
		loc.lod = q.lod_index;

		StdVector<uint8_t> &temp_compressed_block_data = get_tls_temp_compressed_block_data();

		const ResultCode res = con->load_block(loc, temp_compressed_block_data, sqlite::Connection::INSTANCES);

		if (res == RESULT_ERROR && !con->can_continue_transaction()) {
			// The database is locked. Each of the other blocks would wait for it again until the timeout.
			for (; i < blocks_to_load.size(); ++i) {
				out_blocks[blocks_to_load[i]].result = RESULT_ERROR;
			}
			break;
		}

		if (res == RESULT_BLOCK_FOUND) {
			StdVector<uint8_t> &temp_block_data = get_tls_temp_block_data();

			if (!CompressedData::decompress(to_span_const(temp_compressed_block_data), temp_block_data)) {
				ERR_PRINT("Failed to decompress instance block");
				q.result = RESULT_ERROR;
				// Otherwise it can come from a newer version
				q.is_damaged = temp_compressed_block_data[0] < CompressedData::COMPRESSION_COUNT;
				continue;
			}
			q.data = make_unique_instance<InstanceBlockData>();
			if (!deserialize_instance_block_data(*q.data, to_span_const(temp_block_data), &q.is_damaged)) {
				ERR_PRINT("Failed to deserialize instance block");
				q.result = RESULT_ERROR;
				q.data = nullptr;
				continue;
			}
		}

		q.result = res;
	}

	if (con->end_transaction() == false) {
		// The transaction only read data, and results were already copied out above, so they remain valid.
		// Only the connection needs attention.
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to end read transaction, recovering the connection");
		con_scope.broken = !recover_after_failed_transaction(*con);
	}
}

void VoxelStreamSQLite::save_instance_blocks(Span<VoxelStream::InstancesQueryData> p_blocks) {
	ConnectionResult con_res = get_connection();
	switch (con_res.code) {
		case ConnectionResult::SUCCESS:
			break;
		default:
			// This includes streams that have no database path: nothing can be saved
			set_result_codes(p_blocks, VoxelStream::RESULT_ERROR);
			return;
	}

	sqlite::Connection *con = con_res.connection;
	const BlockLocation::CoordinateFormat coordinate_format = con->get_meta().coordinate_format;
	recycle_connection(con);

	const Box3i coordinate_range = BlockLocation::get_coordinate_range(coordinate_format);
	const unsigned int lod_count = BlockLocation::get_lod_count(coordinate_format);

	// First put in cache
	for (size_t i = 0; i < p_blocks.size(); ++i) {
		VoxelStream::InstancesQueryData &q = p_blocks[i];

		if (!validate_range(q.position_in_blocks, q.lod_index, coordinate_range, lod_count)) {
			q.result = RESULT_ERROR;
			continue;
		}

		// Not when flushing, because the block would stay in the cache, and each flush would fail
		if (q.data != nullptr && !can_serialize_instance_block_data(*q.data)) {
			q.result = RESULT_ERROR;
			continue;
		}

		_cache.save_instance_block(q.position_in_blocks, q.lod_index, std::move(q.data));
		q.result = RESULT_BLOCK_FOUND;
		if (_block_keys_cache_enabled) {
			_block_keys_cache.add(q.position_in_blocks, q.lod_index);
		}
	}

	// TODO Optimization: we should consider using a serialized cache, and measure the threshold in bytes
	flush_cache_if_full();
}

#endif

namespace {

// Copy of what the cache has for one block. Data can be null if it was removed.
struct CachedBlock {
	VoxelStream::FullLoadingResult::Block block;
	bool has_voxels = false;
	bool has_instances = false;
};

typedef FixedArray<StdUnorderedMap<Vector3i, CachedBlock>, constants::MAX_LOD> CachedBlocks;

void copy_cache(const VoxelStreamCache &cache, CachedBlocks &dst) {
	cache.for_each_block([&dst](const VoxelStreamCache::Block &src) {
		CachedBlock &cached_block = dst[src.lod][src.position];
		cached_block.block.position = src.position;
		cached_block.block.lod = src.lod;
		cached_block.has_voxels = src.has_voxels;
		if (src.has_voxels && !src.voxels_deleted) {
			cached_block.block.voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
			src.voxels.copy_to(*cached_block.block.voxels, true);
		}
#ifdef VOXEL_ENABLE_INSTANCER
		cached_block.has_instances = src.has_instances;
		if (src.has_instances && src.instances != nullptr) {
			cached_block.block.instances_data = make_unique_instance<InstanceBlockData>();
			src.instances->copy_to(*cached_block.block.instances_data);
		}
#endif
		return true;
	});
}

bool is_empty(const VoxelStream::FullLoadingResult::Block &block) {
#ifdef VOXEL_ENABLE_INSTANCER
	if (block.instances_data != nullptr) {
		return false;
	}
#endif
	return block.voxels == nullptr;
}

} // namespace

// Fork patch: blocks in the cache are newer than those of the database, and are used instead. They can't be written
// before, because the database could be locked by another program.
void VoxelStreamSQLite::load_all_blocks(FullLoadingResult &result) {
	ZN_PROFILE_SCOPE();

	const ConnectionResult con_res = get_connection();

	switch (con_res.code) {
		case ConnectionResult::SUCCESS:
			break;
		case ConnectionResult::NOT_CONFIGURED:
			// Nothing can have been saved
			return;
		default:
			result.result = RESULT_ERROR;
			return;
	}

	sqlite::Connection *con = con_res.connection;

	ScopeRecycle con_scope(this, con);

	CachedBlocks cached_blocks;
	{
		// Blocks leave the cache once they are in the database. This must not happen in between, otherwise they could
		// be missing in both, or the copy could be older than what is in the database.
		MutexLock flush_lock(_flush_mutex);
		if (!con->begin_read_transaction()) {
			ZN_PRINT_ERROR("VoxelStreamSQLite: failed to begin transaction, blocks were not loaded");
			result.result = RESULT_ERROR;
			con_scope.broken = !recover_after_failed_transaction(*con);
			return;
		}
		copy_cache(_cache, cached_blocks);
	}

	struct Context {
		FullLoadingResult &result;
		CachedBlocks &cached_blocks;
	};

	// Using local function instead of a lambda for quite stupid reason admittedly:
	// Godot's clang-format does not allow to write function parameters in column,
	// which makes the lambda break line length.
	struct L {
		static void process_block_func(
				void *callback_data,
				const BlockLocation location,
				Span<const uint8_t> voxel_data,
				Span<const uint8_t> instances_data
		) {
			Context *ctx = reinterpret_cast<Context *>(callback_data);

			if (voxel_data.size() == 0 && instances_data.size() == 0) {
				ZN_PRINT_VERBOSE(format(
						"Unexpected empty voxel data and instances data at {} lod {}", location.position, location.lod
				));
				return;
			}

			CachedBlock cached_block;
			if (location.lod < ctx->cached_blocks.size()) {
				StdUnorderedMap<Vector3i, CachedBlock> &cached_blocks_lod = ctx->cached_blocks[location.lod];
				auto it = cached_blocks_lod.find(location.position);
				if (it != cached_blocks_lod.end()) {
					cached_block = std::move(it->second);
					cached_blocks_lod.erase(it);
				}
			}

			FullLoadingResult::Block result_block = std::move(cached_block.block);
			result_block.position = location.position;
			result_block.lod = location.lod;

			if (voxel_data.size() > 0 && !cached_block.has_voxels) {
				std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
				ERR_FAIL_COND(!BlockSerializer::decompress_and_deserialize(voxel_data, *voxels));
				result_block.voxels = voxels;
			}

#ifdef VOXEL_ENABLE_INSTANCER
			if (instances_data.size() > 0 && !cached_block.has_instances) {
				StdVector<uint8_t> &temp_block_data = get_tls_temp_block_data();
				result_block.instances_data = make_unique_instance<InstanceBlockData>();
				// Fork patch: if this fails, voxels of the block are still loaded. Otherwise the terrain would generate
				// them, and edits would be saved over the stored ones.
				if (!CompressedData::decompress(instances_data, temp_block_data)) {
					ERR_PRINT("Failed to decompress instance block");
					result_block.instances_data = nullptr;
				} else if (!deserialize_instance_block_data(
								   *result_block.instances_data, to_span_const(temp_block_data)
						   )) {
					ERR_PRINT("Failed to deserialize instance block");
					result_block.instances_data = nullptr;
				}
			}
#endif

			if (!is_empty(result_block)) {
				ctx->result.blocks.push_back(std::move(result_block));
			}
		}
	};

	// Had to suffix `_outer`,
	// because otherwise GCC thinks it shadows a variable inside the local function/captureless lambda
	Context ctx_outer{ result, cached_blocks };
	if (!con->load_all_blocks(&ctx_outer, L::process_block_func)) {
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to read all blocks");
		result.blocks.clear();
		result.result = RESULT_ERROR;
		con_scope.broken = !recover_after_failed_transaction(*con);
		return;
	}

	if (con->end_transaction() == false) {
		// The transaction only read data, and results were already copied out above, so they remain valid.
		// Only the connection needs attention.
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to end read transaction, recovering the connection");
		con_scope.broken = !recover_after_failed_transaction(*con);
	}

	// Add blocks that are not in the database yet
	for (StdUnorderedMap<Vector3i, CachedBlock> &cached_blocks_lod : cached_blocks) {
		for (auto it = cached_blocks_lod.begin(); it != cached_blocks_lod.end(); ++it) {
			if (!is_empty(it->second.block)) {
				result.blocks.push_back(std::move(it->second.block));
			}
		}
	}
}

int VoxelStreamSQLite::get_used_channels_mask() const {
	// Assuming all, since that stream can store anything.
	return VoxelBuffer::ALL_CHANNELS_MASK;
}

bool VoxelStreamSQLite::flush_cache() {
	const ConnectionResult con_res = get_connection();
	switch (con_res.code) {
		case ConnectionResult::SUCCESS:
			break;
		case ConnectionResult::NOT_CONFIGURED:
			return false;
		default:
			return false;
	}
	sqlite::Connection *con = con_res.connection;

	ScopeRecycle con_scope(this, con);
	const bool success = flush_cache_to_connection(con);
	if (!success) {
		con_scope.broken = !recover_after_failed_transaction(*con);
	}
	return success;
}

bool VoxelStreamSQLite::flush() {
	if (_cache.get_indicative_block_count() == 0) {
		// Fork patch: blocks only leave the cache once they are committed, so all of them are written. Terrains flush
		// at each save, also if nothing changed. This must not create a database, wait for one that is locked, or fail
		// if there is none.
		return true;
	}
	if (!flush_cache()) {
		ZN_PRINT_ERROR("VoxelStreamSQLite: flush did not complete");
		return false;
	}
	return true;
}

void VoxelStreamSQLite::flush_cache_if_full() {
	if (_cache.get_indicative_block_count() < _auto_flush_threshold) {
		return;
	}
	if (!flush_cache()) {
		// Recoverable: the blocks that were not written stay cached
		_auto_flush_threshold = _cache.get_indicative_block_count() + CACHE_SIZE;
		ZN_PRINT_WARNING("VoxelStreamSQLite: automatic cache flush did not complete, will retry later");
	}
}

// This function only locks `_flush_mutex` for internal use.
// Returns false if some blocks were not written, in which case the connection may need to be recovered before reuse
// (see `recover_after_failed_transaction`). Blocks only leave the cache once the transaction that wrote them is
// committed.
bool VoxelStreamSQLite::flush_cache_to_connection(sqlite::Connection *p_connection) {
	ZN_PROFILE_SCOPE();
	ZN_PRINT_VERBOSE(format("VoxelStreamSQLite: Flushing cache ({} elements)", _cache.get_indicative_block_count()));

	ERR_FAIL_COND_V(p_connection == nullptr, false);
	MutexLock flush_lock(_flush_mutex);
	if (p_connection->begin_transaction() == false) {
		// Nothing was written or dropped at this point: cached blocks are retained, so a later flush will retry
		// them. Detailed reporting is left to callers, which know their context.
		ZN_PRINT_VERBOSE("VoxelStreamSQLite: could not begin flush transaction, keeping cached blocks");
		return false;
	}

#ifdef VOXEL_ENABLE_INSTANCER
	StdVector<uint8_t> &temp_data = get_tls_temp_block_data();
	StdVector<uint8_t> &temp_compressed_data = get_tls_temp_compressed_block_data();
#endif

	const BlockLocation::CoordinateFormat coordinate_format = p_connection->get_meta().coordinate_format;
	const Box3i coordinate_range = BlockLocation::get_coordinate_range(coordinate_format);
	const unsigned int lod_count = BlockLocation::get_lod_count(coordinate_format);

	const CompressedData::Compression compression_mode = _compression_mode;

	StdVector<VoxelStreamCache::BlockVersion> written_blocks;
	bool all_blocks_written = true;
	bool transaction_lost = false;

	_cache.for_each_block([p_connection,
#ifdef VOXEL_ENABLE_INSTANCER
						   &temp_data,
						   &temp_compressed_data,
#endif
						   &written_blocks,
						   &all_blocks_written,
						   &transaction_lost,
						   coordinate_range,
						   compression_mode,
						   lod_count](const VoxelStreamCache::Block &block) {
		// Assume failure, so every early return below keeps the block in the cache
		const bool all_previous_blocks_written = all_blocks_written;
		all_blocks_written = false;

		ZN_ASSERT_RETURN_V(validate_range(block.position, block.lod, coordinate_range, lod_count), true);

		BlockLocation loc;
		loc.position = block.position;
		loc.lod = block.lod;

		// Save voxels
		if (block.has_voxels) {
			bool saved;
			if (block.voxels_deleted) {
				saved = p_connection->save_block(loc, Span<const uint8_t>(), sqlite::Connection::VOXELS);
			} else {
				BlockSerializer::SerializeResult res =
						BlockSerializer::serialize_and_compress(block.voxels, compression_mode);
				ERR_FAIL_COND_V(!res.success, true);
				saved = p_connection->save_block(loc, to_span(res.data), sqlite::Connection::VOXELS);
			}
			if (!saved) {
				transaction_lost = !p_connection->can_continue_transaction();
				return !transaction_lost;
			}
		}

#ifdef VOXEL_ENABLE_INSTANCER
		// Save instances
		if (block.has_instances) {
			temp_compressed_data.clear();

			if (block.instances != nullptr) {
				temp_data.clear();

				ERR_FAIL_COND_V(!serialize_instance_block_data(*block.instances, temp_data), true);

				ERR_FAIL_COND_V(
						!CompressedData::compress(
								to_span_const(temp_data), temp_compressed_data, CompressedData::COMPRESSION_NONE
						),
						true
				);
			}

			if (!p_connection->save_block(loc, to_span(temp_compressed_data), sqlite::Connection::INSTANCES)) {
				transaction_lost = !p_connection->can_continue_transaction();
				return !transaction_lost;
			}
		}
#endif

		// TODO Optimization: add a version of the query that can update both at once

		written_blocks.push_back({ block.position, static_cast<uint8_t>(block.lod), block.version });
		all_blocks_written = all_previous_blocks_written;
		return true;
	});

	if (transaction_lost) {
		ZN_PRINT_ERROR("VoxelStreamSQLite: flush transaction was aborted, keeping cached blocks");
		return false;
	}

	if (p_connection->end_transaction() == false) {
		ZN_PRINT_ERROR("VoxelStreamSQLite: failed to commit flush transaction, keeping cached blocks");
		return false;
	}

	_cache.erase_blocks(to_span_const(written_blocks));

	if (all_blocks_written) {
		_auto_flush_threshold = CACHE_SIZE;
	} else {
		_auto_flush_threshold = _cache.get_indicative_block_count() + CACHE_SIZE;
		ZN_PRINT_ERROR("VoxelStreamSQLite: some blocks could not be written, keeping them in the cache");
	}
	return all_blocks_written;
}

VoxelStreamSQLite::ConnectionResult VoxelStreamSQLite::get_connection() {
	StdString fpath;
	CoordinateFormat preferred_coordinate_format;
	{
		MutexLock mlock(_connection_mutex);

		if (_globalized_connection_path.empty()) {
			ZN_PRINT_WARNING_ONCE("The database path hasn't been set.")
			return { nullptr, ConnectionResult::NOT_CONFIGURED };
		}
		if (_connection_pool.size() != 0) {
			sqlite::Connection *existing_connection = _connection_pool.back();
			_connection_pool.pop_back();
			return { existing_connection, ConnectionResult::SUCCESS };
		}
		// First connection we get since we set the database path
		fpath = _globalized_connection_path;
		preferred_coordinate_format = _preferred_coordinate_format;
	}

	if (fpath.empty()) {
		ZN_PRINT_WARNING_ONCE("The database path hasn't been set.")
		return { nullptr, ConnectionResult::NOT_CONFIGURED };
	}
	sqlite::Connection *con = new sqlite::Connection();
	if (!con->open(fpath.data(), to_internal_coordinate_format(preferred_coordinate_format))) {
		delete con;
		return { nullptr, ConnectionResult::ERROR };
	}
	if (_block_keys_cache_enabled) {
		RWLockWrite wlock(_block_keys_cache.rw_lock);
		const bool success = con->load_all_block_keys(&_block_keys_cache, [](void *ctx, BlockLocation loc) {
			BlockKeysCache *cache = static_cast<BlockKeysCache *>(ctx);
			cache->add_no_lock(loc.position, loc.lod);
		});
		if (!success) {
			// Fork patch: blocks without a key count as not found, so they would be generated, and saved over the
			// stored ones. The next connection reads the keys again. Those that were read already are valid.
			ZN_PRINT_ERROR("VoxelStreamSQLite: failed to read the keys of blocks");
			delete con;
			return { nullptr, ConnectionResult::ERROR };
		}
	}
	return { con, ConnectionResult::SUCCESS };
}

void VoxelStreamSQLite::recycle_connection(sqlite::Connection *con) {
	const char *con_path = con->get_opened_file_path();
	// Put back in the pool if the connection path didn't change
	{
		MutexLock mlock(_connection_mutex);
		if (_globalized_connection_path == con_path) {
			_connection_pool.push_back(con);
			return;
		}
	}
	delete con;
}

void VoxelStreamSQLite::destroy_connection(sqlite::Connection *con) {
	// Defined here rather than inline in the header, where `Connection` is only forward-declared and its destructor
	// would therefore not run.
	delete con;
}

void VoxelStreamSQLite::set_key_cache_enabled(bool enable) {
	_block_keys_cache_enabled = enable;
}

bool VoxelStreamSQLite::is_key_cache_enabled() const {
	return _block_keys_cache_enabled;
}

Box3i VoxelStreamSQLite::get_supported_block_range() const {
	// const Connection *con = get_connection();
	// const CoordinateFormat format = con != nullptr ? con->get_meta().coordinate_format :
	// _preferred_coordinate_format;
	const CoordinateFormat format = _preferred_coordinate_format;
	return BlockLocation::get_coordinate_range(to_internal_coordinate_format(format));
}

int VoxelStreamSQLite::get_lod_count() const {
	// const Connection *con = get_connection();
	// const CoordinateFormat format = con != nullptr ? con->get_meta().coordinate_format :
	// _preferred_coordinate_format;
	const CoordinateFormat format = _preferred_coordinate_format;
	return BlockLocation::get_lod_count(to_internal_coordinate_format(format));
}

void VoxelStreamSQLite::set_preferred_coordinate_format(CoordinateFormat format) {
	ZN_ASSERT_RETURN(format >= 0 && format < COORDINATE_FORMAT_COUNT);
	_preferred_coordinate_format = format;
}

VoxelStreamSQLite::CoordinateFormat VoxelStreamSQLite::get_preferred_coordinate_format() const {
	return _preferred_coordinate_format;
}

VoxelStreamSQLite::CoordinateFormat VoxelStreamSQLite::get_current_coordinate_format() {
	const ConnectionResult con_res = get_connection();
	sqlite::Connection *con = con_res.connection;
	if (con == nullptr) {
		return get_preferred_coordinate_format();
	}
	const ScopeRecycle con_scope(this, con);
	return to_exposed_coordinate_format(con->get_meta().coordinate_format);
}

bool VoxelStreamSQLite::copy_blocks_to_other_sqlite_stream(Ref<VoxelStreamSQLite> dst_stream) {
	// This function may be used as a generic way to migrate an old save to a new one, when the format of the old one
	// needs to change. If it's just a version change, it might be possible to do it in-place, however changes like
	// coordinate format affect primary keys, so not doing it in-place is easier.

	ZN_ASSERT_RETURN_V(dst_stream.is_valid(), false);
	ZN_ASSERT_RETURN_V(dst_stream.ptr() != this, false);

	ZN_ASSERT_RETURN_V(dst_stream->get_database_path() != get_database_path(), false);

	ZN_ASSERT_RETURN_V_MSG(
			dst_stream->get_block_size_po2() != get_block_size_po2(),
			false,
			"Copying between streams of different block sizes is not supported"
	);

	sqlite::Connection *src_con = get_connection().connection;
	ZN_ASSERT_RETURN_V(src_con != nullptr, false);
	const ScopeRecycle src_con_scope(this, src_con);

	// We can skip deserialization and copy data blocks directly.
	// We also don't use cache.

	struct Context {
		sqlite::Connection *dst_con;

		static void save(
				void *cb_data,
				BlockLocation location,
				Span<const uint8_t> voxel_data,
				Span<const uint8_t> instances_data
		) {
			Context *ctx = static_cast<Context *>(cb_data);
			ctx->dst_con->save_block(location, voxel_data, sqlite::Connection::VOXELS);
			ctx->dst_con->save_block(location, instances_data, sqlite::Connection::INSTANCES);
		}
	};

	Context context;
	context.dst_con = dst_stream->get_connection().connection;
	ZN_ASSERT_RETURN_V(context.dst_con != nullptr, false);
	const ScopeRecycle dst_con_scope(dst_stream.ptr(), context.dst_con);

	const bool success = src_con->load_all_blocks(&context, Context::save);

	return success;
}

Ref<VoxelSaveCompletionTracker> VoxelStreamSQLite::copy_database(String path) {
	std::shared_ptr<AsyncDependencyTracker> tracker = make_shared_instance<AsyncDependencyTracker>(1);
	Ref<VoxelSaveCompletionTracker> completion_tracker = VoxelSaveCompletionTracker::create(tracker, nullptr);

	StdString database_path;
	{
		MutexLock lock(_connection_mutex);
		database_path = _globalized_connection_path;
	}

	// Godot functions are not used in the task, because `ProjectSettings` and the working directory can change
	const String globalized_path = ProjectSettings::get_singleton()->globalize_path(path);
	StdString target_path;

	bool valid = false;
	if (path.is_empty()) {
		ZN_PRINT_ERROR("Could not copy the database, the path of the copy is empty.");
	} else if (database_path.empty()) {
		ZN_PRINT_ERROR("Could not copy the database, the stream has no database path.");
	} else {
		target_path = get_full_database_path(zylann::godot::to_std_string(globalized_path));
		const String full_path = zylann::godot::to_godot(target_path);
		if (target_path.empty() || globalized_path.get_file().is_empty() ||
			!zylann::godot::directory_exists(full_path.get_base_dir()) || zylann::godot::directory_exists(full_path)) {
			ZN_PRINT_ERROR(
					format("Could not copy the database to \"{}\", that is not a file in an existing directory.",
						   zylann::godot::to_std_string(path))
			);
		} else {
			valid = check_copy_target(database_path, target_path);
		}
	}

	if (!valid) {
		tracker->set_failed();
		tracker->post_complete();
		return completion_tracker;
	}

	VoxelEngine::get_singleton().push_async_io_task(
			ZN_NEW(CopyDatabaseTask(Ref<VoxelStreamSQLite>(this), database_path, target_path, tracker))
	);
	return completion_tracker;
}

bool VoxelStreamSQLite::copy_database_now(const StdString &database_path, const StdString &target_path) {
	ZN_PROFILE_SCOPE();

	// Opening a connection would create an empty database, which would then replace an earlier copy
	if (_cache.get_indicative_block_count() == 0 && !database_file_exists(database_path)) {
		ZN_PRINT_ERROR(format("Could not copy the database, \"{}\" does not exist.", database_path));
		return false;
	}

	const ConnectionResult con_res = get_connection();
	if (con_res.connection == nullptr) {
		ZN_PRINT_ERROR(format("Could not copy the database, \"{}\" can't be opened.", database_path));
		return false;
	}
	sqlite::Connection *con = con_res.connection;
	ScopeRecycle con_scope(this, con);
	{
		// Keeps the path from changing during the flush: blocks for the new database could get into the previous one.
		// If it changes later, this connection still belongs to the database we have to copy.
		MutexLock lock(_connection_mutex);
		if (_globalized_connection_path != database_path || database_path != con->get_opened_file_path()) {
			ZN_PRINT_ERROR("Could not copy the database, the database path of the stream has changed.");
			return false;
		}
		if (_cache.get_indicative_block_count() > 0 && !flush_cache_to_connection(con)) {
			ZN_PRINT_ERROR("Could not copy the database, cached blocks could not be written into it.");
			con_scope.broken = !recover_after_failed_transaction(*con);
			return false;
		}
	}

	return sqlite::copy_database(*con, target_path);
}

void VoxelStreamSQLite::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_database_path", "path"), &VoxelStreamSQLite::set_database_path);
	ClassDB::bind_method(D_METHOD("get_database_path"), &VoxelStreamSQLite::get_database_path);

	ClassDB::bind_method(D_METHOD("set_key_cache_enabled", "enabled"), &VoxelStreamSQLite::set_key_cache_enabled);
	ClassDB::bind_method(D_METHOD("is_key_cache_enabled"), &VoxelStreamSQLite::is_key_cache_enabled);

	ClassDB::bind_method(
			D_METHOD("set_preferred_coordinate_format", "format"), &VoxelStreamSQLite::set_preferred_coordinate_format
	);
	ClassDB::bind_method(
			D_METHOD("get_preferred_coordinate_format"), &VoxelStreamSQLite::get_preferred_coordinate_format
	);

	ClassDB::bind_method(D_METHOD("copy_database", "path"), &VoxelStreamSQLite::copy_database);

	BIND_ENUM_CONSTANT(COORDINATE_FORMAT_INT64_X16_Y16_Z16_L16);
	BIND_ENUM_CONSTANT(COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7);
	BIND_ENUM_CONSTANT(COORDINATE_FORMAT_STRING_CSD);
	BIND_ENUM_CONSTANT(COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5);
	BIND_ENUM_CONSTANT(COORDINATE_FORMAT_COUNT);

	ADD_PROPERTY(
			PropertyInfo(Variant::STRING, "database_path", PROPERTY_HINT_FILE), "set_database_path", "get_database_path"
	);

	ADD_PROPERTY(
			PropertyInfo(
					Variant::INT,
					"preferred_coordinate_format",
					PROPERTY_HINT_ENUM,
					"Int64_X16_Y16_Z16_LOD16,Int64_X19_Y19_Z19_LOD7,String_CSD,Blob80_X25_Y25_Z25_LOD5"
			),
			"set_preferred_coordinate_format",
			"get_preferred_coordinate_format"
	);
}

} // namespace zylann::voxel
