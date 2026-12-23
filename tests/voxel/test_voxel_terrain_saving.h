#ifndef VOXEL_TEST_VOXEL_TERRAIN_SAVING_H
#define VOXEL_TEST_VOXEL_TERRAIN_SAVING_H

namespace zylann::voxel::tests {

void test_voxel_terrain_older_save_completes_before_reload();
void test_voxel_terrain_older_save_does_not_overwrite_newer();
void test_voxel_terrain_reload_block_saved_while_loaded();
void test_voxel_terrain_failed_save_keeps_edit();
void test_voxel_terrain_reload_while_saving_with_light();
void test_block_save_tracker();
void test_block_save_tracker_forgets_saved_blocks();
void test_voxel_terrain_failed_save_is_reported_until_saved();
void test_voxel_terrain_older_save_after_restart_does_not_overwrite_newer();
void test_voxel_terrain_generator_output_does_not_overwrite_edit();
void test_voxel_terrain_generator_output_does_not_change_failures();
void test_voxel_terrain_save_without_voxels_fails();
void test_voxel_lod_terrain_older_save_does_not_overwrite_newer();
#ifdef VOXEL_ENABLE_INSTANCER
void test_older_instances_save_does_not_overwrite_newer();
#endif
#ifdef VOXEL_ENABLE_SQLITE
void test_voxel_terrain_failed_flush_is_reported();
#endif

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_TERRAIN_SAVING_H
