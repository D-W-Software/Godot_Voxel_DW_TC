#ifndef TEST_VOXEL_VOLUME_H
#define TEST_VOXEL_VOLUME_H

namespace zylann::voxel::tests {

void test_voxel_volume_random_edits();
void test_voxel_volume_erase_with_shapes();
void test_voxel_volume_limit();
void test_voxel_volume_huge_coordinates();
void test_voxel_volume_deep_channels();
void test_voxel_volume_format_change();
void test_voxel_volume_reads_during_edits();
void test_voxel_volume_freed_before_tool();

} // namespace zylann::voxel::tests

#endif // TEST_VOXEL_VOLUME_H
