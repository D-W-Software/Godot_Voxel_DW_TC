#include "test_path_search_queue.h"
#include "../../engine/streaming_dependency.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/pathfinding/path_search_queue.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/memory/memory.h"
#include "../../util/tasks/threaded_task_runner.h"
#include "../../util/testing/test_macros.h"
#include <memory>
#include <utility>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
// The ground is a square from -HALF_SIZE to HALF_SIZE
constexpr int HALF_SIZE = 2 * BLOCK_SIZE;

// A flat world of cubes with some walls, and a queue for searches in it
struct QueueTester {
	std::shared_ptr<VoxelData> voxel_data = make_shared_instance<VoxelData>();
	std::shared_ptr<const PathVoxels> path_voxels = build_path_voxels_of_cubes();
	std::shared_ptr<const PathSearchSettings> settings = make_shared_instance<PathSearchSettings>();
	std::shared_ptr<StreamingDependency> dependency = make_shared_instance<StreamingDependency>();
	std::shared_ptr<PathSearchQueue> queue = make_shared_instance<PathSearchQueue>();
	StdVector<IThreadedTask *> tasks;
	int64_t last_id = 0;

	QueueTester() {
		const Box3i block_box(Vector3i(-2, -1, -2), Vector3i(4, 2, 4));
		voxel_data->set_bounds(Box3i(block_box.position * BLOCK_SIZE, block_box.size * BLOCK_SIZE));
		voxel_data->set_streaming_enabled(true);
		block_box.for_each_cell([this](const Vector3i bpos) {
			std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels->create(Vector3iUtil::create(BLOCK_SIZE));
			if (bpos.y < 0) {
				voxels->fill(1, VoxelBuffer::CHANNEL_COLOR);
			}
			ZN_TEST_ASSERT(voxel_data->try_set_block(bpos, VoxelDataBlock(voxels, 0)));
		});
		// Walls with gaps
		for (int z = -HALF_SIZE; z < HALF_SIZE; ++z) {
			for (int y = 0; y < 3; ++y) {
				if (z != 20) {
					ZN_TEST_ASSERT(voxel_data->try_set_voxel(1, Vector3i(-5, y, z), VoxelBuffer::CHANNEL_COLOR));
				}
				if (z != -20) {
					ZN_TEST_ASSERT(voxel_data->try_set_voxel(1, Vector3i(5, y, z), VoxelBuffer::CHANNEL_COLOR));
				}
			}
		}
	}

	~QueueTester() {
		for (IThreadedTask *task : tasks) {
			ZN_DELETE(task);
		}
	}

	UniquePtr<PathRequest> make_request(const Vector3 from, const Vector3 to, const int64_t priority = 0) {
		UniquePtr<PathRequest> request = make_unique_instance<PathRequest>();
		++last_id;
		request->id = last_id;
		request->priority = priority;
		request->from = from;
		request->to = to;
		request->voxel_data = voxel_data;
		request->path_voxels = path_voxels;
		request->settings = settings;
		request->dependency = dependency;
		return request;
	}

	// Returns the ID
	int64_t add(const Vector3 from, const Vector3 to, const int64_t priority = 0) {
		queue->add(make_request(from, to, priority));
		return last_id;
	}

	int64_t add_short(const int64_t priority = 0) {
		return add(Vector3(0.5, 0, 0.5), Vector3(3.5, 0, 0.5), priority);
	}

	// Visits everything, because the target can't be reached
	int64_t add_long(const int64_t priority = 0) {
		return add(Vector3(0.5, 0, 0.5), Vector3(0.5, 10, 0.5), priority);
	}

	PathResult find(const Vector3 from, const Vector3 to) const {
		PathSearch search;
		search.start(*voxel_data, path_voxels, *settings, from, to);
		search.run(1 << 30);
		return search.get_result();
	}

