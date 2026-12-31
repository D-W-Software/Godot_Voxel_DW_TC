#ifndef VOXEL_TESTS_STREAM_SQLITE_H
#define VOXEL_TESTS_STREAM_SQLITE_H

namespace zylann::voxel::tests {

void test_voxel_stream_sqlite_basic();
void test_voxel_stream_sqlite_coordinate_format();
void test_voxel_stream_sqlite_key_string_csd_encoding();
void test_voxel_stream_sqlite_key_blob80_encoding();
void test_voxel_stream_sqlite_transaction_recovery();
void test_voxel_stream_sqlite_flush_failure();
void test_voxel_stream_sqlite_load_all_cached_blocks();
void test_voxel_stream_sqlite_load_all_while_write_locked();
void test_voxel_stream_sqlite_load_all_while_read_locked();
void test_voxel_stream_sqlite_load_all_with_failed_read();
void test_voxel_stream_sqlite_load_all_without_path();
void test_voxel_stream_sqlite_load_all_while_flushing();
void test_voxel_stream_sqlite_failed_lock_while_opening();
void test_voxel_stream_sqlite_failed_lock_while_creating();
void test_voxel_stream_sqlite_create_with_several_connections();
void test_voxel_stream_sqlite_several_meta_rows();
void test_voxel_stream_sqlite_flush_block_failure();
void test_voxel_stream_sqlite_change_path_after_flush_failure();
void test_voxel_stream_sqlite_no_database_path();
void test_voxel_stream_cache_erase_blocks();
#ifdef VOXEL_ENABLE_INSTANCER
void test_voxel_stream_sqlite_instances_kept_when_saving_voxels();
void test_voxel_stream_sqlite_save_empty_instances();
void test_voxel_stream_sqlite_instances_after_flush_failure();
void test_voxel_stream_sqlite_damaged_instances();
void test_voxel_stream_sqlite_load_all_cached_instances();
void test_voxel_stream_sqlite_load_all_with_damaged_instances();
void test_voxel_stream_sqlite_locked_while_loading_instances();
void test_voxel_stream_sqlite_too_many_instances();
#endif

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_STREAM_SQLITE_H
