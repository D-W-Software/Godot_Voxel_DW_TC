#ifndef VOXEL_TESTS_VOXEL_INSTANCER_H
#define VOXEL_TESTS_VOXEL_INSTANCER_H

namespace zylann::voxel::tests {

void test_instance_data_positions_outside_of_block();
void test_instance_data_positions_far_from_block();
void test_instance_data_serialization();
void test_instance_data_saved_many_times();
void test_instance_data_damaged();
void test_instance_data_of_newer_version();
void test_instance_data_too_large();
void test_voxel_stream_memory_instances();
void test_instance_layers_to_keep();
void test_instance_layers_to_keep_with_failed_read();
void test_instance_loading_with_failed_read();
void test_instance_ground_finder();
void test_instance_ground_finder_models();
void test_instance_generator_material_filter_issue774();
void test_instance_generator_material_filter_unexpected_data();
void test_instance_generator_octants();

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_VOXEL_INSTANCER_H
