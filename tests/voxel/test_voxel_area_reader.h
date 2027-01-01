#ifndef TEST_VOXEL_AREA_READER_H
#define TEST_VOXEL_AREA_READER_H

namespace zylann::voxel::tests {

void test_top_voxels_random();
void test_top_voxels_block_borders();
void test_top_voxels_read_count();
void test_top_voxels_no_generator_call();
void test_top_voxels_huge_boxes();
void test_top_voxels_deep_channels();
void test_top_voxels_during_edits();
void test_top_voxels_during_loading();

} // namespace zylann::voxel::tests

#endif // TEST_VOXEL_AREA_READER_H
