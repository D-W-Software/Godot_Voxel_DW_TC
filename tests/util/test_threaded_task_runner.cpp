#include "test_threaded_task_runner.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/time.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/io/log.h"
#include "../../util/io/std_string_text_writer.h"
#include "../../util/math/vector3i.h"
#include "../../util/memory/memory.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "../../util/tasks/threaded_task_runner.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/mutex.h"
#include "../../util/thread/semaphore.h"
#include "../../util/thread/thread.h"

#include <atomic>
#include <thread>

// #define VOXEL_TEST_TASK_POSTPONING_DUMP_EVENTS
#ifdef VOXEL_TEST_TASK_POSTPONING_DUMP_EVENTS
#include <fstream>
#endif

namespace zylann::tests {

void test_threaded_task_runner_misc() {
	static const uint32_t task_duration_usec = 100'000;

	struct TaskCounter {
		std::atomic_uint32_t max_count = { 0 };
		std::atomic_uint32_t current_count = { 0 };
		std::atomic_uint32_t completed_count = { 0 };

		void reset() {
			max_count = 0;
			current_count = 0;
			completed_count = 0;
		}
	};

	class TestTask : public IThreadedTask {
	public:
		std::shared_ptr<TaskCounter> counter;
		bool completed = false;

		TestTask(std::shared_ptr<TaskCounter> p_counter) : counter(p_counter) {}

		void run(ThreadedTaskContext &ctx) override {
			ZN_PROFILE_SCOPE();
			ZN_ASSERT(counter != nullptr);

			++counter->current_count;

			// Update maximum count
			// https://stackoverflow.com/questions/16190078/how-to-atomically-update-a-maximum-value
			unsigned int current_count = counter->current_count;
			unsigned int prev_max = counter->max_count;
			while (prev_max < current_count && !counter->max_count.compare_exchange_weak(prev_max, current_count)) {
				current_count = counter->current_count;
			}

			Thread::sleep_usec(task_duration_usec);

			--counter->current_count;
			++counter->completed_count;
			completed = true;
		}

		void apply_result() override {
			ZN_TEST_ASSERT(completed);
		}
	};

	struct L {
		static void dequeue_tasks(ThreadedTaskRunner &runner) {
			runner.dequeue_completed_tasks([](IThreadedTask *task) {
				ZN_ASSERT(task != nullptr);
				task->apply_result();
				ZN_DELETE(task);
			});
		}
	};

	const unsigned int test_thread_count = 4;
	const unsigned int hw_concurrency = Thread::get_hardware_concurrency();
	if (hw_concurrency < test_thread_count) {
		ZN_PRINT_WARNING(format(
				"Hardware concurrency is {}, smaller than test requirement {}", test_thread_count, hw_concurrency
		));
	}

	std::shared_ptr<TaskCounter> parallel_counter = make_unique_instance<TaskCounter>();
	std::shared_ptr<TaskCounter> serial_counter = make_unique_instance<TaskCounter>();

	ThreadedTaskRunner runner;
	runner.set_thread_count(test_thread_count);
	runner.set_name("Test");

	// Parallel tasks only

	for (unsigned int i = 0; i < 16; ++i) {
		TestTask *task = ZN_NEW(TestTask(parallel_counter));
		runner.enqueue(task, false);
	}

	runner.wait_for_all_tasks();
	L::dequeue_tasks(runner);
	ZN_TEST_ASSERT(parallel_counter->completed_count == 16);
	ZN_TEST_ASSERT(parallel_counter->max_count <= test_thread_count);
	ZN_TEST_ASSERT(parallel_counter->current_count == 0);

	// Serial tasks only

	for (unsigned int i = 0; i < 16; ++i) {
		TestTask *task = ZN_NEW(TestTask(serial_counter));
		runner.enqueue(task, true);
	}

	runner.wait_for_all_tasks();
	L::dequeue_tasks(runner);
	ZN_TEST_ASSERT(serial_counter->completed_count == 16);
	ZN_TEST_ASSERT(serial_counter->max_count == 1);
	ZN_TEST_ASSERT(serial_counter->current_count == 0);

	// Interleaved

	parallel_counter->reset();
	serial_counter->reset();

	for (unsigned int i = 0; i < 32; ++i) {
		if ((i & 1) == 0) {
			TestTask *task = ZN_NEW(TestTask(parallel_counter));
			runner.enqueue(task, false);
		} else {
			TestTask *task = ZN_NEW(TestTask(serial_counter));
			runner.enqueue(task, true);
		}
	}

	runner.wait_for_all_tasks();
	L::dequeue_tasks(runner);
	ZN_TEST_ASSERT(parallel_counter->completed_count == 16);
	ZN_TEST_ASSERT(parallel_counter->max_count <= test_thread_count);
	ZN_TEST_ASSERT(parallel_counter->current_count == 0);
	ZN_TEST_ASSERT(serial_counter->completed_count == 16);
	ZN_TEST_ASSERT(serial_counter->max_count == 1);
	ZN_TEST_ASSERT(serial_counter->current_count == 0);
}

void test_threaded_task_runner_debug_names() {
	class NamedTestTask1 : public IThreadedTask {
	public:
		unsigned int sleep_amount_usec;

		NamedTestTask1(int p_sleep_amount_usec) : sleep_amount_usec(p_sleep_amount_usec) {}

		void run(ThreadedTaskContext &ctx) override {
			ZN_PROFILE_SCOPE();
			Thread::sleep_usec(sleep_amount_usec);
		}

		const char *get_debug_name() const override {
			return "NamedTestTask1";
		}
	};

	class NamedTestTask2 : public IThreadedTask {
	public:
		unsigned int sleep_amount_usec;

		NamedTestTask2(int p_sleep_amount_usec) : sleep_amount_usec(p_sleep_amount_usec) {}

		void run(ThreadedTaskContext &ctx) override {
			ZN_PROFILE_SCOPE();
			Thread::sleep_usec(sleep_amount_usec);
		}

		const char *get_debug_name() const override {
			return "NamedTestTask2";
		}
	};

	struct L {
		static void dequeue_tasks(ThreadedTaskRunner &runner, unsigned int &r_in_flight_count) {
			runner.dequeue_completed_tasks([&r_in_flight_count](IThreadedTask *task) {
				ZN_ASSERT(task != nullptr);
				task->apply_result();
				ZN_DELETE(task);
				ZN_ASSERT(r_in_flight_count > 0);
				--r_in_flight_count;
			});
		}
	};

	const unsigned int test_thread_count = 4;
	const unsigned int hw_concurrency = Thread::get_hardware_concurrency();
	if (hw_concurrency < test_thread_count) {
		ZN_PRINT_WARNING(format(
				"Hardware concurrency is {}, smaller than test requirement {}", test_thread_count, hw_concurrency
		));
	}

	ThreadedTaskRunner runner;
	runner.set_thread_count(test_thread_count);
	runner.set_name("Test");

	const uint64_t time_before = Time::get_singleton()->get_ticks_msec();

	unsigned int in_flight_count = 0;

	StdUnorderedMap<StdString, int> name_counts;

	while (Time::get_singleton()->get_ticks_msec() - time_before < 5000) {
		ZN_PROFILE_SCOPE();

		// Saturate task queue so a bunch should be running while we query their names
		while (in_flight_count < 5000) {
			for (unsigned int i = 0; i < 1000; ++i) {
				if ((i % 3) != 0) {
					NamedTestTask1 *task = ZN_NEW(NamedTestTask1(100 + i % 11));
					runner.enqueue(task, false);
				} else {
					NamedTestTask2 *task = ZN_NEW(NamedTestTask2(60 + i % 7));
					runner.enqueue(task, true);
				}
				++in_flight_count;
			}
		}

		// Get debug task names
		FixedArray<const char *, ThreadedTaskRunner::MAX_THREADS> active_task_names;
		fill(active_task_names, (const char *)nullptr);
		for (unsigned int i = 0; i < test_thread_count; ++i) {
			active_task_names[i] = runner.get_thread_debug_task_name(i);
		}

		// Put task names into an array
		StdVector<StdString> task_names;
		task_names.resize(test_thread_count);
		for (unsigned int i = 0; i < active_task_names.size(); ++i) {
			const char *name = active_task_names[i];
			if (name != nullptr) {
				task_names[i] = name;
			}
		}

		// Count names
		for (unsigned int i = 0; i < task_names.size(); ++i) {
			const StdString &name = task_names[i];
			auto it = name_counts.find(name);
			if (it == name_counts.end()) {
				name_counts.insert({ name, 0 });
			} else {
				it->second++;
			}
		}

		L::dequeue_tasks(runner, in_flight_count);

		OS::get_singleton()->delay_usec(10'000);
	}

	runner.wait_for_all_tasks();
	L::dequeue_tasks(runner, in_flight_count);

	// Print how many times each name came up.
	// Doing this to check if the test runs as expected and to prevent compiler optimization on getting the names
	StdStringTextWriter ss;
	for (auto it = name_counts.begin(); it != name_counts.end(); ++it) {
		ss << it->first << ": " << it->second << "; ";
	}
	print_line(ss.get_written());
}

// Every pushed task must get a thread as long as one is free, also if threads wake up while another thread uses the
// queue of new tasks (by pushing a task, or in `wait_for_all_tasks`).
void test_threaded_task_runner_wake_up() {
	static const uint32_t thread_count = 4;
	// Only reached if a task or a wait is stuck, which would otherwise last forever.
	static const uint64_t stuck_time_msec = 30'000;

	struct Round {
		uint32_t task_count = 0;
		std::atomic_uint32_t started_count = { 0 };
		std::atomic_uint32_t finished_count = { 0 };
		Semaphore all_started;
	};

	// Finishes only when all tasks of the round have started, so each of them needs its own thread.
	class MeetingTask : public IThreadedTask {
	public:
		Round &round;

		MeetingTask(Round &p_round) : round(p_round) {}

		void run(ThreadedTaskContext &ctx) override {
			if (++round.started_count == round.task_count) {
				for (uint32_t i = 0; i < round.task_count; ++i) {
					round.all_started.post();
				}
			}
			round.all_started.wait();
			++round.finished_count;
		}
	};

	struct Waiter {
		ThreadedTaskRunner &runner;
		std::atomic_bool stop_requested = { false };
		std::atomic_bool stopped = { false };

		Waiter(ThreadedTaskRunner &p_runner) : runner(p_runner) {}

		static void thread_func(void *p_userdata) {
			Waiter &self = *static_cast<Waiter *>(p_userdata);
			while (!self.stop_requested) {
				self.runner.wait_for_all_tasks();
			}
			self.stopped = true;
		}
	};

	struct L {
		static bool is_stuck(uint64_t time_before) {
			return Time::get_singleton()->get_ticks_msec() - time_before > stuck_time_msec;
		}

		static bool are_all_threads_sleeping(const ThreadedTaskRunner &runner) {
			for (uint32_t i = 0; i < runner.get_thread_count(); ++i) {
				if (runner.get_thread_debug_state(i) != ThreadedTaskRunner::STATE_WAITING) {
					return false;
				}
			}
			return true;
		}

		static void run_rounds(uint32_t tasks_per_round, uint32_t round_count) {
			Round round;
			round.task_count = tasks_per_round;

			ThreadedTaskRunner runner;
			runner.set_name("Test");
			runner.set_thread_count(thread_count);

			Waiter waiter(runner);
			Thread waiter_thread;
			waiter_thread.start(Waiter::thread_func, &waiter);

			uint32_t dequeued_count = 0;

			for (uint32_t round_index = 0; round_index < round_count; ++round_index) {
				round.started_count = 0;
				round.finished_count = 0;

				for (uint32_t i = 0; i < tasks_per_round; ++i) {
					runner.enqueue(ZN_NEW(MeetingTask(round)), false);
				}

				const uint64_t time_before = Time::get_singleton()->get_ticks_msec();
				while (round.finished_count != tasks_per_round) {
					ZN_TEST_ASSERT_MSG(!is_stuck(time_before), "A task does not get a thread");
					std::this_thread::yield();
				}

				dequeue_tasks(runner, dequeued_count);
			}

			waiter.stop_requested = true;
			const uint64_t wait_time_before = Time::get_singleton()->get_ticks_msec();
			while (!waiter.stopped) {
				ZN_TEST_ASSERT_MSG(!is_stuck(wait_time_before), "Waiting for all tasks does not end");
				Thread::sleep_usec(1000);
			}
			waiter_thread.wait_to_finish();

			// Threads must not keep looking for tasks when there are none.
			const uint64_t sleep_time_before = Time::get_singleton()->get_ticks_msec();
			while (!are_all_threads_sleeping(runner)) {
				ZN_TEST_ASSERT_MSG(!is_stuck(sleep_time_before), "Threads without work do not sleep");
				Thread::sleep_usec(1000);
			}

			// No thread works anymore, so all tasks have been given back
			dequeue_tasks(runner, dequeued_count);
			ZN_TEST_ASSERT(dequeued_count == round_count * tasks_per_round);
		}

		static void dequeue_tasks(ThreadedTaskRunner &runner, uint32_t &r_count) {
			runner.dequeue_completed_tasks([&r_count](IThreadedTask *task) {
				ZN_DELETE(task);
				++r_count;
			});
		}
	};

	// Threads wake up while more tasks are pushed
	L::run_rounds(thread_count, 10'000);
	// Threads wake up for a single task, which only `wait_for_all_tasks` can disturb
	L::run_rounds(1, 50'000);
}

// Threads that fail to start must be reported, and `wait_for_all_tasks` must not wait for them.
void test_threaded_task_runner_failed_thread_start() {
	class CountingTask : public IThreadedTask {
	public:
		std::atomic_uint32_t &run_count;

		CountingTask(std::atomic_uint32_t &p_run_count) : run_count(p_run_count) {}

		void run(ThreadedTaskContext &ctx) override {
			++run_count;
		}
	};

	struct Waiter {
		ThreadedTaskRunner &runner;
		std::atomic_bool stopped = { false };

		Waiter(ThreadedTaskRunner &p_runner) : runner(p_runner) {}

		static void thread_func(void *p_userdata) {
			Waiter &self = *static_cast<Waiter *>(p_userdata);
			self.runner.wait_for_all_tasks();
			self.stopped = true;
		}
	};

	struct L {
		static void enqueue_tasks(ThreadedTaskRunner &runner, uint32_t count, std::atomic_uint32_t &run_count) {
			for (uint32_t i = 0; i < count; ++i) {
				runner.enqueue(ZN_NEW(CountingTask(run_count)), false);
			}
		}

		// Waits from another thread, so that an endless wait fails the test instead of blocking it. The time limit only
		// matters in that case.
		static void wait_for_all_tasks(ThreadedTaskRunner &runner) {
			Waiter waiter(runner);
			Thread waiter_thread;
			waiter_thread.start(Waiter::thread_func, &waiter);

			const uint64_t time_before = Time::get_singleton()->get_ticks_msec();
			while (!waiter.stopped) {
				ZN_TEST_ASSERT_MSG(
						Time::get_singleton()->get_ticks_msec() - time_before < 60'000,
						"Waiting for all tasks does not end"
				);
				Thread::sleep_usec(1000);
			}
			waiter_thread.wait_to_finish();
		}

		static uint32_t dequeue_tasks(ThreadedTaskRunner &runner) {
			uint32_t count = 0;
			runner.dequeue_completed_tasks([&count](IThreadedTask *task) {
				ZN_DELETE(task);
				++count;
			});
			return count;
		}
	};

	const uint32_t thread_count = 4;
	const uint32_t task_count = 100;

	ThreadedTaskRunner runner;
	runner.set_name("Failed start test");

	// The other threads run all tasks
	{
		std::atomic_uint32_t run_count = { 0 };
		Thread::testing_fail_next_starts(1);
		runner.set_thread_count(thread_count);
		L::enqueue_tasks(runner, task_count, run_count);
		L::wait_for_all_tasks(runner);
		ZN_TEST_ASSERT(run_count == task_count);
		ZN_TEST_ASSERT(L::dequeue_tasks(runner) == task_count);
	}

	// Without any thread, tasks stay in the queue until there are threads again
	{
		std::atomic_uint32_t run_count = { 0 };
		Thread::testing_fail_next_starts(thread_count);
		runner.set_thread_count(thread_count);
		// Nothing to do
		L::wait_for_all_tasks(runner);
		L::enqueue_tasks(runner, task_count, run_count);
		L::wait_for_all_tasks(runner);
		ZN_TEST_ASSERT(run_count == 0);
		ZN_TEST_ASSERT(L::dequeue_tasks(runner) == 0);

		runner.set_thread_count(thread_count);
		L::wait_for_all_tasks(runner);
		ZN_TEST_ASSERT(run_count == task_count);
		ZN_TEST_ASSERT(L::dequeue_tasks(runner) == task_count);
	}
}

namespace {

// Makes a task move from the last thread to the first one while `wait_for_all_tasks` looks at the threads: after it saw
// that the first one waits, and before it looks at the last one. There are two threads.
class MovingTaskTester {
public:
	enum Mode { //
		// The task in the last thread adds another one, which the first thread takes
		MODE_ADDED,
		// The task in the last thread is postponed, and the first thread takes it. No task is added.
		MODE_POSTPONED
	};

	MovingTaskTester(Mode p_mode) : _mode(p_mode) {}

	void run() {
		_runner.set_name("Moving task test");
		_runner.set_thread_count(LAST_THREAD + 1);
		_runner.testing_set_wait_callback(on_look_at_thread, this);

		// Each of them needs its own thread
		_runner.enqueue(ZN_NEW(HoldingTask(*this)), false);
		_runner.enqueue(ZN_NEW(HoldingTask(*this)), false);

		_runner.wait_for_all_tasks();

		ZN_TEST_ASSERT_MSG(_moved, "The test did not make the task move");
		ZN_TEST_ASSERT_MSG(_moved_task_ended, "Waiting for all tasks ended while a task was running");

		const uint32_t expected_task_count = _mode == MODE_ADDED ? 3 : 4;
		uint32_t task_count = 0;
		_runner.dequeue_completed_tasks([&task_count](IThreadedTask *task) {
			ZN_DELETE(task);
			++task_count;
		});
		ZN_TEST_ASSERT(task_count == expected_task_count);
	}

private:
	static const uint32_t FIRST_THREAD = 0;
	static const uint32_t LAST_THREAD = 1;

	// Keeps both threads busy until they are ready. Then the first thread has nothing to do anymore.
	class HoldingTask : public IThreadedTask {
	public:
		MovingTaskTester &tester;

		HoldingTask(MovingTaskTester &p_tester) : tester(p_tester) {}

		void run(ThreadedTaskContext &ctx) override {
			++tester._held_thread_count;
			wait_until([this]() { return tester._held_thread_count == 2; });

			if (ctx.thread_index == FIRST_THREAD) {
				wait_until([this]() { return tester._last_thread_ready.load(); });

			} else if (tester._mode == MODE_ADDED) {
				tester._last_thread_ready = true;
				wait_until([this]() { return tester._move_requested.load(); });
				tester._runner.enqueue(ZN_NEW(MovingTask(tester)), false);
				wait_until([this]() { return tester._moved_task_started.load(); });

			} else {
				tester._runner.enqueue(ZN_NEW(CompanionTask(tester)), false);
			}
		}
	};

	// Postponed until the moving task got its new thread. A thread only takes one postponed task at a time, so while
	// the last thread runs this one, the first thread can take the other.
	class CompanionTask : public IThreadedTask {
	public:
		MovingTaskTester &tester;
		bool added_moving_task = false;

		CompanionTask(MovingTaskTester &p_tester) : tester(p_tester) {}

		void run(ThreadedTaskContext &ctx) override {
			if (!added_moving_task) {
				added_moving_task = true;
				tester._runner.enqueue(ZN_NEW(MovingTask(tester)), false);
			}
			if (!tester._moved_task_started) {
				ctx.status = ThreadedTaskContext::STATUS_POSTPONED;
			}
		}
	};

	class MovingTask : public IThreadedTask {
	public:
		MovingTaskTester &tester;

		MovingTask(MovingTaskTester &p_tester) : tester(p_tester) {}

		void run(ThreadedTaskContext &ctx) override {
			if (tester._mode == MODE_POSTPONED) {
				// The last thread has the companion too, so there is no task in any queue now
				tester._last_thread_ready = true;
				wait_until([this]() { return tester._move_requested.load(); });

				if (ctx.thread_index != FIRST_THREAD) {
					ctx.status = ThreadedTaskContext::STATUS_POSTPONED;
					return;
				}
			}
			tester._moved_task_started = true;
			wait_until([this]() { return tester._moved_task_released.load(); });
			tester._moved_task_ended = true;
		}
	};

	static void on_look_at_thread(void *userdata, uint32_t thread_index) {
		MovingTaskTester &self = *static_cast<MovingTaskTester *>(userdata);

		if (thread_index == FIRST_THREAD) {
			if (self._moved) {
				// It looks at the threads again, so it did not miss the task
				self._moved_task_released = true;
			}
			return;
		}
		if (self._moved) {
			return;
		}

		// The first thread was just seen waiting
		self._move_requested = true;
		wait_until([&self]() {
			if (self._mode == MODE_POSTPONED && self._runner.testing_is_thread_waiting(FIRST_THREAD)) {
				self._runner.testing_wake_up_thread();
			}
			return self._moved_task_started.load();
		});
		wait_until([&self]() { return self._runner.testing_is_thread_waiting(LAST_THREAD); });
		self._moved = true;
	}

	// The time limit only matters if the test would never end otherwise
	template <typename F>
	static void wait_until(F condition) {
		const uint64_t time_before = Time::get_singleton()->get_ticks_msec();
		while (!condition()) {
			ZN_TEST_ASSERT_MSG(Time::get_singleton()->get_ticks_msec() - time_before < 60'000, "The test is stuck");
			std::this_thread::yield();
		}
	}

	const Mode _mode;
	std::atomic_uint32_t _held_thread_count = { 0 };
	std::atomic_bool _last_thread_ready = { false };
	std::atomic_bool _move_requested = { false };
	std::atomic_bool _moved_task_started = { false };
	std::atomic_bool _moved_task_released = { false };
	std::atomic_bool _moved_task_ended = { false };
	// Only used by the thread that waits for all tasks
	bool _moved = false;
	// Destroyed first, because its threads use the rest
	ThreadedTaskRunner _runner;
};

} // namespace

// `wait_for_all_tasks` must not miss a task that a running task added while it looks at the threads.
void test_threaded_task_runner_wait_for_added_tasks() {
	// Threads can wake up once more for tasks that already ran, and then the order can be another one. So do it often.
	for (unsigned int i = 0; i < 20; ++i) {
		MovingTaskTester tester(MovingTaskTester::MODE_ADDED);
		tester.run();
	}
}

// Same with a task that is postponed and continues in another thread.
void test_threaded_task_runner_wait_for_postponed_tasks() {
	for (unsigned int i = 0; i < 20; ++i) {
		MovingTaskTester tester(MovingTaskTester::MODE_POSTPONED);
		tester.run();
	}
}

namespace {

// The time limit only matters if the test fails
template <typename F>
bool wait_until_or_give_up(F condition) {
	const uint64_t time_before = Time::get_singleton()->get_ticks_msec();
	while (!condition()) {
		if (Time::get_singleton()->get_ticks_msec() - time_before > 10'000) {
			return false;
		}
		Thread::sleep_usec(1000);
	}
	return true;
}

} // namespace

// A task that is cancelled while it is postponed must end. It was postponed again forever, without running.
void test_threaded_task_runner_cancel_postponed_task() {
	struct State {
		std::atomic_uint32_t run_count = { 0 };
		std::atomic_bool cancelled = { false };
		std::atomic_bool can_complete = { false };
	};

	class PostponedTask : public IThreadedTask {
	public:
		State &state;

		PostponedTask(State &p_state) : state(p_state) {}

		void run(ThreadedTaskContext &ctx) override {
			++state.run_count;
			if (!state.can_complete) {
				ctx.status = ThreadedTaskContext::STATUS_POSTPONED;
			}
		}

		bool is_cancelled() override {
			return state.cancelled;
		}
	};

	for (unsigned int serial = 0; serial < 2; ++serial) {
		State state;
		ThreadedTaskRunner runner;
		runner.set_name("Cancel test");
		runner.set_thread_count(2);
		runner.enqueue(ZN_NEW(PostponedTask(state)), serial == 1);

		const bool was_postponed = wait_until_or_give_up([&state]() { return state.run_count >= 3; });
		state.cancelled = true;
		const bool has_ended = wait_until_or_give_up([&runner]() { return runner.get_debug_remaining_tasks() == 0; });

		// Let it end in any case, so it doesn't disturb other tests
		state.can_complete = true;
		state.cancelled = false;
		runner.wait_for_all_tasks();
		unsigned int completed_count = 0;
		runner.dequeue_completed_tasks([&completed_count](IThreadedTask *task) {
			ZN_DELETE(task);
			++completed_count;
		});

		ZN_TEST_ASSERT(was_postponed);
		ZN_TEST_ASSERT(has_ended);
		ZN_TEST_ASSERT(completed_count == 1);
	}
}

// Tasks that add tasks, are postponed, cancelled or taken out: none may be left when `wait_for_all_tasks` returns.
void test_threaded_task_runner_wait_for_random_tasks() {
	struct Shared {
		ThreadedTaskRunner runner;
		std::atomic_uint32_t added_count = { 0 };
		std::atomic_uint32_t running_count = { 0 };
		std::atomic_bool wait_returned = { false };
		std::atomic_bool ran_too_late = { false };
	};

	// Gives a task that was taken out back to the runner
	class ReturningTask : public IThreadedTask {
	public:
		Shared &shared;
		IThreadedTask *taken_out_task;

		ReturningTask(Shared &p_shared, IThreadedTask *p_task) : shared(p_shared), taken_out_task(p_task) {}

		void run(ThreadedTaskContext &ctx) override {
			std::this_thread::yield();
			shared.runner.enqueue(taken_out_task, false);
		}
	};

	class RandomTask : public IThreadedTask {
	public:
		Shared &shared;
		RandomPCG rng;
		const unsigned int depth;
		bool cancelled = false;

		RandomTask(Shared &p_shared, uint32_t seed, unsigned int p_depth) : shared(p_shared), depth(p_depth) {
			rng.seed(seed);
			// Not later, `test_threaded_task_runner_cancel_postponed_task` does that
			cancelled = rng.rand() % 8 == 0;
		}

		static void add(Shared &p_shared, uint32_t p_seed, unsigned int p_depth) {
			++p_shared.added_count;
			p_shared.runner.enqueue(ZN_NEW(RandomTask(p_shared, p_seed, p_depth)), p_seed % 4 == 0);
		}

		void run(ThreadedTaskContext &ctx) override {
			++shared.running_count;
			check_time();

			for (uint32_t i = rng.rand() % 4; i > 0; --i) {
				std::this_thread::yield();
			}

			const uint32_t action = rng.rand() % 4;
			if (action == 0) {
				ctx.status = ThreadedTaskContext::STATUS_POSTPONED;

			} else if (action == 1) {
				// Nothing of this task may be used after it was given away
				Shared &s = shared;
				ctx.status = ThreadedTaskContext::STATUS_TAKEN_OUT;
				++s.added_count;
				check_time();
				--s.running_count;
				s.runner.enqueue(ZN_NEW(ReturningTask(s, this)), false);
				return;

			} else if (depth > 0) {
				for (uint32_t i = rng.rand() % 3; i > 0; --i) {
					add(shared, rng.rand(), depth - 1);
				}
			}

			check_time();
			--shared.running_count;
		}

		bool is_cancelled() override {
			return cancelled;
		}

	private:
		void check_time() {
			if (shared.wait_returned) {
				shared.ran_too_late = true;
			}
		}
	};

	struct L {
		static void run_rounds(uint32_t thread_count, uint32_t round_count) {
			Shared shared;
			shared.runner.set_name("Random task test");
			shared.runner.set_thread_count(thread_count);
			// Sort often, because this also removes cancelled tasks
			shared.runner.set_priority_update_period(0);

			RandomPCG rng;
			rng.seed(thread_count);

			for (uint32_t round_index = 0; round_index < round_count; ++round_index) {
				shared.added_count = 0;
				shared.wait_returned = false;

				for (uint32_t i = 1 + rng.rand() % 8; i > 0; --i) {
					RandomTask::add(shared, rng.rand(), 6);
				}

				shared.runner.wait_for_all_tasks();
				shared.wait_returned = true;

				ZN_TEST_ASSERT(shared.running_count == 0);

				uint32_t ended_count = 0;
				shared.runner.dequeue_completed_tasks([&ended_count](IThreadedTask *task) {
					ZN_DELETE(task);
					++ended_count;
				});
				ZN_TEST_ASSERT(ended_count == shared.added_count);
				ZN_TEST_ASSERT(!shared.ran_too_late);
			}
		}
	};

	L::run_rounds(1, 200);
	L::run_rounds(2, 200);
	L::run_rounds(16, 200);
}

namespace {

// Runs tasks that write their name into a string, and controls when the runner sorts them
class OrderTester {
public:
	// Tasks with the same gate wait in `run` until it opens
	struct Gate {
		std::atomic_uint32_t arrived_count = { 0 };
		std::atomic_bool open = { false };
	};

	struct Task : public IThreadedTask {
		OrderTester *tester = nullptr;
		char name = 0;
		TaskPriority priority;
		std::atomic_bool cancelled = { false };
		std::shared_ptr<Gate> gate;
		// These are added when this task runs, before it ends
		StdVector<Task *> next_serial_tasks;

		void run(ThreadedTaskContext &ctx) override {
			tester->log(name);
			for (Task *task : next_serial_tasks) {
				tester->add(task, true);
			}
			if (gate != nullptr) {
				++gate->arrived_count;
				while (!gate->open) {
					Thread::sleep_usec(100);
				}
			}
		}

		TaskPriority get_priority() override {
			return priority;
		}

		bool is_cancelled() override {
			return cancelled;
		}
	};

	OrderTester(const unsigned int thread_count) {
		_runner.set_thread_count(thread_count);
		// Occupies the serial group until `sort_and_wait`. The runner has only one task to choose from here.
		_first_gate = make_shared_instance<Gate>();
		add(create('.', TaskPriority(), _first_gate), true);
		wait_for_arrivals(*_first_gate, 1);
	}

	Task *create(const char name, const TaskPriority priority, std::shared_ptr<Gate> gate = nullptr) {
		Task *task = ZN_NEW(Task);
		task->tester = this;
		task->name = name;
		task->priority = priority;
		task->gate = gate;
		return task;
	}

	void add(Task *task, const bool serial) {
		++_added_count;
		_runner.enqueue(task, serial);
	}

	// Lets the runner sort all tasks added so far, then not again until the next call. Returns when a task has arrived
	// at `gate`, so that task must be one that runs first. All threads must be waiting at a gate.
	void sort_and_wait(Gate &gate) {
		sort_and_wait(*_first_gate, gate);
	}

	// The same after the first time, when the thread that will sort waits at `previous_gate`
	void sort_and_wait(Gate &previous_gate, Gate &gate) {
		// The threads don't read the period while they wait
		_runner.set_priority_update_period(0);
		wait_for_next_tick();
		previous_gate.open = true;
		wait_for_arrivals(gate, 1);
		_runner.set_priority_update_period(0xffffffff);
	}

	static void wait_for_arrivals(const Gate &gate, const unsigned int count) {
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && gate.arrived_count < count; ++i) {
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(gate.arrived_count == count);
	}

	unsigned int get_log_size() {
		MutexLock mlock(_mutex);
		return _log.size();
	}

	// Waits for all tasks, and returns the names of those that ran in order
	StdString finish() {
		unsigned int completed_count = 0;
		for (unsigned int i = 0; i < MAX_WAIT_MSEC && completed_count < _added_count; ++i) {
			_runner.dequeue_completed_tasks([&completed_count](IThreadedTask *task) {
				ZN_DELETE(task);
				++completed_count;
			});
			Thread::sleep_usec(1000);
		}
		ZN_TEST_ASSERT(completed_count == _added_count);
		MutexLock mlock(_mutex);
		return _log;
	}

private:
	static constexpr unsigned int MAX_WAIT_MSEC = 10'000;

	static void wait_for_next_tick() {
		const uint64_t begin = Time::get_singleton()->get_ticks_msec();
		while (Time::get_singleton()->get_ticks_msec() == begin) {
			Thread::sleep_usec(100);
		}
	}

	void log(const char name) {
		MutexLock mlock(_mutex);
		_log += name;
	}

	ThreadedTaskRunner _runner;
	std::shared_ptr<Gate> _first_gate;
	std::atomic_uint32_t _added_count = { 0 };
	StdString _log;
	Mutex _mutex;
};

const uint8_t URGENT = TaskPriority::BAND3_URGENT_MIN;
const uint8_t NOT_URGENT = URGENT - 1;

} // namespace

// Tasks added between two sorts must not run before urgent ones that the last sort has found
void test_threaded_task_runner_urgent_tasks() {
	OrderTester tester(1);
	std::shared_ptr<OrderTester::Gate> gate = make_shared_instance<OrderTester::Gate>();

	// Added before the others, so without a sort they would run last
	OrderTester::Task *urgent_1 = tester.create('1', TaskPriority(1, 0, 0, URGENT));
	OrderTester::Task *urgent_2 = tester.create('2', TaskPriority(2, 0, 0, URGENT));
	// Also when an urgent task adds them
	urgent_2->next_serial_tasks.push_back(tester.create('z', TaskPriority(0, 0, 0, NOT_URGENT)));
	OrderTester::Task *cancelled = tester.create('X', TaskPriority(3, 0, 0, URGENT));
	cancelled->cancelled = true;
	tester.add(urgent_1, true);
	tester.add(cancelled, true);
	tester.add(urgent_2, true);
	tester.add(tester.create('3', TaskPriority(3, 0, 0, URGENT), gate), true);
	tester.add(tester.create('a', TaskPriority(1, 255, 255, NOT_URGENT)), true);
	tester.add(tester.create('b', TaskPriority(2, 255, 255, NOT_URGENT)), true);
	tester.sort_and_wait(*gate);

	tester.add(tester.create('x', TaskPriority(0, 0, 0, NOT_URGENT)), true);
	// Not known to be urgent before the next sort
	tester.add(tester.create('y', TaskPriority(0, 0, 0, URGENT)), true);
	gate->open = true;

	const StdString order = tester.finish();
	ZN_TEST_ASSERT(order == ".321zyxba");
}

// Urgent tasks are counted each time the runner sorts, also when some of the last time are still waiting
void test_threaded_task_runner_urgent_tasks_sorted_again() {
	OrderTester tester(1);
	std::shared_ptr<OrderTester::Gate> gate_1 = make_shared_instance<OrderTester::Gate>();
	std::shared_ptr<OrderTester::Gate> gate_2 = make_shared_instance<OrderTester::Gate>();

	tester.add(tester.create('1', TaskPriority(1, 0, 0, URGENT)), true);
	tester.add(tester.create('2', TaskPriority(2, 0, 0, URGENT), gate_2), true);
	tester.add(tester.create('3', TaskPriority(3, 0, 0, URGENT), gate_1), true);
	tester.add(tester.create('a', TaskPriority(1, 0, 0, NOT_URGENT)), true);
	tester.sort_and_wait(*gate_1);

	tester.add(tester.create('x', TaskPriority(0, 0, 0, NOT_URGENT)), true);
	tester.sort_and_wait(*gate_1, *gate_2);

	tester.add(tester.create('y', TaskPriority(0, 0, 0, NOT_URGENT)), true);
	gate_2->open = true;

	const StdString order = tester.finish();
	ZN_TEST_ASSERT(order == ".321yax");
}

// The highest priority is the one of tasks that don't tell any. They still run before urgent ones.
void test_threaded_task_runner_urgent_tasks_after_maximum_priority() {
	OrderTester tester(1);
	std::shared_ptr<OrderTester::Gate> gate = make_shared_instance<OrderTester::Gate>();

	tester.add(tester.create('1', TaskPriority(1, 0, 0, URGENT)), true);
	tester.add(tester.create('M', TaskPriority::max(), gate), true);
	tester.add(tester.create('M', TaskPriority::max(), gate), true);
	tester.add(tester.create('a', TaskPriority(1, 0, 0, NOT_URGENT)), true);
	tester.sort_and_wait(*gate);

	tester.add(tester.create('x', TaskPriority(0, 0, 0, NOT_URGENT)), true);
	gate->open = true;

	const StdString order = tester.finish();
	ZN_TEST_ASSERT(order == ".MM1xa");
}

// Another thread takes a task that is not urgent, because the urgent ones have to wait for their serial group
void test_threaded_task_runner_urgent_serial_tasks() {
	OrderTester tester(2);
	std::shared_ptr<OrderTester::Gate> thread_gate = make_shared_instance<OrderTester::Gate>();
	std::shared_ptr<OrderTester::Gate> gate = make_shared_instance<OrderTester::Gate>();
	std::shared_ptr<OrderTester::Gate> parallel_gate = make_shared_instance<OrderTester::Gate>();

	// Occupies the second thread
	tester.add(tester.create(',', TaskPriority(), thread_gate), false);
	OrderTester::wait_for_arrivals(*thread_gate, 1);

	tester.add(tester.create('1', TaskPriority(1, 0, 0, URGENT)), true);
	tester.add(tester.create('2', TaskPriority(2, 0, 0, URGENT)), true);
	tester.add(tester.create('3', TaskPriority(3, 0, 0, URGENT), gate), true);
	OrderTester::Task *parallel = tester.create('p', TaskPriority(0, 0, 0, NOT_URGENT), parallel_gate);
	parallel->next_serial_tasks.push_back(tester.create('x', TaskPriority(0, 0, 0, NOT_URGENT)));
	tester.add(parallel, false);
	tester.sort_and_wait(*gate);

	thread_gate->open = true;
	OrderTester::wait_for_arrivals(*parallel_gate, 1);
	// The first thread runs all others
	gate->open = true;
	for (unsigned int i = 0; i < 10'000 && tester.get_log_size() < 7; ++i) {
		Thread::sleep_usec(1000);
	}
	parallel_gate->open = true;

	const StdString order = tester.finish();
	ZN_TEST_ASSERT(order == ".,3p21x");
}

// Must be the same as before there were urgent tasks: what was added after the last sort runs first, the newest first.
void test_threaded_task_runner_order_without_urgent_tasks() {
	for (int with_maximum_priority = 0; with_maximum_priority < 2; ++with_maximum_priority) {
		OrderTester tester(1);
		std::shared_ptr<OrderTester::Gate> gate = make_shared_instance<OrderTester::Gate>();
		const TaskPriority highest =
				with_maximum_priority ? TaskPriority::max() : TaskPriority(255, 255, 255, NOT_URGENT);

		tester.add(tester.create('M', highest, gate), true);
		tester.add(tester.create('a', TaskPriority(1, 0, 0, NOT_URGENT)), true);
		tester.add(tester.create('c', TaskPriority(3, 0, 0, NOT_URGENT)), true);
		OrderTester::Task *task_b = tester.create('b', TaskPriority(2, 0, 0, NOT_URGENT));
		task_b->next_serial_tasks.push_back(tester.create('z', TaskPriority()));
		tester.add(task_b, true);
		tester.add(tester.create('M', highest, gate), true);
		tester.sort_and_wait(*gate);

		tester.add(tester.create('x', TaskPriority(0, 0, 0, NOT_URGENT)), true);
		tester.add(tester.create('y', TaskPriority()), true);
		gate->open = true;

		const StdString order = tester.finish();
		ZN_TEST_ASSERT(order == ".MyxMcbza");
	}
}

void test_task_priority_values() {
	ZN_TEST_ASSERT(TaskPriority(0, 0, 0, 0) < TaskPriority(1, 0, 0, 0));
	ZN_TEST_ASSERT(TaskPriority(0, 0, 0, 0) < TaskPriority(0, 0, 0, 1));
	ZN_TEST_ASSERT(TaskPriority(10, 0, 0, 0) < TaskPriority(0, 10, 0, 0));
	ZN_TEST_ASSERT(TaskPriority(10, 10, 0, 0) < TaskPriority(10, 10, 10, 0));
}

// Simulates doing work in every chunk of a grid, where each task will want to access neighbors of each block. If any
// neighbor fails to get locked, the task is postponed.
void test_threaded_task_postponing() {
	// There isn't really a test check in this function, for now we run it to detect if it crashes and that all tasks
	// eventually run once.

	struct Block {
		std::atomic_bool is_locked;
	};

	struct Map {
		// Doesn't have to be a map but I chose it anyways since that's how the actual voxel map is stored
		StdUnorderedMap<Vector3i, Block> blocks;
	};

	struct Event {
		enum Type { BLOCK_BEGIN, BLOCK_END };
		Type type;
		Vector3i bpos;
		uint64_t time_us;
	};

	// To log what actually happened and visualize it
	struct EventList {
		StdVector<Event> events;
		Mutex mutex;

		inline void push(Event event) {
			event.time_us = Time::get_singleton()->get_ticks_usec();
			MutexLock lock(mutex);
			events.push_back(event);
		}
	};

	class Task1 : public IThreadedTask {
	public:
		unsigned int sleep_amount_usec;
		Vector3i bpos0;
		Map &map;
		EventList &events;

		Task1(int p_sleep_amount_usec, Map &p_map, Vector3i p_bpos, EventList &p_events) :
				sleep_amount_usec(p_sleep_amount_usec), bpos0(p_bpos), map(p_map), events(p_events) {}

		bool try_lock_area(StdVector<Block *> &locked_blocks) {
			Vector3i delta;
			for (delta.z = -1; delta.z < 2; ++delta.z) {
				for (delta.x = -1; delta.x < 2; ++delta.x) {
					for (delta.y = -1; delta.y < 2; ++delta.y) {
						const Vector3i bpos = bpos0 + delta;
						auto it = map.blocks.find(bpos);
						if (it == map.blocks.end()) {
							continue;
						}
						Block &block = it->second;
						bool expected = false;
						if (block.is_locked.compare_exchange_strong(expected, true) == false) {
							// Could not lock, will have to cancel
							for (Block *b : locked_blocks) {
								b->is_locked = false;
							}
							locked_blocks.clear();
							return false;
						} else {
							// Successful lock
							locked_blocks.push_back(&block);
						}
					}
				}
			}
			return true;
		}

		void run(ThreadedTaskContext &ctx) override {
			ZN_PROFILE_SCOPE();

			static thread_local StdVector<Block *> locked_blocks;

			if (!try_lock_area(locked_blocks)) {
				ctx.status = ThreadedTaskContext::STATUS_POSTPONED;
				return;
			}

#ifdef VOXEL_TEST_TASK_POSTPONING_DUMP_EVENTS
			events.push(Event{ Event::BLOCK_BEGIN, bpos0 });
#endif

			{
				ZN_PROFILE_SCOPE_NAMED("Work");
				Thread::sleep_usec(sleep_amount_usec);
			}

#ifdef VOXEL_TEST_TASK_POSTPONING_DUMP_EVENTS
			events.push(Event{ Event::BLOCK_END, bpos0 });
#endif

			for (Block *block : locked_blocks) {
				block->is_locked = false;
			}
			locked_blocks.clear();
		}

		const char *get_debug_name() const override {
			return "Task1";
		}
	};

	struct L {
		static void dequeue_tasks(ThreadedTaskRunner &runner, unsigned int &r_in_flight_count) {
			runner.dequeue_completed_tasks([&r_in_flight_count](IThreadedTask *task) {
				ZN_ASSERT(task != nullptr);
				task->apply_result();
				ZN_DELETE(task);
				ZN_ASSERT(r_in_flight_count > 0);
				--r_in_flight_count;
			});
		}
	};

	const unsigned int test_thread_count = 4;
	const unsigned int hw_concurrency = Thread::get_hardware_concurrency();
	if (hw_concurrency < test_thread_count) {
		ZN_PRINT_WARNING(format(
				"Hardware concurrency is {}, smaller than test requirement {}", test_thread_count, hw_concurrency
		));
	}

	ThreadedTaskRunner runner;
	runner.set_thread_count(test_thread_count);
	runner.set_name("Test");

	unsigned int in_flight_count = 0;

	// Generate map
	Map map;
	const int map_size = 16;
	Vector3i bpos;
	for (bpos.z = 0; bpos.z < map_size; ++bpos.z) {
		for (bpos.x = 0; bpos.x < map_size; ++bpos.x) {
			for (bpos.y = 0; bpos.y < map_size; ++bpos.y) {
				Block &block = map.blocks[bpos];
				block.is_locked = false;
			}
		}
	}

	EventList events;
	RandomPCG rng;

	// Schedule tasks that will want to access overlapping blocks
	for (bpos.z = 0; bpos.z < map_size; ++bpos.z) {
		for (bpos.x = 0; bpos.x < map_size; ++bpos.x) {
			for (bpos.y = 0; bpos.y < map_size; ++bpos.y) {
				Task1 *task = ZN_NEW(Task1(1000 + rng.rand(2000), map, bpos, events));
				runner.enqueue(task, false);
				++in_flight_count;
			}
		}
	}

	runner.wait_for_all_tasks();
	L::dequeue_tasks(runner, in_flight_count);

	ZN_TEST_ASSERT(in_flight_count == 0);

#ifdef VOXEL_TEST_TASK_POSTPONING_DUMP_EVENTS
	// Dump events
	std::ofstream ofs("ddd_block_tasks_test.json", std::ios::binary);
	if (ofs.good()) {
		ofs << "{\n";
		ofs << "\t\"events\": [\n";
		unsigned int i = 0;
		for (const Event &e : events.events) {
			if (i > 0) {
				ofs << ",\n";
			}
			ofs << "\t\t[" << e.type << ", " << e.time_us << ", " << e.bpos.x << ", " << e.bpos.y << ", " << e.bpos.z
				<< "]";
			++i;
		}
		ofs << "\n\t]\n}\n";
	}
#endif
}

} // namespace zylann::tests
