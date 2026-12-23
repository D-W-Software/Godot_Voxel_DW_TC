#include "save_failure_tracker.h"

namespace zylann::voxel {

uint64_t SaveFailureTracker::begin_save(const Block &block) {
	MutexLock mlock(_mutex);
	State &state = _blocks[block];
	if (state.failed) {
		state.failed = false;
		--_failed_count;
	}
	state.last_save_id = ++_last_save_id;
	return state.last_save_id;
}

void SaveFailureTracker::end_save(const Block &block, const uint64_t save_id, const bool success) {
	MutexLock mlock(_mutex);
	auto it = _blocks.find(block);
	if (it == _blocks.end() || it->second.last_save_id != save_id) {
		return;
	}
	if (success) {
		_blocks.erase(it);
	} else {
		it->second.failed = true;
		++_failed_count;
	}
}

bool SaveFailureTracker::has_failures() const {
	MutexLock mlock(_mutex);
	return _failed_count > 0;
}

} // namespace zylann::voxel
