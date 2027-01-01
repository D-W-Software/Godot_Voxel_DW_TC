#ifndef VOXEL_PATH_SEARCH_QUEUE_H
#define VOXEL_PATH_SEARCH_QUEUE_H

#include "../../util/containers/std_vector.h"
#include "../../util/math/vector3.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/thread/mutex.h"
#include "path_search.h"
#include "path_voxels.h"
#include <atomic>
#include <cstdint>
#include <memory>

namespace zylann::voxel {

struct StreamingDependency;
class VoxelData;

// A search that was asked for, with everything it needs. It can hold the last reference to voxels, streams and
// generators, so it must only be destroyed by the main thread.
struct PathRequest {
	// Higher for each request of a queue
	int64_t id = 0;
	// Higher ones start first
	int64_t priority = 0;
	Vector3 from;
	Vector3 to;
	std::shared_ptr<const VoxelData> voxel_data;
	std::shared_ptr<const PathVoxels> path_voxels;
	std::shared_ptr<const PathSearchSettings> settings;
	// Becomes invalid when the terrain is freed, or loads everything again
	std::shared_ptr<const StreamingDependency> dependency;

	// Nobody wants the result anymore
	std::atomic_bool cancelled = { false };
	// The result would be wrong, because the terrain was replaced
	std::atomic_bool outdated = { false };

	// Complete when the request has finished
	PathResult result;

	// Tells if the terrain is not the one that was meant anymore
	bool is_outdated() const;
};

// Requests of one `VoxelPathfinder`. They are owned by the queue from `add` until they are taken with `pop_finished`.
//
// The node and all tasks share it, and it keeps them independent of each other: tasks never use the node, and it lives
// until the last of them is gone. One mutex protects everything, and nothing else is locked while holding it.
class PathSearchQueue {
public:
	// Every time that many searches have started, the next one is the oldest one, no matter its priority
	static constexpr unsigned int OLDEST_FIRST_PERIOD = 8;

	// Functions for the main thread

	// IDs must be added in ascending order
	void add(UniquePtr<PathRequest> request);

	// Returns how many tasks must be scheduled now, so that up to `max_task_count` work on the requests. They are
	// already counted as running, so each of them must run.
	unsigned int begin_tasks(const unsigned int max_task_count);

	// The request will not finish. Returns false if there is no such request.
	bool cancel(const int64_t id);
	void cancel_all();

	// The terrain was replaced. All requests finish, but without the result of a search.
	void end_all();

	// Gets the request that finished first, or null
	UniquePtr<PathRequest> pop_finished();
	unsigned int get_finished_count() const;

	// Requests that were not cancelled, and not taken with `pop_finished`
	unsigned int get_pending_count() const;

	// Destroys requests that were cancelled while a task used them. Returns false if there is nothing left to wait for.
	bool clean_up();

	// Functions for tasks

	// Gets the request to work on next, or null if there is none. In that case the task is no longer counted, and must
	// end. `search` is null at first. It is taken from the queue, and given back when the task ends.
	PathRequest *begin_search(UniquePtr<PathSearch> &search);

	// The task no longer uses the request
	void end_search(PathRequest &request);

private:
	static void append(StdVector<UniquePtr<PathRequest>> &dst, StdVector<UniquePtr<PathRequest>> &src);

	BinaryMutex _mutex;
	// Sorted by ID
	StdVector<UniquePtr<PathRequest>> _waiting;
	StdVector<UniquePtr<PathRequest>> _running;
	// In the order in which signals are sent
	StdVector<UniquePtr<PathRequest>> _finished;
	StdVector<UniquePtr<PathRequest>> _discarded;
	// Kept because of their buffers, at most as many as there were tasks at once
	StdVector<UniquePtr<PathSearch>> _idle_searches;
	unsigned int _task_count = 0;
	unsigned int _max_task_count = 1;
	unsigned int _started_search_count = 0;
};

// Works on the requests of a queue until there are none left. Between parts of a search, other tasks can run.
class PathSearchTask : public IThreadedTask {
public:
	// Cells to visit until the request is checked, and until other tasks get their turn
	static constexpr unsigned int CELLS_PER_CHECK = 250;
	static constexpr unsigned int CHECKS_PER_RUN = 4;

	// Must have been counted by `PathSearchQueue::begin_tasks`
	PathSearchTask(std::shared_ptr<PathSearchQueue> queue);

	void run(ThreadedTaskContext &ctx) override;

	// `is_cancelled` is not implemented on purpose. The task would be dropped without a call of `run`, and the queue
	// would count it forever.

	const char *get_debug_name() const override {
		return "PathSearch";
	}

private:
	std::shared_ptr<PathSearchQueue> _queue;
	UniquePtr<PathSearch> _search;
	// Owned by the queue
	PathRequest *_request = nullptr;
};

} // namespace zylann::voxel

#endif // VOXEL_PATH_SEARCH_QUEUE_H
