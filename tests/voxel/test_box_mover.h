#ifndef VOXEL_TEST_BOX_MOVER_H
#define VOXEL_TEST_BOX_MOVER_H

namespace zylann::voxel::tests {

void test_voxel_data_get_voxels_in_box();
void test_voxel_data_get_voxels_in_box_consistency();
void test_voxel_data_get_voxels_in_box_unloading();
void test_voxel_data_get_voxels_in_box_generator_edits();
void test_box_mover_same_results();
void test_box_mover_huge_areas();
void test_box_mover_keeps_buffers();
void test_box_mover_nested_in_generator();
void test_box_mover_steps_at_any_speed();
void test_box_mover_too_high_steps();
void test_box_mover_steps_under_overhangs();
void test_box_mover_step_directions();
void test_box_mover_keeps_margin();
void test_box_mover_does_not_enter_walls();
void test_box_mover_random_worlds();
void test_box_mover_random_worlds_falling_option();
void test_box_mover_falling_onto_edges();
void test_box_mover_far_from_origin();
void test_box_mover_reports_ground();
void test_box_mover_reports_sides();
void test_box_mover_reports_loaded_area();
void test_box_mover_batch_same_results();
void test_box_mover_batch_box_count();
void test_box_mover_batch_keeps_arrays();
void test_box_mover_batch_nested_in_generator();
void test_box_mover_bench();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_BOX_MOVER_H
