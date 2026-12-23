#ifndef VOXEL_TEST_HUGE_AREAS_H
#define VOXEL_TEST_HUGE_AREAS_H

namespace zylann::voxel::tests {

void test_box3i_huge();
void test_get_sdf_interpolated_huge_positions();
void test_voxel_raycast_huge_distances();
void test_raycast_generic_world_huge_distances();
void test_voxel_raycast_until_exit();
void test_raycast_bounds();
void test_raycast_blocky_solid_outside_bounds();
void test_voxel_tool_do_box_huge();
#ifdef VOXEL_ENABLE_MESH_SDF
void test_stamp_sdf_huge();
#endif
void test_voxel_metadata_in_huge_area();
void test_blocky_random_tick_huge_area();
#ifdef VOXEL_ENABLE_MODIFIERS
void test_voxel_modifier_huge_area();
#endif

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_HUGE_AREAS_H
