#ifndef VOXEL_TEST_PATH_SEARCH_QUEUE_H
#define VOXEL_TEST_PATH_SEARCH_QUEUE_H

namespace zylann::voxel::tests {

void test_path_search_queue_order();
void test_path_search_queue_low_priorities();
void test_path_search_queue_parts();
void test_path_search_queue_cancel();
void test_path_search_queue_replaced_terrain();
void test_path_search_queue_task_count();
void test_path_search_queue_threads();
void test_path_search_queue_threads_short();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_PATH_SEARCH_QUEUE_H
