#include "tests.h"
#include "../util/profiling.h"
#include "../util/testing/test_options.h"

#include "util/test_box3i.h"
#include "util/test_container_funcs.h"
#include "util/test_expression_parser.h"
#include "util/test_flat_map.h"
#include "util/test_island_finder.h"
#include "util/test_math_funcs.h"
#include "util/test_noise.h"
#include "util/test_slot_map.h"
#include "util/test_spatial_lock.h"
#include "util/test_string_funcs.h"
#include "util/test_threaded_task_runner.h"

#include "voxel/test_block_serializer.h"
#include "voxel/test_blocky_baked_library.h"
#include "voxel/test_blocky_connected_textures.h"
#include "voxel/test_blocky_connectivity.h"
#include "voxel/test_blocky_face_sorter.h"
#include "voxel/test_blocky_light.h"
#include "voxel/test_blocky_meshing_bench.h"
#include "voxel/test_blocky_shader_data.h"
#include "voxel/test_blocky_side_connections.h"
#include "voxel/test_blocky_tangents.h"
#include "voxel/test_blocky_type_rotation.h"
#include "voxel/test_box_mover.h"
#include "voxel/test_collision_box_merger.h"
#include "voxel/test_connected_voxels.h"
#include "voxel/test_cubes_chunk_borders.h"
#include "voxel/test_curve_range.h"
#include "voxel/test_dropped_mesh_tasks.h"
#include "voxel/test_edition_funcs.h"
#include "voxel/test_huge_areas.h"
#include "voxel/test_mesh_block_visibility.h"
#include "voxel/test_octree.h"
#include "voxel/test_path_search.h"
#include "voxel/test_path_search_queue.h"
#include "voxel/test_path_steps.h"
#include "voxel/test_path_table.h"
#include "voxel/test_raycast.h"
#include "voxel/test_region_file.h"
#include "voxel/test_storage_funcs.h"
#include "voxel/test_unreadable_blocks.h"
#include "voxel/test_volume_meshes.h"
#include "voxel/test_volume_serializer.h"
#include "voxel/test_voxel_a_star_grid_3d.h"
#include "voxel/test_voxel_area_reader.h"
#include "voxel/test_voxel_blocky_model_cube.h"
#include "voxel/test_voxel_buffer.h"
#include "voxel/test_voxel_data_map.h"
#include "voxel/test_voxel_generator_multipass_cb.h"
#include "voxel/test_voxel_graph.h"
#include "voxel/test_voxel_instancer.h"
#include "voxel/test_voxel_light.h"
#include "voxel/test_voxel_lod_terrain_loading.h"
#include "voxel/test_voxel_lod_terrain_mesh_requests.h"
#include "voxel/test_voxel_mesher_cubes.h"
#include "voxel/test_voxel_raycaster.h"
#include "voxel/test_voxel_terrain_mesh_requests.h"
#include "voxel/test_voxel_terrain_saving.h"
#include "voxel/test_voxel_terrain_visibility_range.h"
#include "voxel/test_voxel_transfer.h"
#include "voxel/test_voxel_volume.h"

#ifdef VOXEL_ENABLE_BASIC_GENERATORS
#include "voxel/test_surface_heights.h"
#endif

#ifdef VOXEL_ENABLE_SMOOTH_MESHING
#include "voxel/test_transvoxel.h"
#include "voxel/test_turned_box_mover.h"
#ifdef VOXEL_ENABLE_GPU
#include "voxel/test_detail_rendering_gpu.h"
#endif
#endif

#ifdef VOXEL_ENABLE_FAST_NOISE_2
#include "fast_noise_2/test_fast_noise_2.h"
#endif

#ifdef VOXEL_ENABLE_SQLITE
#include "voxel/test_sqlite_database_copy.h"
#include "voxel/test_stream_sqlite.h"
#endif

#ifdef VOXEL_ENABLE_MESH_SDF
#include "voxel/test_mesh_sdf.h"
#endif

