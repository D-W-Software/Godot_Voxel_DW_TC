#ifndef VOXEL_STREAM_SQLITE_COPY_DATABASE_TASK_H
#define VOXEL_STREAM_SQLITE_COPY_DATABASE_TASK_H

#include "../../util/string/std_string.h"
#include "../../util/tasks/threaded_task.h"
#include "voxel_stream_sqlite.h"
#include <memory>

namespace zylann {
class AsyncDependencyTracker;
}

namespace zylann::voxel {

// Fork patch: copies the database of a stream, see `VoxelStreamSQLite::copy_database`. Has to run as an I/O task, so no
// other task uses the stream meanwhile.
class CopyDatabaseTask : public IThreadedTask {
public:
	// Paths are absolute
	CopyDatabaseTask(
			Ref<VoxelStreamSQLite> p_stream,
			const StdString &p_database_path,
			const StdString &p_target_path,
			std::shared_ptr<AsyncDependencyTracker> p_tracker
	);
	~CopyDatabaseTask();

	const char *get_debug_name() const override {
		return "CopyDatabase";
	}

	void run(ThreadedTaskContext &ctx) override;
	TaskPriority get_priority() override;

	static int debug_get_running_count();

private:
	Ref<VoxelStreamSQLite> _stream;
	StdString _database_path;
	StdString _target_path;
	// Null once it is completed
	std::shared_ptr<AsyncDependencyTracker> _tracker;
};

} // namespace zylann::voxel

#endif // VOXEL_STREAM_SQLITE_COPY_DATABASE_TASK_H
