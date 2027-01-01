#!/usr/bin/env bash
# Runs a Godot command that executes the voxel tests, saves its output to a log and fails when the tests failed.
#
# Usage: run_voxel_tests.sh <log file> <command> [args...]
#
# How the tests report failure: they do not set an exit code. A failed ZN_TEST_ASSERT prints
# "ERROR: FATAL: Condition ... is false." and then traps (crashes the process), so the run never reaches the end
# marker. Other problems are printed as Godot errors. The run counts as failed when:
# - the command exits with a non-zero code (e.g. the crash of a failed assertion),
# - the "Voxel tests begin" or "Voxel tests end" marker is missing (tests not compiled in, extension not loaded,
#   or the run stopped in the middle),
# - a line between the two markers is a Godot error ("ERROR:", "SCRIPT ERROR:") or a "FATAL:" assertion, except the
#   errors in `expected_errors` below, which passing tests cause on purpose.
set -uo pipefail

log="$1"
shift

echo "Running: $*"
"$@" 2>&1 | tee "$log"
status=${PIPESTATUS[0]}

begin='------------ Voxel tests begin -------------'
end='------------ Voxel tests end -------------'
failed=0

# Beginnings of the error lines that passing tests print (they check how invalid input is handled).
expected_errors=(
	# test_voxel_graph_issue471
	"ERROR: The graph requires at least one input node matching 'test_input' (InputX)."
	# test_fast_noise_2_empty_encoded_node_tree (module only)
	"ERROR: Encoded node tree is empty."
	# test_threaded_task_runner_failed_thread_start (the first one is printed by Godot, extension only)
	"ERROR: Could not call function 'testing_failed_start' to start thread "
	'ERROR: Thread 0 of task runner "Failed start test" did not start'
	'ERROR: Thread 1 of task runner "Failed start test" did not start'
	'ERROR: Thread 2 of task runner "Failed start test" did not start'
	'ERROR: Thread 3 of task runner "Failed start test" did not start'
	'ERROR: Task runner "Failed start test" has no thread to run the remaining tasks'
	# test_voxel_graph_empty_image
	"ERROR: No compiled graph available"
	# test_voxel_mesh_sdf_issue463
	'ERROR: Condition "!zylann::godot::try_get(d, "res", res)" is true.'
	# test_spot_noise_area_limit
	"ERROR: Can't search spots, "
	# test_voxel_stream_sqlite_transaction_recovery
	"ERROR: cannot start a transaction within a transaction"
	# test_voxel_stream_sqlite_flush_failure, test_voxel_stream_sqlite_flush_block_failure,
	# test_voxel_stream_sqlite_change_path_after_flush_failure, test_voxel_stream_sqlite_instances_after_flush_failure
	"ERROR: database is locked"
	"ERROR: test_block_failure"
	"ERROR: VoxelStreamSQLite: flush transaction was aborted, keeping cached blocks"
	"ERROR: VoxelStreamSQLite: failed to commit flush transaction, keeping cached blocks"
	"ERROR: VoxelStreamSQLite: some blocks could not be written, keeping them in the cache"
	"ERROR: VoxelStreamSQLite: failed to save cached data to the previous database before changing the path"
	# test_voxel_stream_sqlite_failed_lock_while_opening, test_voxel_stream_sqlite_failed_lock_while_creating
	"ERROR: disk I/O error"
	"ERROR: Failed to create table: disk I/O error"
	"ERROR: Could not set up database at path "
	"ERROR: Unexpected SQLite return code: "
	"ERROR: VoxelStreamSQLite: failed to read the keys of blocks"
	"ERROR: cannot commit - no transaction is active"
	"ERROR: VoxelStreamSQLite: failed to end read transaction, recovering the connection"
	# test_voxel_stream_sqlite_load_all_while_read_locked, test_voxel_stream_sqlite_load_all_with_failed_read
	"ERROR: Failed to create table: database is locked"
	"ERROR: Could not open database at path "
	"ERROR: VoxelStreamSQLite: failed to begin transaction, blocks were not loaded"
	"ERROR: VoxelStreamSQLite: failed to read all blocks"
	# test_sqlite_database_copy_*
	"ERROR: Could not copy the database"
	# test_region_file_failed_*, test_region_file_truncated, test_voxel_stream_region_files_failed_*
	'ERROR: Condition "!repair()" is true. Returning: ERR_FILE_CANT_WRITE'
	'ERROR: Condition "!get_current_sector_index(block_info, sector_index)" is true.'
	'ERROR: Condition "err != FILE_OK" is true. Returning: false'
	'ERROR: Condition "!migrate_from_v2_to_v3(f, _header.format)" is true. Returning: false'
	'ERROR: Condition "migrate_to_latest(f) == false" is true. Returning: ERR_UNAVAILABLE'
	'ERROR: Condition "_migration_failed || !reopen_after_error()" is true. Returning: ERR_FILE_CANT_READ'
	'ERROR: Condition "size_to_read > remaining_file_size" is true. Returning: false'
	'ERROR: Condition "read_size != size_to_read" is true. Returning: false'
	'ERROR: Condition "!res" is true. Returning: false'
	'ERROR: Assertion failed: "src.size() > 0" is false.'
	"ERROR: LUT "
	"ERROR: Failed to read block "
	"ERROR: Could not write region file "
	"ERROR: Could not write the header of new region file "
	"ERROR: Could not write zylann_testing_dir/"
	# test_voxel_terrain_failed_write_of_region_file
	"ERROR: Could not save block to region file"
	# test_voxel_stream_region_files_failed_opening_of_metadata
	"ERROR: Could not read zylann_testing_dir/"
	"ERROR: Can't convert region files, because meta.vxrm could not be read: Can't open"
	# test_voxel_stream_region_files_failed_loading
	'ERROR: Condition "strcmp(magic.data(), FORMAT_REGION_MAGIC) != 0" is true. Returning: false'
	'ERROR: Condition "!zylann::voxel::load_header(f, _header.version, _header.format, _header.blocks)" is true.'
	"ERROR: Region file has a newer version"
	"ERROR: Region file has unexpected format"
	"ERROR: Could not open or create region file zylann_testing_dir/"
	"ERROR: Could not save region file data"
	"ERROR: Error when parsing zylann_testing_dir/meta.vxrm: "
	# test_voxel_stream_region_files_failed_conversion
	"ERROR: Not everything was converted: 1 region files and 1 blocks could not be read, 0 blocks could not be saved."
	"ERROR: Not everything was converted: 0 region files and 0 blocks could not be read, 1 blocks could not be saved."
	# test_voxel_stream_region_files_refused_conversion, test_voxel_stream_region_files_unsupported_settings,
	# test_voxel_stream_region_files_limits
	"ERROR: The new settings need a number for "
	"ERROR: Region files need a "
	"ERROR: Region files don't support block_size_po2 "
	"ERROR: Failed to rename 'zylann_testing_dir/a/.' to 'zylann_testing_dir/a/._old'"
	"ERROR: Found invalid region file: 'r.0.0.vxr'"
	# test_voxel_stream_region_files_too_large_blocks, test_region_file_full
	"ERROR: The block takes "
	"ERROR: Region file zylann_testing_dir/test.vxr is full"
	'ERROR: Condition "!has_room_for_block('
	# test_voxel_stream_region_files_unsupported_metadata
	'ERROR: Condition "sector_size < 1 || sector_size > 0xffff" is true. Returning: false'
	'ERROR: Condition "!format.validate()" is true. Returning: false'
	# test_voxel_lod_terrain_full_load_of_locked_database
	"ERROR: Could not load all blocks of a terrain."
	# test_unreadable_blocks_report, test_terrain_*
	"ERROR: Blocks could not be read from the stream: "
	# test_terrain_always_unreadable_block (edits below a block of the second LOD that is not loaded)
	"ERROR: Destination block (0, 0, 0) not found when cascading edits on LOD 1"
	# test_voxel_stream_sqlite_several_meta_rows
	"ERROR: The metadata of the database has several rows with different formats"
	# test_voxel_terrain_failed_flush_is_reported
	"ERROR: VoxelStreamSQLite: flush did not complete"
	# test_voxel_terrain_save_again_after_failed_flush
	"ERROR: database or disk is full"
	# test_instance_data_damaged, test_instance_data_of_newer_version, test_voxel_stream_sqlite_damaged_instances
	'ERROR: Assertion failed: "src.size() >= header_size + trailing_size" is false.'
	'ERROR: Assertion failed: "src.size() - r.pos >= layer'
	'ERROR: Assertion failed: "version == expected_version" is false.'
	'ERROR: Assertion failed: "instance_format == expected_instance_format" is false.'
	'ERROR: Assertion failed: "src.size() > header_size" is false.'
	'ERROR: Assertion failed: "src.size() > 0" is false.'
	'ERROR: Assertion failed: "f.data.size() - f.pos >= sizeof(uint32_t)" is false.'
	'ERROR: Assertion failed: "decompressed_size <= static_cast<int64_t>(src'
	'ERROR: Assertion failed: "decompress_lz4(f, src, dst)" is false.'
	'ERROR: Assertion failed: "decompress_gd(f, dst, FileAccess::COMPRESSION_ZSTD)" is false.'
	'ERROR: Assertion failed: "comp >= 0 && comp < COMPRESSION_COUNT" is false.'
	"ERROR: LZ4 decompression error "
	"ERROR: Expected 2416832525, found "
	"ERROR: Expected 91 bytes, obtained "
	"ERROR: Failed to decompress instance block"
	# test_voxel_stream_sqlite_load_all_with_damaged_instances
	"ERROR: Failed to deserialize instance block"
	# test_instance_data_too_large, test_voxel_stream_sqlite_too_many_instances
	"ERROR: Can't save instances of 256 items in the same block"
	"ERROR: Can't save 65536 instances of item "
	# test_instance_loading_with_failed_read
	"ERROR: Saved instances at block (1, 0, 0) lod 0 are damaged, they can't be loaded."
	# test_blocky_side_connections_properties
	"ERROR: connect_uv_offsets must have exactly 4 entries"
	# test_blocky_library_too_many_fluids
	"ERROR: Reached maximum supported fluids "
	# test_voxel_buffer_sdf_3d_texture_invalid_arguments
	"ERROR: Image format not supported."
	"ERROR: Channel depth not supported."
	"ERROR: Can't create a 3D texture from the SDF channel"
	"ERROR: Can't update a 3D texture from the SDF channel"
	# test_voxel_format_invalid_arguments
	"ERROR: Invalid channel depth"
	"ERROR: Invalid channel index"
	# test_voxel_blocky_model_cube_invalid_side
	"ERROR: Invalid cube side"
	# test_voxel_terrain_failed_save_keeps_edit
	'ERROR: Condition "_directory_path.is_empty()" is true.'
	"ERROR: Could not save block ("
	# test_voxel_terrain_save_without_voxels_fails
	"ERROR: Voxels to save shouldn't be null"
	# test_box_mover_batch_box_count
	"ERROR: Can't move boxes: there are "
	"ERROR: Can't move boxes: expected 2 vectors for all boxes or 2 for each of the "
	# test_path_table_boxes
	"ERROR: A model has too many collision boxes for path searches"
	# test_path_table_invalid_arguments
	"ERROR: Voxel ID "
	"ERROR: Voxel kind "
	"ERROR: Voxel group "
	"ERROR: Cost "
	# test_path_table_damaged_data
	"ERROR: Data of VoxelPathTable has unknown version "
	"ERROR: Data of VoxelPathTable is damaged"
	# test_path_voxels_cache_meshers
	"ERROR: Can't tell what voxels mean for path searches without a mesher"
	"ERROR: VoxelMesherBlocky has no library assigned"
	"ERROR: Path searches only support VoxelMesherBlocky and VoxelMesherCubes"
	# test_voxel_volume_*
	"ERROR: The edit would make the volume larger than its maximum size"
	"ERROR: The maximum size must be between 1 and 1024"
	"ERROR: The volume is already larger than this maximum size"
	"ERROR: The chunk size must be 8 or 16"
	'ERROR: Condition "!center.is_finite() || !Math::is_finite(radius)" is true.'
	'ERROR: Condition "!positions[i].is_finite() || !Math::is_finite(radii[i])" is true.'
	# test_voxel_volume_freed_before_tool
	'ERROR: Condition "volume == nullptr" is true.'
	# test_turned_box_mover_scales
	"ERROR: Can't move a box against a node that does not have the same scale on all axes"
)

