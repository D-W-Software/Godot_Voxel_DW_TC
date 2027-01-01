#include "copy_database_task.h"
#include "../../constants/voxel_constants.h"
#include "../../util/profiling.h"
#include "../../util/tasks/async_dependency_tracker.h"
#include <atomic>

namespace zylann::voxel {

namespace {
std::atomic_int g_debug_copy_database_tasks_count = { 0 };
}

CopyDatabaseTask::CopyDatabaseTask(
		Ref<VoxelStreamSQLite> p_stream,
		const StdString &p_database_path,
		const StdString &p_target_path,
		std::shared_ptr<AsyncDependencyTracker> p_tracker
) :
		_stream(p_stream), _database_path(p_database_path), _target_path(p_target_path), _tracker(p_tracker) {
	++g_debug_copy_database_tasks_count;
}

CopyDatabaseTask::~CopyDatabaseTask() {
	if (_tracker != nullptr) {
		// It never ran, because the engine shuts down
		_tracker->abort();
	}
	--g_debug_copy_database_tasks_count;
}

int CopyDatabaseTask::debug_get_running_count() {
	return g_debug_copy_database_tasks_count;
}

void CopyDatabaseTask::run(ThreadedTaskContext &ctx) {
	ZN_PROFILE_SCOPE();
	if (!_stream->copy_database_now(_database_path, _target_path)) {
		_tracker->set_failed();
	}
	// Finished tasks are only deleted when the engine processes them, which may never happen without a terrain. The
	// stream should not stay open until then. Done before completing the tracker, so if this was the last reference,
	// the database is closed when the tracker completes.
	_stream.unref();
	_tracker->post_complete();
	_tracker = nullptr;
}

TaskPriority CopyDatabaseTask::get_priority() {
	TaskPriority p;
	p.band2 = constants::TASK_PRIORITY_SAVE_BAND2;
	// A tracker waits for it
	p.band3 = constants::TASK_PRIORITY_BAND3_URGENT;
	return p;
}

} // namespace zylann::voxel