namespace zylann::voxel::tests {

#define VOXEL_TEST(fname)                                                                                              \
	if (options.can_run_print(#fname)) {                                                                               \
		ZN_PROFILE_SCOPE_NAMED(#fname);                                                                                \
		fname();                                                                                                       \
	}

void run_voxel_tests(const testing::TestOptions &options) {
	print_line("------------ Voxel tests begin -------------");

	using namespace zylann::tests;

	VOXEL_TEST(test_wrap);
	VOXEL_TEST(test_to_int32_saturated);
	VOXEL_TEST(test_float_vector_to_int_conversions);
	VOXEL_TEST(test_arithmetic_lshift);
	VOXEL_TEST(test_spot_noise_range_far_away);
	VOXEL_TEST(test_vector2i_get_area);
	VOXEL_TEST(test_color8_from_color);
	VOXEL_TEST(test_int32_to_string_base10);
	VOXEL_TEST(test_string_base10_to_int32);
	VOXEL_TEST(test_voxel_buffer_metadata);
	VOXEL_TEST(test_voxel_buffer_clear_metadata);
	VOXEL_TEST(test_voxel_buffer_equals_metadata);
	VOXEL_TEST(test_voxel_buffer_transform_metadata);
	VOXEL_TEST(test_voxel_buffer_metadata_gd);
	VOXEL_TEST(test_voxel_buffer_paste_masked);
	VOXEL_TEST(test_voxel_buffer_paste_masked_metadata);
	VOXEL_TEST(test_voxel_buffer_paste_masked_metadata_oob);
	VOXEL_TEST(test_voxel_buffer_paste_masked_destination);
	VOXEL_TEST(test_image_range_grid);
	VOXEL_TEST(test_box3i_intersects);
	VOXEL_TEST(test_box3i_for_inner_outline);
	VOXEL_TEST(test_voxel_data_map_paste_fill);
	VOXEL_TEST(test_voxel_data_map_paste_mask);
	VOXEL_TEST(test_voxel_data_map_paste_dst_mask);
	VOXEL_TEST(test_voxel_data_map_copy);
	VOXEL_TEST(test_voxel_light_torch_in_closed_room);
	VOXEL_TEST(test_voxel_light_open_and_close_wall);
	VOXEL_TEST(test_voxel_light_sky_under_overhang);
	VOXEL_TEST(test_voxel_light_remove_source);
	VOXEL_TEST(test_voxel_light_changed_blocks);
	VOXEL_TEST(test_voxel_light_across_block_borders);
	VOXEL_TEST(test_voxel_light_baked_model_properties);
	VOXEL_TEST(test_voxel_light_surface_hint_deep_cave);
	VOXEL_TEST(test_voxel_light_surface_hint_open_ground);
	VOXEL_TEST(test_voxel_light_surface_hint_none);
#ifdef VOXEL_ENABLE_BASIC_GENERATORS
	VOXEL_TEST(test_surface_heights_flat);
	VOXEL_TEST(test_surface_heights_waves);
	VOXEL_TEST(test_surface_heights_noise_2d);
	VOXEL_TEST(test_surface_heights_image);
	VOXEL_TEST(test_surface_heights_none);
	VOXEL_TEST(test_surface_heights_light);
	VOXEL_TEST(test_surface_heights_light_load_above);
#ifdef ZN_GODOT_EXTENSION
	VOXEL_TEST(test_surface_heights_script);
#endif
#endif
	VOXEL_TEST(test_voxel_mesher_blocky_light);
	VOXEL_TEST(test_voxel_mesher_blocky_light_disabled);
	VOXEL_TEST(test_voxel_mesher_blocky_colored_light);
	VOXEL_TEST(test_blocky_light_colored_geometry);
	VOXEL_TEST(test_blocky_light_colored_values);
	VOXEL_TEST(test_blocky_light_colored_white);
	VOXEL_TEST(test_blocky_light_colored_lod_skirts);
	VOXEL_TEST(test_blocky_light_colored_options);
	VOXEL_TEST(test_voxel_light_colored_white);
	VOXEL_TEST(test_voxel_light_colored_mix);
	VOXEL_TEST(test_voxel_light_colored_random_edits);
	VOXEL_TEST(test_voxel_light_other_formats);
	VOXEL_TEST(test_voxel_light_copy_mixed_formats);
	VOXEL_TEST(test_voxel_light_copy_without_light);
	VOXEL_TEST(test_voxel_light_model_color);
	VOXEL_TEST(test_voxel_light_paste_other_format);
	VOXEL_TEST(test_voxel_lod_terrain_dropped_load);
	VOXEL_TEST(test_voxel_lod_terrain_dropped_load_stays_too_far);
	VOXEL_TEST(test_voxel_lod_terrain_dropped_generation);
	VOXEL_TEST(test_dropped_mesh_tasks_viewer_in_first_frame_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_viewer_in_first_frame_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_viewer_in_first_frame_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_viewer_comes_back_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_viewer_comes_back_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_viewer_comes_back_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_reload);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_clipbox_lods);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_after_update_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_after_update_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_after_update_clipbox_lods);
	VOXEL_TEST(test_dropped_mesh_tasks_mesher_change_before_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_generator_change);
	VOXEL_TEST(test_dropped_mesh_tasks_small_view_distance);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_around_origin_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_above_origin_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_far_from_origin_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_around_origin_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_above_origin_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_far_from_origin_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_change_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_change_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_change_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_generated_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_generated_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_generated_full_load_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_generated_full_load_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_shrunk_bounds_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_shrunk_bounds_while_loading_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_shrunk_bounds_while_meshing_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_shrunk_bounds_while_meshing_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_changed_bounds_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_changed_bounds_inside_mesh_block_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_changed_bounds_without_generator_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_missing_blocks_without_generator);
	VOXEL_TEST(test_dropped_mesh_tasks_shrunk_bounds_while_loading_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_shrunk_bounds_while_lighting_fixed_lod);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_leave_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_after_edit_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_grown_bounds_leave_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_while_loading_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_after_edit_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_edit_behind_viewer_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_leave_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_join_behind_viewer_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_move_in_last_lod_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_change_full_load);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_change_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_change_while_loading_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_while_loading_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_two_viewers_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_while_meshing_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_mesh_block_size_change_while_meshing_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_unsaved_edits_outside_bounds_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_unsaved_edits_outside_bounds_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_change_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_change_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_raised_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_lowered_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_raised_while_loading_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_lowered_while_loading_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_change_full_load);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_change_full_load_while_saving);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_change_full_load_failed_save);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_while_saving);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_failed_save);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_full_load_old_content);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_full_load_mode_change);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_with_fewer_lods);
	VOXEL_TEST(test_dropped_mesh_tasks_queued_update_settings);
	VOXEL_TEST(test_dropped_mesh_tasks_queued_update_mesh_block_size);
	VOXEL_TEST(test_dropped_mesh_tasks_queued_update_restart_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_queued_update_restart_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_queued_update_destroyed_terrain);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_releases_saved_blocks);
	VOXEL_TEST(test_dropped_mesh_tasks_unsaved_edits_do_not_go_to_another_stream);
	VOXEL_TEST(test_dropped_mesh_tasks_restart_before_queued_update);
	VOXEL_TEST(test_dropped_mesh_tasks_lod_count_and_bounds_order);
	VOXEL_TEST(test_dropped_mesh_tasks_bounds_missing_blocks);
	VOXEL_TEST(test_dropped_mesh_tasks_far_lod_block);
	VOXEL_TEST(test_dropped_mesh_tasks_far_parent_lod_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_remesh_while_loading_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_saved_voxels_remesh_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_saved_voxels_generated_area_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_saved_voxels_mesher_change_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_saved_voxels_remesh_and_mesher_change_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_saved_voxels_leave_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_saved_voxels_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_after_drop_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_after_updates_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_while_applying_load_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_leave_while_applying_load_octree);
	VOXEL_TEST(test_dropped_mesh_tasks_apply_load_while_leaving_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_join_while_applying_load_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_apply_load_while_joining_clipbox);
	VOXEL_TEST(test_dropped_mesh_tasks_apply_load_while_requesting_octree);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_is_ignored_octree);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_is_ignored_clipbox);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_is_ignored_while_loading_octree);
	VOXEL_TEST(test_voxel_lod_terrain_split_while_editing_octree);
	VOXEL_TEST(test_voxel_lod_terrain_join_while_editing_octree);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_queued_last_octree);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_queued_last_clipbox);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_does_not_validate_octree);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_does_not_validate_clipbox);
	VOXEL_TEST(test_voxel_lod_terrain_older_mesh_result_keeps_visuals_clipbox);
	VOXEL_TEST(test_voxel_lod_terrain_edit_far_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_edit_far_big_mesh_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_edit_far_block_beside_split_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_edit_far_block_while_parent_loads_octree);
	VOXEL_TEST(test_voxel_lod_terrain_edit_beside_unloaded_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_edit_far_block_beside_unloaded_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_hide_block_beside_unloaded_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_edit_partly_unloaded_block_octree);
	VOXEL_TEST(test_voxel_lod_terrain_bounds_away_from_origin_octree);
	VOXEL_TEST(test_voxel_lod_terrain_parent_shows_saved_edit_octree);
	VOXEL_TEST(test_voxel_terrain_mesh_visibility_range_property);
	VOXEL_TEST(test_voxel_terrain_older_mesh_result_is_ignored);
	VOXEL_TEST(test_voxel_terrain_older_mesh_result_does_not_validate_collision);
	VOXEL_TEST(test_voxel_terrain_edits_share_mesh_task);
	VOXEL_TEST(test_voxel_terrain_replaced_block_is_meshed_again);
	VOXEL_TEST(test_voxel_terrain_dropped_mesh_task_with_later_edits);
	VOXEL_TEST(test_voxel_terrain_mesh_after_reload);
	VOXEL_TEST(test_voxel_mesh_block_visibility_range);
	VOXEL_TEST(test_unreadable_blocks_schedule);
	VOXEL_TEST(test_unreadable_blocks_report);
	VOXEL_TEST(test_load_block_data_task_results);
	VOXEL_TEST(test_terrain_unreadable_block);
	VOXEL_TEST(test_terrain_always_unreadable_block);
	VOXEL_TEST(test_terrain_all_blocks_unreadable);
	VOXEL_TEST(test_terrain_unreadable_block_leaves_view);
	VOXEL_TEST(test_terrain_unreadable_block_stream_change);
	VOXEL_TEST(test_terrain_unreadable_block_outside_new_bounds);
	VOXEL_TEST(test_terrain_unreadable_block_lod_count_change);
	VOXEL_TEST(test_terrain_unreadable_block_waiting_to_be_saved);
	VOXEL_TEST(test_voxel_lod_terrain_late_answer_about_unreadable_block);
	VOXEL_TEST(test_voxel_terrain_unreadable_block_set_directly);
	VOXEL_TEST(test_voxel_terrain_unreadable_block_while_loading_is_off);
	VOXEL_TEST(test_voxel_terrain_light_below_unreadable_block);
