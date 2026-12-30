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
void test_box_mover_bench();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_BOX_MOVER_H