	unsigned int begin_tasks(const unsigned int max_count) {
		const unsigned int count = queue->begin_tasks(max_count);
		for (unsigned int i = 0; i < count; ++i) {
			tasks.push_back(ZN_NEW(PathSearchTask(queue)));
		}
		return count;
	}

	// Does what a thread would do. Returns false if the task has ended.
	bool run_task(const unsigned int index) {
		ThreadedTaskContext ctx(0, TaskPriority::max());
		tasks[index]->run(ctx);
		if (ctx.status == ThreadedTaskContext::STATUS_POSTPONED) {
			return true;
		}
		ZN_TEST_ASSERT_V(ctx.status == ThreadedTaskContext::STATUS_COMPLETE, false);
		ZN_DELETE(tasks[index]);
		tasks.erase(tasks.begin() + index);
		return false;
	}

	// Returns how often it ran, including the last time, when it found nothing to do
	unsigned int run_until_end(const unsigned int index = 0) {
		unsigned int count = 1;
		while (run_task(index)) {
			++count;
			ZN_TEST_ASSERT_V(count < 10000, count);
		}
		return count;
	}

	StdVector<int64_t> pop_all_ids() {
		StdVector<int64_t> ids;
		for (UniquePtr<PathRequest> r = queue->pop_finished(); r != nullptr; r = queue->pop_finished()) {
			ids.push_back(r->id);
		}
		return ids;
	}

	bool is_unused() {
		return tasks.size() == 0 && !queue->clean_up() && queue->get_pending_count() == 0 &&
				queue->get_finished_count() == 0 && voxel_data.use_count() == 1;
	}
};

bool is_same_result(const PathResult &a, const PathResult &b) {
	if (a.status != b.status || a.cost != b.cost || a.visited_cell_count != b.visited_cell_count ||
		a.searched_box != b.searched_box || a.path_box != b.path_box || a.points.size() != b.points.size()) {
		return false;
	}
	for (size_t i = 0; i < a.points.size(); ++i) {
		if (a.points[i].cell.position != b.points[i].cell.position) {
			return false;
		}
	}
	return true;
}

} // namespace

void test_path_search_queue_order() {
	QueueTester t;
	// Higher priorities first, equal ones in the order of the requests. The 8th and 16th are the oldest ones instead.
	const StdVector<int64_t> priorities = { -5, 0, 3, 0, 7, 3, -5, 7, 1ll << 40, -(1ll << 40), 0, 0, 0, 0, 0, 0, 0 };
	for (const int64_t priority : priorities) {
		t.add_short(priority);
	}
	const StdVector<int64_t> expected_ids = { 9, 5, 8, 3, 6, 2, 4, 1, 11, 12, 13, 14, 15, 16, 17, 7, 10 };
	ZN_TEST_ASSERT(t.begin_tasks(1) == 1);
	ZN_TEST_ASSERT(t.queue->get_pending_count() == priorities.size());
	// Each short search takes one part, then the task finds nothing
	ZN_TEST_ASSERT(t.run_until_end() == priorities.size() + 1);
	ZN_TEST_ASSERT(t.queue->get_pending_count() == priorities.size());
	ZN_TEST_ASSERT(t.queue->get_finished_count() == priorities.size());
	ZN_TEST_ASSERT(t.pop_all_ids() == expected_ids);

	// Priorities count for requests that come later too
	t.add_short(1);
	const int64_t low_id = t.add_short(0);
	t.begin_tasks(1);
	t.run_task(0);
	const int64_t high_id = t.add_short(1);
	t.run_until_end();
	ZN_TEST_ASSERT(t.pop_all_ids() == StdVector<int64_t>({ low_id - 1, high_id, low_id }));
	ZN_TEST_ASSERT(t.is_unused());
}