#ifdef VOXEL_ENABLE_SQLITE
	VOXEL_TEST(test_terrain_locked_database);
#endif
	VOXEL_TEST(test_voxel_terrain_older_save_completes_before_reload);
	VOXEL_TEST(test_voxel_terrain_older_save_does_not_overwrite_newer);
	VOXEL_TEST(test_voxel_terrain_reload_block_saved_while_loaded);
	VOXEL_TEST(test_voxel_terrain_failed_save_keeps_edit);
	VOXEL_TEST(test_voxel_terrain_failed_write_of_region_file);
	VOXEL_TEST(test_voxel_terrain_failed_save_is_saved_again);
	VOXEL_TEST(test_voxel_terrain_retried_save_does_not_overwrite_newer);
	VOXEL_TEST(test_voxel_terrain_restart_keeps_pending_saves);
	VOXEL_TEST(test_voxel_terrain_restart_keeps_failed_saves);
	VOXEL_TEST(test_voxel_terrain_restart_releases_saved_blocks);
	VOXEL_TEST(test_voxel_terrain_unsaved_blocks_do_not_go_to_another_stream);
	VOXEL_TEST(test_voxel_terrain_save_unloaded_blocks_without_automatic_loading);
	VOXEL_TEST(test_voxel_terrain_failed_save_without_automatic_loading_is_reported);
	VOXEL_TEST(test_voxel_terrain_reload_while_saving_with_light);
	VOXEL_TEST(test_block_save_tracker);
	VOXEL_TEST(test_block_save_tracker_is_failed);
	VOXEL_TEST(test_block_save_tracker_forgets_saved_blocks);
	VOXEL_TEST(test_block_save_tracker_groups);
	VOXEL_TEST(test_block_save_tracker_overlapping_groups);
	VOXEL_TEST(test_block_save_tracker_failed_groups);
	VOXEL_TEST(test_voxel_terrain_save_flushes_once);
	VOXEL_TEST(test_voxel_terrain_save_without_voxels_still_flushes);
	VOXEL_TEST(test_voxel_terrain_removed_while_saving);
	VOXEL_TEST(test_voxel_terrain_failed_save_is_reported_until_saved);
	VOXEL_TEST(test_voxel_terrain_older_save_after_restart_does_not_overwrite_newer);
	VOXEL_TEST(test_voxel_terrain_generator_output_does_not_overwrite_edit);
	VOXEL_TEST(test_voxel_terrain_generator_output_does_not_change_failures);
	VOXEL_TEST(test_voxel_terrain_save_without_voxels_fails);
	VOXEL_TEST(test_voxel_lod_terrain_older_save_does_not_overwrite_newer);
	VOXEL_TEST(test_voxel_terrain_saves_refused_blocks_again);
	VOXEL_TEST(test_voxel_lod_terrain_saves_refused_lod_again);
	VOXEL_TEST(test_voxel_terrain_refused_blocks_do_not_overwrite_newer);
	VOXEL_TEST(test_voxel_terrain_older_save_does_not_overwrite_refused_block);
	VOXEL_TEST(test_voxel_terrain_refused_blocks_do_not_go_to_another_stream);
	VOXEL_TEST(test_voxel_terrain_save_while_loading_goes_on);
	VOXEL_TEST(test_voxel_terrain_reload_while_urgent_save_waits);
	VOXEL_TEST(test_save_task_priority);
#ifdef VOXEL_ENABLE_INSTANCER
	VOXEL_TEST(test_older_instances_save_does_not_overwrite_newer);
#endif
#ifdef VOXEL_ENABLE_SQLITE
	VOXEL_TEST(test_voxel_terrain_failed_flush_is_reported);
	VOXEL_TEST(test_voxel_terrain_save_includes_unloaded_blocks);
	VOXEL_TEST(test_voxel_terrain_save_writes_cached_blocks);
	VOXEL_TEST(test_voxel_terrain_changes_while_saving);
	VOXEL_TEST(test_voxel_terrains_save_to_the_same_stream);
	VOXEL_TEST(test_voxel_stream_sqlite_flush_without_cached_blocks);
	VOXEL_TEST(test_voxel_terrain_save_again_after_failed_flush);
	VOXEL_TEST(test_voxel_terrain_save_after_failed_automatic_flush);
	VOXEL_TEST(test_voxel_lod_terrain_full_load_of_locked_database);
