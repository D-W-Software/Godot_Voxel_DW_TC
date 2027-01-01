#ifndef ZN_TEST_THREADED_TASK_RUNNER_H
#define ZN_TEST_THREADED_TASK_RUNNER_H

namespace zylann::tests {

void test_threaded_task_runner_misc();
void test_threaded_task_runner_debug_names();
void test_threaded_task_runner_wake_up();
void test_threaded_task_runner_failed_thread_start();
void test_threaded_task_runner_wait_for_added_tasks();
void test_threaded_task_runner_wait_for_postponed_tasks();
void test_threaded_task_runner_wait_for_random_tasks();
void test_threaded_task_runner_cancel_postponed_task();
void test_threaded_task_runner_urgent_tasks();
void test_threaded_task_runner_urgent_tasks_sorted_again();
void test_threaded_task_runner_urgent_tasks_after_maximum_priority();
void test_threaded_task_runner_urgent_serial_tasks();
void test_threaded_task_runner_order_without_urgent_tasks();
void test_task_priority_values();
void test_threaded_task_postponing();

} // namespace zylann::tests

#endif // ZN_TEST_THREADED_TASK_RUNNER_H
