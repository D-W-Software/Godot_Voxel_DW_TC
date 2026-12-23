#ifndef VOXEL_TEST_VOXEL_TERRAIN_SAVING_H
#define VOXEL_TEST_VOXEL_TERRAIN_SAVING_H

namespace zylann::voxel::tests {

void test_voxel_terrain_older_save_completes_before_reload();
void test_voxel_terrain_older_save_does_not_overwrite_newer();
void test_voxel_terrain_reload_block_saved_while_loaded();
void test_voxel_terrain_failed_save_keeps_edit();
void test_voxel_terrain_save_unloaded_blocks_without_automatic_loading();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_TERRAIN_SAVING_H