if [ "$status" -ne 0 ]; then
	echo "::error::The test run exited with code $status."
	failed=1
fi
if ! grep -qF -- "$begin" "$log"; then
	echo "::error::The voxel tests did not start (no \"Voxel tests begin\" line)."
	failed=1
elif ! grep -qF -- "$end" "$log"; then
	echo "::error::The voxel tests did not finish (no \"Voxel tests end\" line)."
	failed=1
fi

# Errors printed while the tests ran (from the begin marker to the end marker, or to the end of the log).
errors=$(printf '%s\n' "${expected_errors[@]}" | awk -v b="$begin" -v e="$end" '
	NR == FNR { expected[++count] = $0; next }
	index($0, b) { inside = 1; next }
	index($0, e) { inside = 0 }
	inside && (/^(SCRIPT )?ERROR:/ || /FATAL:/) {
		for (i = 1; i <= count; ++i) {
			if (index($0, expected[i]) == 1) { next }
		}
		print
	}
' - "$log")
if [ -n "$errors" ]; then
	echo "::error::The voxel tests printed errors:"
	printf '%s\n' "$errors"
	failed=1
fi

if [ "$failed" -ne 0 ]; then
	echo "Voxel tests FAILED. Full output: $log"
	exit 1
fi
echo "Voxel tests passed."
