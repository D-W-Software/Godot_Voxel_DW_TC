#include "flush_stream_task.h"
#include "../constants/voxel_constants.h"
#include "../engine/buffered_task_scheduler.h"
#include "../util/errors.h"
#include "../util/memory/memory.h"
#include "../util/profiling.h"
#include "../util/tasks/async_dependency_tracker.h"
#include <atomic>

namespace zylann::voxel {

namespace {
std::atomic_int g_debug_flush_stream_tasks_count = { 0 };
}

FlushStreamTask::FlushStreamTask(
		std::shared_ptr<StreamingDependency> p_stream_dependency,
		std::shared_ptr<AsyncDependencyTracker> p_tracker
) :
		_stream_dependency(p_stream_dependency), _tracker(p_tracker) {
	++g_debug_flush_stream_tasks_count;
}

FlushStreamTask::~FlushStreamTask() {
	--g_debug_flush_stream_tasks_count;
}

int FlushStreamTask::debug_get_running_count() {
	return g_debug_flush_stream_tasks_count;
}

void FlushStreamTask::run(ThreadedTaskContext &ctx) {
	ZN_PROFILE_SCOPE();
	// Also if the dependency is not valid anymore: the terrain may be gone or use another stream, but what this stream
	// has cached must still be written.
	// The tracker completes here and not in `apply_result`, which is not called if the last terrain was removed.
	flush_stream_and_complete(**_stream_dependency->stream, *_tracker);
}

TaskPriority FlushStreamTask::get_priority() {
	TaskPriority p;
	p.band2 = constants::TASK_PRIORITY_SAVE_BAND2;
	// A tracker waits for it
	p.band3 = constants::TASK_PRIORITY_BAND3_URGENT;
	return p;
}

void flush_stream_and_complete(VoxelStream &stream, AsyncDependencyTracker &tracker) {
	if (!stream.flush()) {
		tracker.set_failed();
	}
	tracker.post_complete();
}

void track_saves_and_flush(
		const std::shared_ptr<StreamingDependency> &stream_dependency,
		const std::shared_ptr<AsyncDependencyTracker> &tracker,
		BufferedTaskScheduler &task_scheduler
) {
	ZN_ASSERT_RETURN(stream_dependency->stream.is_valid());
	if (!stream_dependency->save_tracker->add_group(tracker)) {
		task_scheduler.push_io_task(ZN_NEW(FlushStreamTask(stream_dependency, tracker)));
	}
}

} // namespace zylann::voxel
