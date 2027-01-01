#ifndef VOXEL_FLUSH_STREAM_TASK_H
#define VOXEL_FLUSH_STREAM_TASK_H

#include "../engine/streaming_dependency.h"
#include "../util/tasks/threaded_task.h"

namespace zylann {
class AsyncDependencyTracker;
}

namespace zylann::voxel {

class BufferedTaskScheduler;

// Fork patch: flushes a stream when no save is pending. Otherwise the last save does it, see `SaveBlockDataTask`.
class FlushStreamTask : public IThreadedTask {
public:
	FlushStreamTask(
			std::shared_ptr<StreamingDependency> p_stream_dependency,
			std::shared_ptr<AsyncDependencyTracker> p_tracker
	);
	~FlushStreamTask();

	const char *get_debug_name() const override {
		return "FlushStream";
	}

	void run(ThreadedTaskContext &ctx) override;
	TaskPriority get_priority() override;

	static int debug_get_running_count();

private:
	std::shared_ptr<StreamingDependency> _stream_dependency;
	std::shared_ptr<AsyncDependencyTracker> _tracker;
};

// Flushes the stream once, and completes the last step of the tracker. To be called by I/O tasks.
void flush_stream_and_complete(VoxelStream &stream, AsyncDependencyTracker &tracker);

// Makes a new tracker follow all pending saves of a terrain and one flush of its stream after them. Call this after
// creating the saves it has to include. If none is pending, this adds a task for the flush to the scheduler.
void track_saves_and_flush(
		const std::shared_ptr<StreamingDependency> &stream_dependency,
		const std::shared_ptr<AsyncDependencyTracker> &tracker,
		BufferedTaskScheduler &task_scheduler
);

} // namespace zylann::voxel

#endif // VOXEL_FLUSH_STREAM_TASK_H
