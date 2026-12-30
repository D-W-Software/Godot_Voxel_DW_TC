#include "path_search_queue.h"
#include "../../engine/streaming_dependency.h"
#include "../../storage/voxel_data.h"
#include "../../util/errors.h"
#include "../../util/profiling.h"
#include <algorithm>
#include <utility>

namespace zylann::voxel {

namespace {

StdVector<UniquePtr<PathRequest>>::iterator find_request(
		StdVector<UniquePtr<PathRequest>> &requests,
		const int64_t id
) {
	return std::find_if(requests.begin(), requests.end(), [id](const UniquePtr<PathRequest> &request) {
		return request->id == id;
	});
}

} // namespace

bool PathRequest::is_outdated() const {
	return outdated || !dependency->valid;
}

void PathSearchQueue::append(StdVector<UniquePtr<PathRequest>> &dst, StdVector<UniquePtr<PathRequest>> &src) {
	for (UniquePtr<PathRequest> &request : src) {
		dst.push_back(std::move(request));
	}
	src.clear();
}

void PathSearchQueue::add(UniquePtr<PathRequest> request) {
	ZN_ASSERT_RETURN(request != nullptr);
	ZN_ASSERT_RETURN(request->dependency != nullptr);
	MutexLock mlock(_mutex);
	ZN_ASSERT(_waiting.size() == 0 || _waiting.back()->id < request->id);
	_waiting.push_back(std::move(request));
}

unsigned int PathSearchQueue::begin_tasks(const unsigned int max_task_count) {
	MutexLock mlock(_mutex);
	_max_task_count = max_task_count;
	if (_task_count >= max_task_count) {
		return 0;
	}
	const unsigned int count =
			std::min(max_task_count - _task_count, static_cast<unsigned int>(_waiting.size()));
	_task_count += count;
	return count;
}

bool PathSearchQueue::cancel(const int64_t id) {
	// Destroyed after unlocking
	UniquePtr<PathRequest> request;

	MutexLock mlock(_mutex);
	const auto running_it = find_request(_running, id);
	if (running_it != _running.end()) {
		return !(*running_it)->cancelled.exchange(true);
	}
	for (StdVector<UniquePtr<PathRequest>> *requests : { &_waiting, &_finished }) {
		const auto it = find_request(*requests, id);
		if (it != requests->end()) {
			request = std::move(*it);
			requests->erase(it);
			return true;
		}
	}
	return false;
}

void PathSearchQueue::cancel_all() {
	// Destroyed after unlocking
	StdVector<UniquePtr<PathRequest>> waiting;
	StdVector<UniquePtr<PathRequest>> finished;

	MutexLock mlock(_mutex);
	waiting.swap(_waiting);
	finished.swap(_finished);
	for (UniquePtr<PathRequest> &request : _running) {
		request->cancelled = true;
	}
}

void PathSearchQueue::end_all() {
	MutexLock mlock(_mutex);
	append(_finished, _waiting);
	for (UniquePtr<PathRequest> &request : _finished) {
		request->outdated = true;
	}
	for (UniquePtr<PathRequest> &request : _running) {
		request->outdated = true;
	}
}

UniquePtr<PathRequest> PathSearchQueue::pop_finished() {
	MutexLock mlock(_mutex);
	if (_finished.size() == 0) {
		return nullptr;
	}
	UniquePtr<PathRequest> request = std::move(_finished.front());
	_finished.erase(_finished.begin());
	return request;
}

unsigned int PathSearchQueue::get_finished_count() const {
	MutexLock mlock(_mutex);
	return _finished.size();
}

unsigned int PathSearchQueue::get_pending_count() const {
	MutexLock mlock(_mutex);
	unsigned int count = _waiting.size() + _finished.size();
	for (const UniquePtr<PathRequest> &request : _running) {
		if (!request->cancelled) {
			++count;
		}
	}
	return count;
}

bool PathSearchQueue::clean_up() {
	// Destroyed after unlocking
	StdVector<UniquePtr<PathRequest>> discarded;

	MutexLock mlock(_mutex);
	discarded.swap(_discarded);
	return _waiting.size() > 0 || _running.size() > 0 || _finished.size() > 0;
}

PathRequest *PathSearchQueue::begin_search(UniquePtr<PathSearch> &search) {
	MutexLock mlock(_mutex);

	if (_waiting.size() == 0 || _task_count > _max_task_count) {
		// In the same lock as the check, so a request that is added now gets a new task
		--_task_count;
		if (search != nullptr) {
			_idle_searches.push_back(std::move(search));
		}
		return nullptr;
	}

	// The first one is the oldest
	auto best_it = _waiting.begin();
	++_started_search_count;
	if (_started_search_count % OLDEST_FIRST_PERIOD != 0) {
		// Only pointers are moved around, and each search takes much longer than this, so nothing better is needed
		for (auto it = _waiting.begin(); it != _waiting.end(); ++it) {
			if ((*it)->priority > (*best_it)->priority) {
				best_it = it;
			}
		}
	}
	_running.push_back(std::move(*best_it));
	_waiting.erase(best_it);

	if (search == nullptr && _idle_searches.size() > 0) {
		search = std::move(_idle_searches.back());
		_idle_searches.pop_back();
	}
	return _running.back().get();
}

void PathSearchQueue::end_search(PathRequest &request) {
	MutexLock mlock(_mutex);
	const auto it = find_request(_running, request.id);
	ZN_ASSERT_RETURN(it != _running.end());
	StdVector<UniquePtr<PathRequest>> &dst = request.cancelled ? _discarded : _finished;
	dst.push_back(std::move(*it));
	_running.erase(it);
}

PathSearchTask::PathSearchTask(std::shared_ptr<PathSearchQueue> queue) : _queue(std::move(queue)) {}

void PathSearchTask::run(ThreadedTaskContext &ctx) {
	ZN_PROFILE_SCOPE();

	const auto must_stop = [this]() { return _request->cancelled || _request->is_outdated(); };

	if (_request == nullptr) {
		_request = _queue->begin_search(_search);
		// If the terrain is gone, the main thread can be waiting for all tasks, so don't take turns with others
		while (_request != nullptr && must_stop()) {
			_queue->end_search(*_request);
			_request = _queue->begin_search(_search);
		}
		if (_request == nullptr) {
			// The queue doesn't count this task anymore
			return;
		}
		if (_search == nullptr) {
			_search = make_unique_instance<PathSearch>();
		}
		_search->start(
				*_request->voxel_data, _request->path_voxels, *_request->settings, _request->from, _request->to
		);
	}

	for (unsigned int i = 0; i < CHECKS_PER_RUN && _search->is_running(); ++i) {
		if (must_stop()) {
			_search->cancel();
		} else {
			_search->run(CELLS_PER_CHECK);
		}
	}

	if (!_search->is_running()) {
		_request->result = std::move(_search->get_result());
		_queue->end_search(*_request);
		_request = nullptr;
	}
	ctx.status = ThreadedTaskContext::STATUS_POSTPONED;
}

} // namespace zylann::voxel
