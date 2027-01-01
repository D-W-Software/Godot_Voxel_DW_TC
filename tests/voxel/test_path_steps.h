#ifndef VOXEL_TEST_PATH_STEPS_H
#define VOXEL_TEST_PATH_STEPS_H

namespace zylann::voxel::tests {

void test_path_voxel_reader();
void test_path_voxel_reader_generator_edits();
void test_path_voxel_reader_keeps_buffers();
void test_path_steps_examples();
void test_path_steps_hold();
void test_path_steps_costs();
void test_path_steps_narrow_gaps();
void test_path_steps_beside_closed();
void test_path_steps_liquid_at_corner();
void test_path_steps_liquid_at_corner_of_slabs();
void test_path_steps_short_touch();
void test_path_steps_hanging_widths();
void test_path_steps_far_away();
void test_path_steps_keeps_buffers();
void test_path_steps_box();
void test_path_steps_invalid_agents();
void test_path_steps_random_worlds();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_PATH_STEPS_H
