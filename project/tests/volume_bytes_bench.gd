extends SceneTree
## Measures how long turning a VoxelVolume into bytes and back takes (fork addition, see FORK.md), with 10,000 voxels in
## one piece and scattered, with and without metadata. Checks no times. Exits with 1 if a volume was not loaded.
##   godot --headless --path project -s res://tests/volume_bytes_bench.gd [-- --runs=N]

const VOXEL_COUNT := 10000

var _run_count := 50
var _failed := false


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--runs="):
			_run_count = maxi(1, int(arg.get_slice("=", 1)))
	print("Milliseconds: median, slowest of ", _run_count)
	var solid: Array[Vector3i] = []
	for i in VOXEL_COUNT:
		@warning_ignore("integer_division")
		solid.append(Vector3i(i % 25 - 12, i / 25 % 20 - 10, i / 500 - 10))
	# Most blocks have only a few voxels, as with many thin parts that are far from each other
	var scattered: Array[Vector3i] = []
	var rng := RandomNumberGenerator.new()
	rng.seed = 1
	var used := {}
	while used.size() < VOXEL_COUNT:
		used[Vector3i(rng.randi_range(-128, 127), rng.randi_range(-128, 127), rng.randi_range(-128, 127))] = true
	scattered.assign(used.keys())
	for with_metadata: bool in [false, true]:
		var suffix := ", each with metadata" if with_metadata else ""
		_measure("in one piece" + suffix, solid, with_metadata)
		_measure("scattered" + suffix, scattered, with_metadata)
	if _failed:
		print("Volume bytes benchmark FAILED")
	quit(1 if _failed else 0)


func _measure(title: String, positions: Array[Vector3i], with_metadata: bool) -> void:
	var volume := VoxelVolume.new()
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	for i in positions.size():
		tool.set_voxel(positions[i], 1 + i % 50)
		if with_metadata:
			tool.set_voxel_metadata(positions[i], {"id": i, "name": "voxel"})
	var loaded := VoxelVolume.new()
	var bytes := PackedByteArray()
	var save_times := PackedFloat64Array()
	var load_times := PackedFloat64Array()
	for i in _run_count:
		var start := Time.get_ticks_usec()
		bytes = volume.save_to_bytes()
		var middle := Time.get_ticks_usec()
		var error := loaded.load_from_bytes(bytes)
		load_times.append((Time.get_ticks_usec() - middle) / 1000.0)
		save_times.append((middle - start) / 1000.0)
		if error != OK:
			_failed = true
	if loaded.get_voxel_count() != VOXEL_COUNT or loaded.save_to_bytes() != bytes:
		_failed = true
	save_times.sort()
	load_times.sort()
	@warning_ignore("integer_division")
	var median := _run_count / 2
	print("%-36s %8d bytes, save %6.2f %6.2f, load %6.2f %6.2f" % [
		title, bytes.size(), save_times[median], save_times[-1], load_times[median], load_times[-1]
	])
	volume.free()
	loaded.free()
