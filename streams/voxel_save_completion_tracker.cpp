#include "voxel_save_completion_tracker.h"

#ifdef ZN_GODOT
#include "../util/godot/core/class_db.h"
#endif

namespace zylann::voxel {

Ref<VoxelSaveCompletionTracker> VoxelSaveCompletionTracker::create(
		std::shared_ptr<AsyncDependencyTracker> tracker,
		std::shared_ptr<BlockSaveTracker> save_tracker
) {
	Ref<VoxelSaveCompletionTracker> self;
	self.instantiate();
	self->_tracker = tracker;
	self->_save_tracker = save_tracker;
	// Fork patch: not the remaining count, because some tasks may have completed already
	self->_total_tasks = tracker->get_total_count();
	return self;
}

bool VoxelSaveCompletionTracker::is_complete() const {
	ZN_ASSERT_RETURN_V(_tracker != nullptr, false);
	return _tracker->is_complete();
}

bool VoxelSaveCompletionTracker::is_aborted() const {
	ZN_ASSERT_RETURN_V(_tracker != nullptr, false);
	return _tracker->is_aborted();
}

bool VoxelSaveCompletionTracker::has_failed() const {
	ZN_ASSERT_RETURN_V(_tracker != nullptr, true);
	return _tracker->has_failed() || _tracker->is_aborted() ||
			(_save_tracker != nullptr && _save_tracker->has_failures());
}

int VoxelSaveCompletionTracker::get_total_tasks() const {
	return _total_tasks;
}

int VoxelSaveCompletionTracker::get_remaining_tasks() const {
	ZN_ASSERT_RETURN_V(_tracker != nullptr, 0);
	return _tracker->get_remaining_count();
}

void VoxelSaveCompletionTracker::_bind_methods() {
	ClassDB::bind_method(D_METHOD("is_complete"), &VoxelSaveCompletionTracker::is_complete);
	ClassDB::bind_method(D_METHOD("is_aborted"), &VoxelSaveCompletionTracker::is_aborted);
	ClassDB::bind_method(D_METHOD("has_failed"), &VoxelSaveCompletionTracker::has_failed);
	ClassDB::bind_method(D_METHOD("get_total_tasks"), &VoxelSaveCompletionTracker::get_total_tasks);
	ClassDB::bind_method(D_METHOD("get_remaining_tasks"), &VoxelSaveCompletionTracker::get_remaining_tasks);
}

} // namespace zylann::voxel
