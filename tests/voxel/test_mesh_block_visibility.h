#ifndef VOXEL_TESTS_MESH_BLOCK_VISIBILITY_H
#define VOXEL_TESTS_MESH_BLOCK_VISIBILITY_H

namespace zylann::voxel::tests {

void test_mesh_block_visibility_flood();
void test_mesh_block_visibility_missing_blocks();
void test_mesh_block_visibility_flood_far_seeds();
void test_mesh_block_visibility_flood_bench();
void test_mesh_block_visibility_incremental();

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_MESH_BLOCK_VISIBILITY_H