// If there is always something more important, the others are still done
void test_path_search_queue_low_priorities() {
	QueueTester t;
	StdVector<int64_t> low_ids;
	for (int i = 0; i < 5; ++i) {
		low_ids.push_back(t.add_short(-1));
	}
	t.add_short(1);
	t.begin_tasks(1);
	StdVector<int64_t> finished_low_ids;
	for (unsigned int i = 0; i < low_ids.size() * PathSearchQueue::OLDEST_FIRST_PERIOD; ++i) {
		// Always 2 more important ones, and they are never the oldest ones
		t.add_short(1);
		ZN_TEST_ASSERT(t.run_task(0));
		for (const int64_t id : t.pop_all_ids()) {
			if (id <= low_ids.back()) {
				finished_low_ids.push_back(id);
			}
		}
	}
	ZN_TEST_ASSERT(finished_low_ids == low_ids);
	t.queue->cancel_all();
	t.run_until_end();
	ZN_TEST_ASSERT(t.is_unused());
}

// Searches in parts give the same results, and don't run for too long at once
void test_path_search_queue_parts() {
	QueueTester t;
	const Vector3 from(0.5, 0, 0.5);
	const StdVector<Vector3> targets = {
		Vector3(3.5, 0, 0.5), // Near
		Vector3(-20.5, 0, -20.5), // Through one gap
		Vector3(0.5, 10, 0.5), // In the air
		Vector3(1000, 0, 0), // Too far
	};
	constexpr unsigned int CELLS_PER_RUN = PathSearchTask::CELLS_PER_CHECK * PathSearchTask::CHECKS_PER_RUN;
	unsigned int max_run_count = 0;
	// Twice, because buffers are used again
	for (unsigned int i = 0; i < 2 * targets.size(); ++i) {
		const Vector3 to = targets[i % targets.size()];
		const PathResult expected_result = t.find(from, to);
		t.add(from, to);
		ZN_TEST_ASSERT(t.begin_tasks(1) == 1);
		const unsigned int run_count = t.run_until_end() - 1;
		max_run_count = math::max(max_run_count, run_count);
		ZN_TEST_ASSERT(run_count >= expected_result.visited_cell_count / CELLS_PER_RUN);
		ZN_TEST_ASSERT(run_count <= expected_result.visited_cell_count / CELLS_PER_RUN + 1);
		const UniquePtr<PathRequest> request = t.queue->pop_finished();
		ZN_TEST_ASSERT(request != nullptr && !request->is_outdated());
		ZN_TEST_ASSERT(is_same_result(request->result, expected_result));
	}
	ZN_TEST_ASSERT(max_run_count >= 3);

	// Without a place to start
	t.add(Vector3(0.5, 10, 0.5), from);
	t.begin_tasks(1);
	t.run_until_end();
	const UniquePtr<PathRequest> request = t.queue->pop_finished();
	ZN_TEST_ASSERT(request != nullptr && request->result.status == PathResult::STATUS_NO_START);
}

