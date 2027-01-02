#ifndef VOXEL_TEST_VOXEL_TRANSFER_H
#define VOXEL_TEST_VOXEL_TRANSFER_H

namespace zylann::voxel::tests {

void test_voxel_transfer_random_worlds();
void test_voxel_transfer_lift_refusals();
void test_voxel_transfer_place_refusals();
void test_voxel_transfer_formats();
void test_voxel_transfer_buffer_in_use();
void test_voxel_transfer_without_streaming();
void test_voxel_transfer_during_edits();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_TRANSFER_H
