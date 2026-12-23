#ifndef VOXEL_TEST_VOXEL_TERRAIN_SAVING_H
#define VOXEL_TEST_VOXEL_TERRAIN_SAVING_H

namespace zylann::voxel::tests {

void test_voxel_terrain_older_save_completes_before_reload();
void test_voxel_terrain_older_save_does_not_overwrite_newer();
void test_voxel_terrain_reload_block_saved_while_loaded();
void test_voxel_terrain_failed_save_keeps_edit();
void test_save_failure_tracker();
void test_voxel_terrain_failed_save_is_reported_until_saved();
#ifdef VOXEL_ENABLE_SQLITE
void test_voxel_terrain_failed_flush_is_reported();
#endif

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_TERRAIN_SAVING_H
