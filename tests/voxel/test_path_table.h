#ifndef VOXEL_TEST_PATH_TABLE_H
#define VOXEL_TEST_PATH_TABLE_H

namespace zylann::voxel::tests {

void test_path_table_auto_kind();
void test_path_table_chosen_kinds();
void test_path_table_boxes();
void test_path_table_collision_mask();
void test_path_table_costs_and_groups();
void test_path_table_invalid_arguments();
void test_path_table_saving();
void test_path_table_damaged_data();
void test_path_voxels_cache_updates();
void test_path_voxels_cache_replaced_models();
void test_path_voxels_cache_meshers();
void test_path_voxels_cache_threads();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_PATH_TABLE_H
