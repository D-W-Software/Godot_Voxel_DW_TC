#ifndef VOXEL_TEST_UNREADABLE_BLOCKS_H
#define VOXEL_TEST_UNREADABLE_BLOCKS_H

namespace zylann::voxel::tests {

void test_unreadable_blocks_schedule();
void test_unreadable_blocks_report();
void test_load_block_data_task_results();
void test_terrain_unreadable_block();
void test_terrain_always_unreadable_block();
void test_terrain_all_blocks_unreadable();
void test_terrain_unreadable_block_leaves_view();
void test_terrain_unreadable_block_stream_change();
void test_terrain_unreadable_block_outside_new_bounds();
void test_terrain_unreadable_block_lod_count_change();
void test_terrain_unreadable_block_waiting_to_be_saved();
void test_voxel_lod_terrain_late_answer_about_unreadable_block();
void test_voxel_terrain_unreadable_block_set_directly();
void test_voxel_terrain_unreadable_block_while_loading_is_off();
void test_voxel_terrain_light_below_unreadable_block();
#ifdef VOXEL_ENABLE_SQLITE
void test_terrain_locked_database();
#endif

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_UNREADABLE_BLOCKS_H
