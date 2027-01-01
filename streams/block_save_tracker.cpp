#include "block_save_tracker.h"
#include "../util/errors.h"
#include "../util/tasks/async_dependency_tracker.h"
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
	++_pending_count;
	state.last_save_id = ++g_last_save_id;
	_last_save_id = state.last_save_id;
	return state.last_save_id;
}

bool BlockSaveTracker::is_newer_save_written(const Block &block, const uint64_t save_id) const {
	MutexLock mlock(_mutex);
	auto it = _blocks.find(block);
	return it != _blocks.end() && it->second.written_save_id > save_id;
}

StdVector<std::shared_ptr<AsyncDependencyTracker>> BlockSaveTracker::end_save(
		const Block &block,
		const uint64_t save_id,
		const bool success
) {
	StdVector<std::shared_ptr<AsyncDependencyTracker>> finished_trackers;
	MutexLock mlock(_mutex);
	auto it = _blocks.find(block);
	ZN_ASSERT_RETURN_V(it != _blocks.end(), finished_trackers);
	State &state = it->second;
	ZN_ASSERT_RETURN_V(state.pending_count > 0, finished_trackers);
	--state.pending_count;
	--_pending_count;
	if (success) {
		if (save_id > state.written_save_id) {
			state.written_save_id = save_id;
		}
	} else if (save_id == state.last_save_id) {
		state.failed = true;
		++_failed_count;
	}

	for (unsigned int i = 0; i < _groups.size();) {
		Group &group = _groups[i];
		if (save_id > group.last_save_id) {
			++i;
			continue;
		}
		auto failed_it = group.failed_saves.find(block);
		if (success) {
			// An older version doesn't replace the one that failed
			if (failed_it != group.failed_saves.end() && failed_it->second < save_id) {
				group.failed_saves.erase(failed_it);
			}
		} else if (state.written_save_id < save_id) {
			if (failed_it == group.failed_saves.end()) {
				group.failed_saves.insert({ block, save_id });
			} else if (failed_it->second < save_id) {
				failed_it->second = save_id;
			}
		}
		--group.pending_count;
		if (group.pending_count == 0 && !group.failed_saves.empty()) {
			group.tracker->set_failed();
		}
		group.tracker->post_complete();
		if (group.pending_count == 0) {
			finished_trackers.push_back(std::move(group.tracker));
			_groups.erase(_groups.begin() + i);
		} else {
			++i;
		}
	}

	// Without pending saves there is nothing left to compare with, because new saves get a higher ID
	if (state.pending_count == 0 && !state.failed) {
		_blocks.erase(it);
	}
	return finished_trackers;
}

bool BlockSaveTracker::add_group(std::shared_ptr<AsyncDependencyTracker> tracker) {
	ZN_ASSERT(tracker != nullptr);
	MutexLock mlock(_mutex);
	if (_failed_count > 0) {
		// These blocks have no pending save, so nothing in this group can write them. Remembered in the tracker,
		// because they are not counted as failed anymore once a later save begins.
		tracker->set_failed();
	}
	// The additional one is the flush
	tracker->set_count(_pending_count + 1);
	if (_pending_count == 0) {
		return false;
	}
	_groups.push_back(Group{ tracker, _last_save_id, _pending_count, {} });
	_last_awaited_save_id = _last_save_id;
	return true;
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