#endif
	VOXEL_TEST(test_encode_weights_packed_u16);
	VOXEL_TEST(test_copy_3d_region_zxy);
	VOXEL_TEST(test_voxel_graph_invalid_connection);
	VOXEL_TEST(test_voxel_graph_generator_default_graph_compilation);
	VOXEL_TEST(test_voxel_graph_sphere_on_plane);
	VOXEL_TEST(test_voxel_graph_clamp_simplification);
	VOXEL_TEST(test_voxel_graph_generator_expressions);
	VOXEL_TEST(test_voxel_graph_generator_expressions_2);
	VOXEL_TEST(test_voxel_graph_generator_texturing);
	VOXEL_TEST(test_voxel_graph_equivalence_merging);
	VOXEL_TEST(test_voxel_graph_generate_block_with_input_sdf);
	VOXEL_TEST(test_voxel_graph_functions_pass_through);
	VOXEL_TEST(test_voxel_graph_functions_nested_pass_through);
	VOXEL_TEST(test_voxel_graph_functions_autoconnect);
	VOXEL_TEST(test_voxel_graph_functions_io_mismatch);
	VOXEL_TEST(test_voxel_graph_functions_misc);
#ifdef VOXEL_ENABLE_GPU
	VOXEL_TEST(test_voxel_graph_issue461);
#endif
	VOXEL_TEST(test_voxel_graph_fuzzing);
#ifdef VOXEL_ENABLE_FAST_NOISE_2
	VOXEL_TEST(test_voxel_graph_issue427);
#ifdef TOOLS_ENABLED
	VOXEL_TEST(test_voxel_graph_hash);
#endif
#endif
#ifdef VOXEL_ENABLE_GPU
	VOXEL_TEST(test_voxel_graph_issue471);
#endif
	VOXEL_TEST(test_voxel_graph_unused_single_texture_output);
	VOXEL_TEST(test_voxel_graph_spots2d_optimized_execution_map);
	VOXEL_TEST(test_voxel_graph_unused_inner_output);
	VOXEL_TEST(test_voxel_graph_function_execute);
	VOXEL_TEST(test_voxel_graph_image);
	VOXEL_TEST(test_voxel_graph_many_weight_outputs);
	VOXEL_TEST(test_voxel_graph_many_subdivisions);
	VOXEL_TEST(test_voxel_graph_non_square_image);
	VOXEL_TEST(test_voxel_graph_empty_image);
	VOXEL_TEST(test_voxel_graph_4_default_weights);
	VOXEL_TEST(test_island_finder);
	VOXEL_TEST(test_unordered_remove_if);
	VOXEL_TEST(test_instance_data_positions_outside_of_block);
	VOXEL_TEST(test_instance_data_positions_far_from_block);
	VOXEL_TEST(test_instance_data_serialization);
	VOXEL_TEST(test_instance_data_saved_many_times);
	VOXEL_TEST(test_instance_data_damaged);
	VOXEL_TEST(test_instance_data_of_newer_version);
	VOXEL_TEST(test_instance_data_too_large);
	VOXEL_TEST(test_transform_3d_array_zxy);
	VOXEL_TEST(test_transform_3d_array_zxy_all_bases);
	VOXEL_TEST(test_voxel_a_star_grid_3d_reads_chunks_once);
	VOXEL_TEST(test_octree_update);
	VOXEL_TEST(test_octree_find_in_box);
	VOXEL_TEST(test_get_curve_monotonic_sections);
	VOXEL_TEST(test_voxel_buffer_create);
	VOXEL_TEST(test_block_serializer);
	VOXEL_TEST(test_block_serializer_stream_peer);
	VOXEL_TEST(test_block_serializer_metadata_variants);
	VOXEL_TEST(test_block_serializer_saved_metadata);
	VOXEL_TEST(test_block_serializer_invalid_metadata);
	VOXEL_TEST(test_block_serializer_metadata_not_encodable);
	VOXEL_TEST(test_block_serializer_metadata_written_size);
	VOXEL_TEST(test_block_serializer_old_versions);
	VOXEL_TEST(test_block_serializer_old_versions_invalid);
	VOXEL_TEST(test_block_serializer_invalid_voxel_data);
	VOXEL_TEST(test_block_serializer_reused_buffer);
	VOXEL_TEST(test_decode_variant_invalid);
	VOXEL_TEST(test_variant_decoder);
	VOXEL_TEST(test_region_file);
	VOXEL_TEST(test_voxel_stream_region_files);
	VOXEL_TEST(test_voxel_stream_region_files_lods);
	VOXEL_TEST(test_region_file_failed_writes);
	VOXEL_TEST(test_region_file_failed_header);
	VOXEL_TEST(test_region_file_failed_creation);
	VOXEL_TEST(test_region_file_truncated);
	VOXEL_TEST(test_region_file_failed_migration);
	VOXEL_TEST(test_region_file_failed_opening);
	VOXEL_TEST(test_voxel_stream_region_files_close_oldest);
	VOXEL_TEST(test_voxel_stream_region_files_failed_closing);
	VOXEL_TEST(test_voxel_stream_region_files_failed_closing_of_all);
	VOXEL_TEST(test_voxel_stream_region_files_failed_metadata);
	VOXEL_TEST(test_voxel_stream_region_files_failed_opening_of_metadata);
	VOXEL_TEST(test_voxel_stream_region_files_failed_loading);
	VOXEL_TEST(test_voxel_stream_region_files_failed_conversion);
	VOXEL_TEST(test_voxel_stream_region_files_conversion);
	VOXEL_TEST(test_voxel_stream_region_files_repeated_conversion);
	VOXEL_TEST(test_voxel_stream_region_files_refused_conversion);
	VOXEL_TEST(test_voxel_stream_region_files_unsupported_settings);
	VOXEL_TEST(test_voxel_stream_region_files_limits);
	VOXEL_TEST(test_voxel_stream_region_files_too_large_blocks);
	VOXEL_TEST(test_region_file_full);
	VOXEL_TEST(test_voxel_stream_region_files_unsupported_metadata);
