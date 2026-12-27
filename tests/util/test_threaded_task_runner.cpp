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
