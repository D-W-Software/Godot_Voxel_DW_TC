#ifndef VOXEL_TEST_VOXEL_RAYCASTER_H
#define VOXEL_TEST_VOXEL_RAYCASTER_H

namespace zylann::voxel::tests {

void test_raycast_volume_random();
void test_raycast_nodes_random();
void test_raycast_nodes_one_by_one();
void test_raycast_nodes_ties();
void test_raycast_nodes_same_as_terrain();
void test_raycast_volume_gaps();
void test_raycast_nodes_borders();
void test_raycast_nodes_extremes();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_RAYCASTER_H