void test_path_search_queue_cancel() {
	QueueTester t;
	PathSearchQueue &queue = *t.queue;
	ZN_TEST_ASSERT(!queue.cancel(0) && !queue.cancel(1) && !queue.cancel(-1));
	queue.cancel_all();

	// Waiting
	const int64_t first_id = t.add_short();
	const int64_t second_id = t.add_short();
	ZN_TEST_ASSERT(queue.cancel(first_id) && !queue.cancel(first_id) && queue.get_pending_count() == 1);
	t.begin_tasks(1);
	t.run_until_end();
	// Finished
	ZN_TEST_ASSERT(queue.get_finished_count() == 1 && queue.get_pending_count() == 1);
	ZN_TEST_ASSERT(queue.cancel(second_id) && !queue.cancel(second_id));
	ZN_TEST_ASSERT(t.is_unused());

	// Running
	const int64_t long_id = t.add_long();
	const int64_t other_id = t.add_short();
	t.begin_tasks(1);
	ZN_TEST_ASSERT(t.run_task(0) && queue.get_finished_count() == 0);
	ZN_TEST_ASSERT(queue.cancel(long_id) && !queue.cancel(long_id) && queue.get_pending_count() == 1);
	ZN_TEST_ASSERT(t.run_task(0) && queue.get_finished_count() == 0);
	// It has stopped, but it is only destroyed by the main thread
	ZN_TEST_ASSERT(t.voxel_data.use_count() == 3);
	ZN_TEST_ASSERT(queue.clean_up() && t.voxel_data.use_count() == 2);
	ZN_TEST_ASSERT(t.run_until_end() == 2);
	ZN_TEST_ASSERT(t.pop_all_ids() == StdVector<int64_t>({ other_id }));
	ZN_TEST_ASSERT(!queue.cancel(other_id));

	// One in each state
	t.add_short();
	t.add_long();
	t.add_short();
	t.begin_tasks(1);
	t.run_task(0);
	t.run_task(0);
	ZN_TEST_ASSERT(queue.get_pending_count() == 3 && queue.get_finished_count() == 1);
	queue.cancel_all();
	ZN_TEST_ASSERT(queue.get_pending_count() == 0 && queue.get_finished_count() == 0);
	// One run stops the search, the next one ends the task
	ZN_TEST_ASSERT(t.run_until_end() == 2);
	ZN_TEST_ASSERT(t.is_unused());

	// The node drops the queue while a task uses it
	t.add_long();
	t.begin_tasks(1);
	t.run_task(0);
	const std::weak_ptr<PathSearchQueue> weak_queue = t.queue;
	queue.cancel_all();
	t.queue = make_shared_instance<PathSearchQueue>();
	ZN_TEST_ASSERT(!weak_queue.expired());
	t.run_until_end();
	ZN_TEST_ASSERT(weak_queue.expired() && t.is_unused());
}

// When the terrain is freed or loads everything again, all requests finish at once
void test_path_search_queue_replaced_terrain() {
	QueueTester t;
	for (const bool is_told_by_node : { false, true }) {
		// Finished, running and waiting
		t.add_short();
		t.add_long();
		for (int i = 0; i < 20; ++i) {
			t.add_long();
		}
		t.begin_tasks(1);
		t.run_task(0);
		t.run_task(0);
		ZN_TEST_ASSERT(t.queue->get_finished_count() == 1);

		std::shared_ptr<StreamingDependency> old_dependency = t.dependency;
		if (is_told_by_node) {
			t.queue->end_all();
			ZN_TEST_ASSERT(t.queue->get_finished_count() == 21 && t.queue->get_pending_count() == 22);
			ZN_TEST_ASSERT(old_dependency->valid);
		} else {
			// Tasks notice it themselves, because the main thread can be waiting for them
			StreamingDependency::reset(t.dependency, Ref<VoxelStream>(), Ref<VoxelGenerator>());
			ZN_TEST_ASSERT(!old_dependency->valid);
			ZN_TEST_ASSERT(t.run_task(0) && t.queue->get_finished_count() == 2);
			ZN_TEST_ASSERT(!t.run_task(0) && t.queue->get_finished_count() == 22);
			t.begin_tasks(1);
		}

		// Requests in the new terrain are not affected
		const int64_t new_id = t.add_short();
		t.begin_tasks(1);
		t.run_until_end();
		ZN_TEST_ASSERT(t.queue->get_finished_count() == 23);
		for (int i = 0; i < 22; ++i) {
			const UniquePtr<PathRequest> request = t.queue->pop_finished();
			ZN_TEST_ASSERT(request != nullptr && request->is_outdated() && request->id < new_id);
		}
		const UniquePtr<PathRequest> request = t.queue->pop_finished();
		ZN_TEST_ASSERT(request != nullptr && !request->is_outdated() && request->id == new_id);
		ZN_TEST_ASSERT(request->result.status == PathResult::STATUS_FOUND);
	}
	ZN_TEST_ASSERT(t.is_unused());
}