#ifdef VOXEL_ENABLE_FAST_NOISE_2
	VOXEL_TEST(test_fast_noise_2_basic);
	VOXEL_TEST(test_fast_noise_2_empty_encoded_node_tree);
#endif
	VOXEL_TEST(test_run_blocky_random_tick);
	VOXEL_TEST(test_flat_map);
	VOXEL_TEST(test_expression_parser);
	VOXEL_TEST(test_voxel_mesher_cubes);
	VOXEL_TEST(test_cubes_chunk_borders);
	VOXEL_TEST(test_cubes_chunk_borders_lod);
	VOXEL_TEST(test_cubes_chunk_borders_air_padding);
	VOXEL_TEST(test_cubes_surface_materials);
	VOXEL_TEST(test_cubes_chunk_borders_terrain_bounds);
	VOXEL_TEST(test_cubes_chunk_borders_terrain_view);
	VOXEL_TEST(test_blocky_library_bake_again);
	VOXEL_TEST(test_blocky_library_bake_fluids_again);
	VOXEL_TEST(test_blocky_library_too_many_fluids);
	VOXEL_TEST(test_blocky_connectivity_pair_bits);
	VOXEL_TEST(test_blocky_connectivity);
	VOXEL_TEST(test_blocky_connectivity_tall_buffer);
	VOXEL_TEST(test_blocky_connectivity_bench);
	VOXEL_TEST(test_blocky_face_sorter_reference);
	VOXEL_TEST(test_blocky_face_sorter_not_needed);
	VOXEL_TEST(test_blocky_face_sorter_planes);
	VOXEL_TEST(test_blocky_face_sorter_cubes);
	VOXEL_TEST(test_blocky_face_sorter_models);
	VOXEL_TEST(test_blocky_face_sorter_parallel_faces);
	VOXEL_TEST(test_blocky_face_sorter_overlays);
	VOXEL_TEST(test_blocky_face_sorter_inseparable_faces);
	VOXEL_TEST(test_blocky_face_sorter_unsortable);
	VOXEL_TEST(test_blocky_face_sorter_mesher);
	VOXEL_TEST(test_blocky_face_sorter_bench);
	VOXEL_TEST(test_blocky_side_connections_properties);
	VOXEL_TEST(test_blocky_side_connections_cube);
	VOXEL_TEST(test_blocky_side_connections_rotated_cube);
	VOXEL_TEST(test_blocky_side_connections_low_cube);
	VOXEL_TEST(test_blocky_side_connections_mesh);
	VOXEL_TEST(test_blocky_side_connections_rotated_mesh);
	VOXEL_TEST(test_blocky_side_connections_two_surfaces);
	VOXEL_TEST(test_blocky_side_connections_rebake);
	VOXEL_TEST(test_blocky_tangents_box);
	VOXEL_TEST(test_blocky_tangents_rotated_cube);
	VOXEL_TEST(test_blocky_tangents_mirrored_uvs);
	VOXEL_TEST(test_blocky_tangents_kept_from_mesh);
	VOXEL_TEST(test_blocky_tangents_shared_vertices);
	VOXEL_TEST(test_blocky_tangents_uvs_without_area);
	VOXEL_TEST(test_blocky_tangents_mixed_models);
	VOXEL_TEST(test_blocky_connected_textures_patterns);
	VOXEL_TEST(test_blocky_connected_textures_rotations);
	VOXEL_TEST(test_blocky_connected_textures_groups);
	VOXEL_TEST(test_blocky_connected_textures_block_borders);
	VOXEL_TEST(test_blocky_connected_textures_shading);
	VOXEL_TEST(test_blocky_connected_textures_mesh_models);
	VOXEL_TEST(test_blocky_connected_textures_overlay);
	VOXEL_TEST(test_blocky_connected_textures_cutout);
	VOXEL_TEST(test_blocky_connected_textures_unconnected);
	VOXEL_TEST(test_blocky_shader_data_properties);
	VOXEL_TEST(test_blocky_shader_data_vertices);
	VOXEL_TEST(test_blocky_shader_data_lod_skirts);
	VOXEL_TEST(test_blocky_shader_data_lod_skirts_all_sides);
	VOXEL_TEST(test_blocky_shader_data_overlays);
	VOXEL_TEST(test_blocky_shader_data_tangents);
	VOXEL_TEST(test_blocky_shader_data_clamped_offsets);
	VOXEL_TEST(test_blocky_shader_data_occlusion_options);
	VOXEL_TEST(test_blocky_shader_data_disabled);
	VOXEL_TEST(test_blocky_meshing_bench_ungrouped);
	VOXEL_TEST(test_blocky_meshing_bench_grouped);
	VOXEL_TEST(test_mesh_block_visibility_flood);
	VOXEL_TEST(test_mesh_block_visibility_missing_blocks);
	VOXEL_TEST(test_mesh_block_visibility_flood_far_seeds);
	VOXEL_TEST(test_mesh_block_visibility_flood_bench);
	VOXEL_TEST(test_mesh_block_visibility_incremental);
	VOXEL_TEST(test_threaded_task_runner_misc);
	VOXEL_TEST(test_threaded_task_runner_debug_names);
	VOXEL_TEST(test_threaded_task_runner_wake_up);
	VOXEL_TEST(test_threaded_task_runner_failed_thread_start);
	VOXEL_TEST(test_threaded_task_runner_wait_for_added_tasks);
	VOXEL_TEST(test_threaded_task_runner_wait_for_postponed_tasks);
	VOXEL_TEST(test_threaded_task_runner_wait_for_random_tasks);
	VOXEL_TEST(test_threaded_task_runner_cancel_postponed_task);
	VOXEL_TEST(test_threaded_task_runner_urgent_tasks);
	VOXEL_TEST(test_threaded_task_runner_urgent_tasks_sorted_again);
	VOXEL_TEST(test_threaded_task_runner_urgent_tasks_after_maximum_priority);
	VOXEL_TEST(test_threaded_task_runner_urgent_serial_tasks);
	VOXEL_TEST(test_threaded_task_runner_order_without_urgent_tasks);
	VOXEL_TEST(test_task_priority_values);
#ifdef VOXEL_ENABLE_MESH_SDF
	VOXEL_TEST(test_voxel_mesh_sdf_issue463);
