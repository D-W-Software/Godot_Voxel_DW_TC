#ifndef VOXEL_TEST_VOXEL_TERRAIN_MESH_REQUESTS_H
#define VOXEL_TEST_VOXEL_TERRAIN_MESH_REQUESTS_H

namespace zylann::voxel::tests {

void test_voxel_terrain_older_mesh_result_is_ignored();
void test_voxel_terrain_older_mesh_result_does_not_validate_collision();
void test_voxel_terrain_edits_share_mesh_task();
void test_voxel_terrain_replaced_block_is_meshed_again();
void test_voxel_terrain_dropped_mesh_task_with_later_edits();
void test_voxel_terrain_mesh_after_reload();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_TERRAIN_MESH_REQUESTS_H
