#ifndef VOXEL_TEST_RAYCAST_H
#define VOXEL_TEST_RAYCAST_H

namespace zylann::voxel::tests {

void test_raycast_sdf();
void test_raycast_blocky();
void test_raycast_blocky_no_cache_graph();
void test_raycast_blocky_nearest_box();
void test_raycast_blocky_transformed_terrain();
void test_raycast_cubes();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_RAYCAST_H
