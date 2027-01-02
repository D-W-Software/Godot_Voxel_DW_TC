extends SceneTree
## Measures how long saving and loading one block takes, depending on its metadata (fork addition, see FORK.md). Checks
## no times. Exits with 1 if a block was not loaded.
##   godot --headless --path project -s res://tests/metadata_bench.gd [-- --runs=N]

const BLOCK_SIZE := 16
const LARGE_SIZE := 15 * 1024 * 1024

var _run_count := 50
var _failed := false


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--runs="):
			_run_count = maxi(1, int(arg.get_slice("=", 1)))
	print("Microseconds: fastest, median of ", _run_count, " (20 blocks each if there are at most 100 entries)")
	for count: int in [0, 1, 10, 100, 4096]:
		_measure("%d small entries" % count, count, false, _run_count)
	_measure("4096 entries, one with 15 MiB", 4096, true, mini(_run_count, 3))
	if _failed:
		print("Metadata benchmark FAILED")
	quit(1 if _failed else 0)


func _measure(title: String, count: int, with_large_entry: bool, run_count: int) -> void:
	var buffer := VoxelBuffer.new()
	buffer.create(BLOCK_SIZE, BLOCK_SIZE, BLOCK_SIZE)
	var large := PackedByteArray()
	large.resize(LARGE_SIZE)
	for i in count:
		@warning_ignore("integer_division")
		var position := Vector3i(i / 256, i / 16 % 16, i % 16)
		# The large entry is the last one, so it is still there while all others are read
		if with_large_entry and i == count - 1:
			buffer.set_voxel_metadata(position, large)
		else:
			buffer.set_voxel_metadata(position, {"id": i, "name": "voxel"})
	var loaded := VoxelBuffer.new()
	loaded.create(BLOCK_SIZE, BLOCK_SIZE, BLOCK_SIZE)
	var bytes := PackedByteArray()
	var save_times := PackedFloat64Array()
	var load_times := PackedFloat64Array()
	var repeat_count := 20 if count <= 100 else 1
	for i in run_count:
		var start := Time.get_ticks_usec()
		for j in repeat_count:
			bytes = VoxelBlockSerializer.serialize_to_byte_array(buffer, VoxelBlockSerializer.COMPRESSION_NONE)
		var middle := Time.get_ticks_usec()
		for j in repeat_count:
			VoxelBlockSerializer.deserialize_from_byte_array(bytes, loaded, false)
		load_times.append((Time.get_ticks_usec() - middle) / float(repeat_count))
		save_times.append((middle - start) / float(repeat_count))
	if VoxelBlockSerializer.serialize_to_byte_array(loaded, VoxelBlockSerializer.COMPRESSION_NONE) != bytes:
		_failed = true
	save_times.sort()
	load_times.sort()
	@warning_ignore("integer_division")
	var median := run_count / 2
	print("%-30s %9d bytes, save %10.1f %10.1f, load %11.1f %11.1f" % [
		title, bytes.size(), save_times[0], save_times[median], load_times[0], load_times[median]
	])