void test_path_search_queue_task_count() {
	QueueTester t;
	ZN_TEST_ASSERT(t.begin_tasks(4) == 0);
	t.add_long();
	ZN_TEST_ASSERT(t.begin_tasks(4) == 1);
	for (int i = 0; i < 9; ++i) {
		t.add_long();
	}
	ZN_TEST_ASSERT(t.begin_tasks(4) == 3 && t.begin_tasks(4) == 0);
	for (unsigned int i = 0; i < 4; ++i) {
		ZN_TEST_ASSERT(t.run_task(i));
	}
	// With a lower limit, tasks finish what they have begun
	ZN_TEST_ASSERT(t.begin_tasks(1) == 0);
	for (unsigned int i = 4; i-- > 1;) {
		t.run_until_end(i);
	}
	ZN_TEST_ASSERT(t.queue->get_finished_count() == 3);
	ZN_TEST_ASSERT(t.begin_tasks(1) == 0);
	ZN_TEST_ASSERT(t.begin_tasks(2) == 1);
	t.run_until_end(1);
	t.run_until_end(0);
	ZN_TEST_ASSERT(t.queue->get_finished_count() == 10);
	t.pop_all_ids();
	ZN_TEST_ASSERT(t.is_unused());

	// All of them are counted out, however they ended
	for (int i = 0; i < 4; ++i) {
		t.add_long();
	}
	ZN_TEST_ASSERT(t.begin_tasks(4) == 4);
	t.run_task(0);
	t.queue->cancel_all();
	while (t.tasks.size() > 0) {
		t.run_until_end();
	}
	for (int i = 0; i < 4; ++i) {
		t.add_long();
	}
	ZN_TEST_ASSERT(t.begin_tasks(4) == 4);
	t.dependency->valid = false;
	while (t.tasks.size() > 0) {
		t.run_until_end();
	}
	t.dependency->valid = true;
	t.pop_all_ids();
	t.add_long();
	t.add_long();
	ZN_TEST_ASSERT(t.begin_tasks(1) == 1);
}

// Requests, cancels and replaces the terrain while several threads search
void test_path_search_queue_threads() {
	QueueTester t;
	RandomPCG rng;
	rng.seed(131);

	struct Case {
		Vector3 from;
		Vector3 to;
		PathResult expected_result;
	};
	StdVector<Case> cases;
	for (int i = 0; i < 20; ++i) {
		const auto get_random_position = [&rng]() {
			return Vector3(
					static_cast<int>(rng.rand(2 * HALF_SIZE)) - HALF_SIZE + 0.5,
					rng.rand(8) == 0 ? 8 : 0,
					static_cast<int>(rng.rand(2 * HALF_SIZE)) - HALF_SIZE + 0.5
			);
		};
		Case c;
		c.from = get_random_position();
		c.to = get_random_position();
		c.expected_result = t.find(c.from, c.to);
		cases.push_back(c);
	}

	ThreadedTaskRunner runner;
	runner.set_name("Path search test");
	runner.set_thread_count(4);

	StdUnorderedMap<int64_t, unsigned int> pending_cases;
	StdVector<int64_t> ids;
	unsigned int search_count = 0;
	unsigned int outdated_count = 0;
	constexpr unsigned int STEP_COUNT = 3000;

	// It ends when everything is done, which takes some more steps
	for (unsigned int step = 0; step < STEP_COUNT || t.queue->get_pending_count() > 0; ++step) {
		const uint32_t action = step < STEP_COUNT ? rng.rand(100) : 99;
		if (action < 40) {
			const unsigned int case_index = rng.rand(cases.size());
			ids.push_back(t.add(cases[case_index].from, cases[case_index].to, rng.rand(3)));
			pending_cases[ids.back()] = case_index;
		} else if (action < 50 && ids.size() > 0) {
			// Mostly one of the last ones, because older ones have finished
			const int64_t id = ids[ids.size() - 1 - rng.rand(math::min<size_t>(ids.size(), 20))];
			ZN_TEST_ASSERT(t.queue->cancel(id) == (pending_cases.erase(id) == 1));
		} else if (action == 50) {
			t.queue->cancel_all();
			pending_cases.clear();
		} else if (action == 51) {
			StreamingDependency::reset(t.dependency, Ref<VoxelStream>(), Ref<VoxelGenerator>());
		} else if (action == 52) {
			t.queue->end_all();
		} else {
			UniquePtr<PathRequest> request = t.queue->pop_finished();
			if (request != nullptr) {
				const auto it = pending_cases.find(request->id);
				ZN_TEST_ASSERT(it != pending_cases.end());
				if (request->is_outdated()) {
					++outdated_count;
				} else {
					ZN_TEST_ASSERT(is_same_result(request->result, cases[it->second].expected_result));
					++search_count;
				}
				pending_cases.erase(it);
			} else {
				Thread::sleep_usec(100);
			}
		}
		ZN_TEST_ASSERT(t.queue->get_pending_count() == pending_cases.size());
		t.begin_tasks(1 + step / 100 % 4);
		for (IThreadedTask *task : t.tasks) {
			runner.enqueue(task, false);
		}
		t.tasks.clear();
	}
	ZN_TEST_ASSERT(pending_cases.size() == 0);
	ZN_TEST_ASSERT(search_count > 100 && outdated_count > 0);

	runner.wait_for_all_tasks();
	runner.dequeue_completed_tasks([](IThreadedTask *task) { ZN_DELETE(task); });
	ZN_TEST_ASSERT(t.is_unused());
}

