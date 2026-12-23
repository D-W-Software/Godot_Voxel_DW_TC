#ifndef VOXEL_TEST_VOXEL_LIGHT_H
#define VOXEL_TEST_VOXEL_LIGHT_H

namespace zylann::voxel::tests {

void test_voxel_light_torch_in_closed_room();
void test_voxel_light_open_and_close_wall();
void test_voxel_light_sky_under_overhang();
void test_voxel_light_remove_source();
void test_voxel_light_changed_blocks();
void test_voxel_light_across_block_borders();
void test_voxel_light_baked_model_properties();
void test_voxel_light_surface_hint_deep_cave();
void test_voxel_light_surface_hint_open_ground();
void test_voxel_light_surface_hint_none();
void test_voxel_mesher_blocky_light();
void test_voxel_mesher_blocky_light_disabled();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_VOXEL_LIGHT_H
