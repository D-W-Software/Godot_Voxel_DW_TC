#ifndef VOXEL_TESTS_BLOCK_SERIALIZER_H
#define VOXEL_TESTS_BLOCK_SERIALIZER_H

namespace zylann::voxel::tests {

void test_block_serializer();
void test_block_serializer_stream_peer();
void test_block_serializer_metadata_variants();
void test_block_serializer_saved_metadata();
void test_block_serializer_invalid_metadata();
void test_block_serializer_metadata_not_encodable();
void test_block_serializer_metadata_written_size();
void test_block_serializer_old_versions();
void test_block_serializer_old_versions_invalid();
void test_block_serializer_invalid_voxel_data();
void test_block_serializer_reused_buffer();
void test_decode_variant_invalid();
void test_variant_decoder();

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_BLOCK_SERIALIZER_H