// Searches that end at once, so that threads and the main thread use the queue at the same time as often as possible
void test_path_search_queue_threads_short() {
	QueueTester t;
	ThreadedTaskRunner runner;
	runner.set_name("Path search test");
	runner.set_thread_count(4);
	constexpr unsigned int REQUEST_COUNT = 20000;
	constexpr unsigned int MAX_TASK_COUNT = 4;

	unsigned int added_count = 0;
	unsigned int finished_count = 0;
	for (unsigned int step = 0; finished_count < REQUEST_COUNT; ++step) {
		// With one at a time, tasks end while the next ones begin. With more, they take requests at the same time.
		const bool is_one_at_a_time = added_count % 2000 < 1000;
		const unsigned int max_pending_count = is_one_at_a_time ? 1 : 8;
		if (added_count < REQUEST_COUNT && t.queue->get_pending_count() < max_pending_count) {
			// There is no place to start in the air
			t.add(Vector3(0.5, 10, 0.5), Vector3(0.5, 0, 0.5));
			++added_count;
		}
		if (!is_one_at_a_time) {
			// There is no such request, but this looks at all of them
			ZN_TEST_ASSERT(!t.queue->cancel(0));
			if (step % 4 == 0 && t.queue->cancel(t.last_id)) {
				++finished_count;
			}
			if (step % 4 == 2) {
				t.queue->end_all();
			}
			t.queue->clean_up();
		}
		if (t.queue->pop_finished() != nullptr) {
			++finished_count;
		}
		t.begin_tasks(MAX_TASK_COUNT);
		for (IThreadedTask *task : t.tasks) {
			runner.enqueue(task, false);
		}
		t.tasks.clear();
	}
	runner.wait_for_all_tasks();
	runner.dequeue_completed_tasks([](IThreadedTask *task) { ZN_DELETE(task); });
	ZN_TEST_ASSERT(t.is_unused());

	// No task is still counted, or was counted out twice
	for (unsigned int i = 0; i < 2 * MAX_TASK_COUNT; ++i) {
		t.add_short();
	}
	ZN_TEST_ASSERT(t.begin_tasks(MAX_TASK_COUNT) == MAX_TASK_COUNT);
}

} // namespace zylann::voxel::tests