#endif
#ifdef VOXEL_ENABLE_SMOOTH_MESHING
#ifdef VOXEL_ENABLE_GPU
	VOXEL_TEST(test_normalmap_render_gpu);
#endif
#endif
	VOXEL_TEST(test_slot_map);
	VOXEL_TEST(test_box_blur);
	VOXEL_TEST(test_threaded_task_postponing);
	VOXEL_TEST(test_spatial_lock_misc);
	VOXEL_TEST(test_spatial_lock_spam);
	VOXEL_TEST(test_spatial_lock_dependent_map_chunks);
	VOXEL_TEST(test_discord_soakil_copypaste);
#ifdef VOXEL_ENABLE_SQLITE
	VOXEL_TEST(test_voxel_stream_sqlite_key_string_csd_encoding);
	VOXEL_TEST(test_voxel_stream_sqlite_key_blob80_encoding);
	VOXEL_TEST(test_voxel_stream_sqlite_basic);
	VOXEL_TEST(test_voxel_stream_sqlite_coordinate_format);
	VOXEL_TEST(test_voxel_stream_sqlite_transaction_recovery);
	VOXEL_TEST(test_voxel_stream_sqlite_flush_failure);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_cached_blocks);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_while_write_locked);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_while_read_locked);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_with_failed_read);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_without_path);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_while_flushing);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_with_flush_before_reading);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_with_flush_while_reading);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_with_damaged_page);
	VOXEL_TEST(test_voxel_stream_sqlite_failed_lock_while_opening);
	VOXEL_TEST(test_voxel_stream_sqlite_failed_lock_while_creating);
	VOXEL_TEST(test_voxel_stream_sqlite_create_with_several_connections);
	VOXEL_TEST(test_voxel_stream_sqlite_several_meta_rows);
	VOXEL_TEST(test_voxel_stream_sqlite_flush_block_failure);
	VOXEL_TEST(test_voxel_stream_sqlite_change_path_after_flush_failure);
	VOXEL_TEST(test_voxel_stream_sqlite_no_database_path);
	VOXEL_TEST(test_sqlite_database_copy_cached_blocks);
	VOXEL_TEST(test_sqlite_database_copy_between_saves);
	VOXEL_TEST(test_sqlite_database_copy_while_loads_wait);
	VOXEL_TEST(test_sqlite_database_copy_invalid_paths);
	VOXEL_TEST(test_sqlite_database_copy_to_itself);
	VOXEL_TEST(test_sqlite_database_copy_of_missing_database);
	VOXEL_TEST(test_sqlite_database_copy_while_locked);
	VOXEL_TEST(test_sqlite_database_copy_to_full_disk);
	VOXEL_TEST(test_sqlite_database_copy_with_io_errors);
	VOXEL_TEST(test_sqlite_database_copy_failed_replacement);
	VOXEL_TEST(test_sqlite_database_copy_beside_files_of_earlier_copy);
	VOXEL_TEST(test_sqlite_database_copy_of_write_ahead_log);
	VOXEL_TEST(test_sqlite_database_copy_while_another_connection_writes);
	VOXEL_TEST(test_sqlite_database_copy_after_changing_path);
	VOXEL_TEST(test_sqlite_database_copy_after_releasing_stream);
	VOXEL_TEST(test_sqlite_database_copy_twice_at_once);
	VOXEL_TEST(test_sqlite_database_copy_during_another_copy);
	VOXEL_TEST(test_sqlite_database_copy_task_never_run);
	VOXEL_TEST(test_voxel_stream_cache_erase_blocks);
#ifdef VOXEL_ENABLE_INSTANCER
	VOXEL_TEST(test_voxel_stream_sqlite_instances_kept_when_saving_voxels);
	VOXEL_TEST(test_voxel_stream_sqlite_save_empty_instances);
	VOXEL_TEST(test_voxel_stream_sqlite_instances_after_flush_failure);
	VOXEL_TEST(test_voxel_stream_sqlite_damaged_instances);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_cached_instances);
	VOXEL_TEST(test_voxel_stream_sqlite_load_all_with_damaged_instances);
	VOXEL_TEST(test_voxel_stream_sqlite_locked_while_loading_instances);
	VOXEL_TEST(test_voxel_stream_sqlite_too_many_instances);
