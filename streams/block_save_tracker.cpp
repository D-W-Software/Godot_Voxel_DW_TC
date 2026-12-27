#include "block_save_tracker.h"
#include "../util/errors.h"
#include <atomic>

namespace zylann::voxel {

namespace {
std::atomic_uint64_t g_last_save_id = { 0 };
}

uint64_t BlockSaveTracker::begin_save(const Block &block) {
	MutexLock mlock(_mutex);
	State &state = _blocks[block];
	if (state.failed) {
		state.failed = false;
		--_failed_count;
	}
	++state.pending_count;
	state.last_save_id = ++g_last_save_id;
	return state.last_save_id;
}

bool BlockSaveTracker::is_newer_save_written(const Block &block, const uint64_t save_id) const {
	MutexLock mlock(_mutex);
	auto it = _blocks.find(block);
	return it != _blocks.end() && it->second.written_save_id > save_id;
}

void BlockSaveTracker::end_save(const Block &block, const uint64_t save_id, const bool success) {
	MutexLock mlock(_mutex);
	auto it = _blocks.find(block);
	ZN_ASSERT_RETURN(it != _blocks.end());
	State &state = it->second;
	ZN_ASSERT_RETURN(state.pending_count > 0);
	--state.pending_count;
	if (success) {
		if (save_id > state.written_save_id) {
			state.written_save_id = save_id;
		}
	} else if (save_id == state.last_save_id) {
		state.failed = true;
		++_failed_count;
	}
	// Without pending saves there is nothing left to compare with, because new saves get a higher ID
	if (state.pending_count == 0 && !state.failed) {
		_blocks.erase(it);
	}
}

bool BlockSaveTracker::has_failures() const {
	MutexLock mlock(_mutex);
	return _failed_count > 0;
}

bool BlockSaveTracker::is_failed(const Block &block, const uint64_t save_id) const {
	MutexLock mlock(_mutex);
	auto it = _blocks.find(block);
	return it != _blocks.end() && it->second.failed && it->second.last_save_id == save_id;
}

unsigned int BlockSaveTracker::debug_get_block_count() const {
	MutexLock mlock(_mutex);
	return _blocks.size();
}

} // namespace zylann::voxel
