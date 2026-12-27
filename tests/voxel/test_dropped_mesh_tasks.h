#ifndef VOXEL_TEST_DROPPED_MESH_TASKS_H
#define VOXEL_TEST_DROPPED_MESH_TASKS_H

namespace zylann::voxel::tests {

void test_dropped_mesh_tasks_viewer_in_first_frame_fixed_lod();
void test_dropped_mesh_tasks_viewer_in_first_frame_octree();
void test_dropped_mesh_tasks_viewer_in_first_frame_clipbox();
void test_dropped_mesh_tasks_viewer_comes_back_fixed_lod();
void test_dropped_mesh_tasks_viewer_comes_back_octree();
void test_dropped_mesh_tasks_viewer_comes_back_clipbox();
void test_dropped_mesh_tasks_reload();
void test_dropped_mesh_tasks_mesher_change_octree();
void test_dropped_mesh_tasks_mesher_change_clipbox();
void test_dropped_mesh_tasks_mesher_change_clipbox_lods();
void test_dropped_mesh_tasks_generator_change();
void test_dropped_mesh_tasks_small_view_distance();
void test_dropped_mesh_tasks_far_lod_block();
void test_dropped_mesh_tasks_far_parent_lod_clipbox();
void test_dropped_mesh_tasks_remesh_while_loading_clipbox();
void test_dropped_mesh_tasks_leave_after_drop_octree();
void test_dropped_mesh_tasks_leave_after_updates_clipbox();

} // namespace zylann::voxel::tests

#endif // VOXEL_TEST_DROPPED_MESH_TASKS_H
