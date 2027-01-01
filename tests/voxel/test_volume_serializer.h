#ifndef TEST_VOLUME_SERIALIZER_H
#define TEST_VOLUME_SERIALIZER_H

namespace zylann::voxel::tests {

void test_volume_serializer_random_volumes();
void test_volume_serializer_order_of_edits();
void test_volume_serializer_light();
void test_volume_serializer_version_1();
void test_volume_serializer_cut_data();
void test_volume_serializer_random_damage();
void test_volume_serializer_invalid_header();
void test_volume_serializer_invalid_blocks();
void test_volume_serializer_invalid_metadata();
void test_volume_serializer_limits();

} // namespace zylann::voxel::tests

#endif // TEST_VOLUME_SERIALIZER_H
