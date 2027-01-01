#ifndef VOXEL_TESTS_VOXEL_BUFFER_H
#define VOXEL_TESTS_VOXEL_BUFFER_H

namespace zylann::voxel::tests {

void test_voxel_buffer_create();
void test_voxel_buffer_metadata();
void test_voxel_buffer_clear_metadata();
void test_voxel_buffer_equals_metadata();
void test_voxel_buffer_transform_metadata();
void test_voxel_buffer_metadata_gd();
void test_voxel_buffer_paste_masked();
void test_voxel_buffer_paste_masked_metadata();
void test_voxel_buffer_paste_masked_metadata_oob();
void test_voxel_buffer_paste_masked_destination();
void test_voxel_buffer_set_channel_bytes();
void test_voxel_buffer_get_channel_bytes();
void test_voxel_buffer_issue769();
void test_voxel_buffer_sdf_3d_texture_invalid_arguments();
void test_voxel_format_invalid_arguments();
void test_voxel_buffer_rotate_90();
void test_voxel_buffer_mirror();

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_VOXEL_BUFFER_H
