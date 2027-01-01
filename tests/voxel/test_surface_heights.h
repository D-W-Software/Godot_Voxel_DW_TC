#ifndef VOXEL_TESTS_SURFACE_HEIGHTS_H
#define VOXEL_TESTS_SURFACE_HEIGHTS_H

namespace zylann::voxel::tests {

void test_surface_heights_flat();
void test_surface_heights_waves();
void test_surface_heights_noise_2d();
void test_surface_heights_image();
void test_surface_heights_none();
void test_surface_heights_light();
void test_surface_heights_light_load_above();
#ifdef ZN_GODOT_EXTENSION
void test_surface_heights_script();
#endif

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_SURFACE_HEIGHTS_H