#endif
#endif
	VOXEL_TEST(test_sdf_hemisphere);
	VOXEL_TEST(test_fnl_range);
	VOXEL_TEST(test_voxel_buffer_set_channel_bytes);
	VOXEL_TEST(test_voxel_buffer_get_channel_bytes);
	VOXEL_TEST(test_voxel_buffer_issue769);
	VOXEL_TEST(test_voxel_buffer_sdf_3d_texture_invalid_arguments);
	VOXEL_TEST(test_voxel_format_invalid_arguments);
	VOXEL_TEST(test_voxel_buffer_rotate_90);
	VOXEL_TEST(test_voxel_buffer_mirror);
	VOXEL_TEST(test_voxel_blocky_model_cube_invalid_side);
	VOXEL_TEST(test_voxel_blocky_model_cube_custom_collision_box);
	VOXEL_TEST(test_raycast_sdf);
	VOXEL_TEST(test_raycast_blocky);
	VOXEL_TEST(test_raycast_blocky_no_cache_graph);
	VOXEL_TEST(test_raycast_blocky_nearest_box);
	VOXEL_TEST(test_raycast_blocky_transformed_terrain);
	VOXEL_TEST(test_raycast_cubes);
	VOXEL_TEST(test_box3i_huge);
	VOXEL_TEST(test_get_sdf_interpolated_huge_positions);
	VOXEL_TEST(test_voxel_raycast_huge_distances);
	VOXEL_TEST(test_raycast_generic_world_huge_distances);
	VOXEL_TEST(test_voxel_raycast_until_exit);
	VOXEL_TEST(test_raycast_bounds);
	VOXEL_TEST(test_raycast_blocky_solid_outside_bounds);
	VOXEL_TEST(test_raycast_volume_random);
	VOXEL_TEST(test_raycast_nodes_random);
	VOXEL_TEST(test_raycast_nodes_one_by_one);
	VOXEL_TEST(test_raycast_nodes_ties);
	VOXEL_TEST(test_raycast_nodes_same_as_terrain);
	VOXEL_TEST(test_raycast_volume_gaps);
	VOXEL_TEST(test_raycast_nodes_borders);
	VOXEL_TEST(test_raycast_nodes_extremes);
	VOXEL_TEST(test_voxel_tool_do_box_huge);
	VOXEL_TEST(test_connected_voxels_random_worlds);
	VOXEL_TEST(test_connected_voxels_random_shapes_moved);
	VOXEL_TEST(test_connected_voxels_limits);
	VOXEL_TEST(test_connected_voxels_limit_of_distance);
	VOXEL_TEST(test_connected_voxels_not_loaded);
	VOXEL_TEST(test_connected_voxels_bounds);
	VOXEL_TEST(test_connected_voxels_sides_and_groups);
	VOXEL_TEST(test_connected_voxels_large_ids);
	VOXEL_TEST(test_connected_voxels_filter_answers);
	VOXEL_TEST(test_connected_voxels_filter_changes_voxels);
	VOXEL_TEST(test_connected_voxels_during_edits);
	VOXEL_TEST(test_blocky_type_rotation_baked_models_default_not_turned);
	VOXEL_TEST(test_blocky_type_rotation_baked_models);
	VOXEL_TEST(test_blocky_type_rotation_models);
	VOXEL_TEST(test_blocky_type_rotation_own_models);
	VOXEL_TEST(test_blocky_type_rotation_random_buffers);
	VOXEL_TEST(test_blocky_type_rotation_unmapped_ids);
	VOXEL_TEST(test_voxel_transfer_random_worlds);
	VOXEL_TEST(test_voxel_transfer_lift_refusals);
	VOXEL_TEST(test_voxel_transfer_place_refusals);
	VOXEL_TEST(test_voxel_transfer_formats);
	VOXEL_TEST(test_voxel_transfer_buffer_in_use);
	VOXEL_TEST(test_voxel_transfer_without_streaming);
	VOXEL_TEST(test_voxel_transfer_during_edits);
	VOXEL_TEST(test_top_voxels_random);
	VOXEL_TEST(test_top_voxels_block_borders);
	VOXEL_TEST(test_top_voxels_read_count);
	VOXEL_TEST(test_top_voxels_no_generator_call);
	VOXEL_TEST(test_top_voxels_huge_boxes);
	VOXEL_TEST(test_top_voxels_deep_channels);
	VOXEL_TEST(test_top_voxels_during_edits);
	VOXEL_TEST(test_top_voxels_during_loading);
	VOXEL_TEST(test_voxel_volume_random_edits);
	VOXEL_TEST(test_voxel_volume_erase_with_shapes);
	VOXEL_TEST(test_voxel_volume_limit);
	VOXEL_TEST(test_voxel_volume_huge_coordinates);
	VOXEL_TEST(test_voxel_volume_deep_channels);
	VOXEL_TEST(test_voxel_volume_format_change);
	VOXEL_TEST(test_voxel_volume_reads_during_edits);
	VOXEL_TEST(test_voxel_volume_freed_before_tool);
	VOXEL_TEST(test_volume_meshes_request_counts);
	VOXEL_TEST(test_volume_meshes_edit_during_meshing);
	VOXEL_TEST(test_volume_meshes_show_single_moments);
	VOXEL_TEST(test_volume_meshes_threaded_resources);
	VOXEL_TEST(test_volume_meshes_changes_during_tasks);
	VOXEL_TEST(test_volume_meshes_disabled);
	VOXEL_TEST(test_volume_shapes_request_counts);
	VOXEL_TEST(test_volume_shapes_changes_during_tasks);
	VOXEL_TEST(test_collision_box_merger_cubes);
	VOXEL_TEST(test_collision_box_merger_models);
	VOXEL_TEST(test_collision_box_merger_random_cubes);
	VOXEL_TEST(test_collision_box_merger_random_models);
	VOXEL_TEST(test_collision_box_merger_box_counts);
	VOXEL_TEST(test_volume_serializer_random_volumes);
	VOXEL_TEST(test_volume_serializer_order_of_edits);
	VOXEL_TEST(test_volume_serializer_light);
	VOXEL_TEST(test_volume_serializer_version_1);
	VOXEL_TEST(test_volume_serializer_cut_data);
	VOXEL_TEST(test_volume_serializer_random_damage);
	VOXEL_TEST(test_volume_serializer_invalid_header);
	VOXEL_TEST(test_volume_serializer_invalid_blocks);
	VOXEL_TEST(test_volume_serializer_invalid_metadata);
	VOXEL_TEST(test_volume_serializer_limits);
	VOXEL_TEST(test_voxel_data_get_voxels_in_box);
	VOXEL_TEST(test_voxel_data_get_voxels_in_box_consistency);
	VOXEL_TEST(test_voxel_data_get_voxels_in_box_unloading);
	VOXEL_TEST(test_voxel_data_get_voxels_in_box_generator_edits);
	VOXEL_TEST(test_box_mover_same_results);
	VOXEL_TEST(test_box_mover_huge_areas);
	VOXEL_TEST(test_box_mover_keeps_buffers);
	VOXEL_TEST(test_box_mover_nested_in_generator);
	VOXEL_TEST(test_box_mover_steps_at_any_speed);
	VOXEL_TEST(test_box_mover_too_high_steps);
	VOXEL_TEST(test_box_mover_steps_under_overhangs);
	VOXEL_TEST(test_box_mover_step_directions);
	VOXEL_TEST(test_box_mover_keeps_margin);
	VOXEL_TEST(test_box_mover_does_not_enter_walls);
	VOXEL_TEST(test_box_mover_random_worlds);
	VOXEL_TEST(test_box_mover_random_worlds_falling_option);
	VOXEL_TEST(test_box_mover_falling_onto_edges);
	VOXEL_TEST(test_box_mover_far_from_origin);
	VOXEL_TEST(test_box_mover_reports_ground);
	VOXEL_TEST(test_box_mover_reports_sides);
	VOXEL_TEST(test_box_mover_reports_loaded_area);
	VOXEL_TEST(test_box_mover_batch_same_results);
	VOXEL_TEST(test_box_mover_batch_box_count);
	VOXEL_TEST(test_box_mover_batch_keeps_arrays);
	VOXEL_TEST(test_box_mover_batch_nested_in_generator);
	VOXEL_TEST(test_box_mover_bench);
	VOXEL_TEST(test_turned_box_mover_random_volumes);
	VOXEL_TEST(test_turned_box_mover_closed_rooms);
	VOXEL_TEST(test_turned_box_mover_same_as_move_box);
	VOXEL_TEST(test_turned_box_mover_rests_on_slopes);
	VOXEL_TEST(test_turned_box_mover_walks_on_slopes);
	VOXEL_TEST(test_turned_box_mover_way);
	VOXEL_TEST(test_turned_box_mover_lets_out);
	VOXEL_TEST(test_turned_box_mover_climbs_leaning_steps);
	VOXEL_TEST(test_turned_box_mover_climbs_when_falling);
	VOXEL_TEST(test_turned_box_mover_slides);
	VOXEL_TEST(test_turned_box_mover_stuck);
	VOXEL_TEST(test_turned_box_mover_buried);
	VOXEL_TEST(test_turned_box_mover_unloaded);
	VOXEL_TEST(test_turned_box_mover_scales);
	VOXEL_TEST(test_path_voxel_reader);
	VOXEL_TEST(test_path_voxel_reader_generator_edits);
	VOXEL_TEST(test_path_voxel_reader_keeps_buffers);
	VOXEL_TEST(test_path_search_examples);
	VOXEL_TEST(test_path_search_order);
	VOXEL_TEST(test_path_search_start_and_target);
	VOXEL_TEST(test_path_search_surface);
	VOXEL_TEST(test_path_search_limits);
	VOXEL_TEST(test_path_search_cancel);
	VOXEL_TEST(test_path_search_keeps_buffers);
	VOXEL_TEST(test_path_search_far_away);
	VOXEL_TEST(test_path_search_random_worlds);
	VOXEL_TEST(test_path_search_cheap_voxels);
	VOXEL_TEST(test_path_search_similar_costs);
	VOXEL_TEST(test_path_search_boxes);
	VOXEL_TEST(test_path_search_bench);
	VOXEL_TEST(test_path_search_queue_order);
	VOXEL_TEST(test_path_search_queue_low_priorities);
	VOXEL_TEST(test_path_search_queue_parts);
	VOXEL_TEST(test_path_search_queue_cancel);
	VOXEL_TEST(test_path_search_queue_replaced_terrain);
	VOXEL_TEST(test_path_search_queue_task_count);
	VOXEL_TEST(test_path_search_queue_threads);
	VOXEL_TEST(test_path_search_queue_threads_short);
	VOXEL_TEST(test_path_steps_examples);
	VOXEL_TEST(test_path_steps_hold);
	VOXEL_TEST(test_path_steps_costs);
	VOXEL_TEST(test_path_steps_narrow_gaps);
	VOXEL_TEST(test_path_steps_beside_closed);
	VOXEL_TEST(test_path_steps_liquid_at_corner);
	VOXEL_TEST(test_path_steps_liquid_at_corner_of_slabs);
	VOXEL_TEST(test_path_steps_short_touch);
	VOXEL_TEST(test_path_steps_hanging_widths);
	VOXEL_TEST(test_path_steps_far_away);
	VOXEL_TEST(test_path_steps_keeps_buffers);
	VOXEL_TEST(test_path_steps_box);
	VOXEL_TEST(test_path_steps_invalid_agents);
	VOXEL_TEST(test_path_steps_random_worlds);
	VOXEL_TEST(test_path_table_auto_kind);
	VOXEL_TEST(test_path_table_chosen_kinds);
	VOXEL_TEST(test_path_table_boxes);
	VOXEL_TEST(test_path_table_collision_mask);
	VOXEL_TEST(test_path_table_costs_and_groups);
	VOXEL_TEST(test_path_table_invalid_arguments);
	VOXEL_TEST(test_path_table_saving);
	VOXEL_TEST(test_path_table_damaged_data);
	VOXEL_TEST(test_path_voxels_cache_updates);
	VOXEL_TEST(test_path_voxels_cache_replaced_models);
	VOXEL_TEST(test_path_voxels_cache_meshers);
	VOXEL_TEST(test_path_voxels_cache_threads);
