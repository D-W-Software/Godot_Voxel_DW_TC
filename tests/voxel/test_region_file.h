#ifndef VOXEL_TEST_REGION_FILE_H
#define VOXEL_TEST_REGION_FILE_H

namespace zylann::voxel::tests {

void test_region_file();
void test_voxel_stream_region_files();
void test_voxel_stream_region_files_lods();
void test_region_file_failed_writes();
void test_region_file_failed_header();
void test_region_file_failed_creation();
void test_region_file_truncated();
void test_region_file_failed_migration();
void test_region_file_failed_opening();
void test_voxel_stream_region_files_close_oldest();
void test_voxel_stream_region_files_failed_closing();
void test_voxel_stream_region_files_failed_closing_of_all();
void test_voxel_stream_region_files_failed_metadata();
void test_voxel_stream_region_files_failed_opening_of_metadata();
void test_voxel_stream_region_files_failed_loading();
void test_voxel_stream_region_files_failed_conversion();
void test_voxel_stream_region_files_conversion();
void test_voxel_stream_region_files_repeated_conversion();
void test_voxel_stream_region_files_refused_conversion();
void test_voxel_stream_region_files_unsupported_settings();
void test_voxel_stream_region_files_limits();
void test_voxel_stream_region_files_too_large_blocks();
void test_region_file_full();
void test_voxel_stream_region_files_unsupported_metadata();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_REGION_FILE_H