#ifdef VOXEL_ENABLE_MESH_SDF
	VOXEL_TEST(test_stamp_sdf_huge);
#endif
	VOXEL_TEST(test_voxel_metadata_in_huge_area);
	VOXEL_TEST(test_blocky_random_tick_huge_area);
#ifdef VOXEL_ENABLE_MODIFIERS
	VOXEL_TEST(test_voxel_modifier_huge_area);
#endif
	VOXEL_TEST(test_voxel_graph_constant_reduction);
#ifdef VOXEL_ENABLE_SMOOTH_MESHING
	VOXEL_TEST(test_transvoxel_issue772);
#endif
#ifdef VOXEL_ENABLE_INSTANCER
	VOXEL_TEST(test_voxel_stream_memory_instances);
	VOXEL_TEST(test_instance_layers_to_keep);
	VOXEL_TEST(test_instance_layers_to_keep_with_failed_read);
	VOXEL_TEST(test_instance_loading_with_failed_read);
	VOXEL_TEST(test_instance_ground_finder);
	VOXEL_TEST(test_instance_ground_finder_models);
	VOXEL_TEST(test_instance_generator_material_filter_issue774);
	VOXEL_TEST(test_instance_generator_material_filter_unexpected_data);
	VOXEL_TEST(test_instance_generator_octants);
#endif
	VOXEL_TEST(test_fnl_fixed_values);
	VOXEL_TEST(test_spot_noise);
	VOXEL_TEST(test_spot_noise_fixed_values);
	VOXEL_TEST(test_spot_noise_far_away);
	VOXEL_TEST(test_spot_noise_positions_in_area);
	VOXEL_TEST(test_spot_noise_area_limit);
	VOXEL_TEST(test_voxel_graph_multiple_function_instances);
	VOXEL_TEST(test_voxel_graph_issue783);
	VOXEL_TEST(test_voxel_graph_broad_block);
	VOXEL_TEST(test_voxel_graph_set_default_input_by_name);
	VOXEL_TEST(test_voxel_graph_get_io_indices);
	VOXEL_TEST(test_voxel_graph_xz_caching);
	VOXEL_TEST(test_voxel_generator_multipass_cb_debug_column);
	VOXEL_TEST(test_voxel_graph_powi);

	print_line("------------ Voxel tests end -------------");
}

} // namespace zylann::voxel::tests
