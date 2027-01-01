extends SceneTree
## Measures how much time of the main thread the meshes of VoxelVolume take (fork addition, see FORK.md): a hundred
## volumes that stand or move, next to the same meshes in MeshInstance3D nodes, and edits. Checks no times. Exits with 1
## if something did not happen that it should measure.
##   godot --headless --path project -s res://tests/volume_meshes_bench.gd [-- --volumes=N --frames=N --edits=N]

## Come before the handlers of `process_frame` and `physics_frame`
signal frame_started
signal physics_frame_started

const STONE := 1
const WOOD := 2
const SEED := 347

var _volume_count := 100
var _frame_count := 200
var _edit_count := 100
var _failed := false
var _mesher: VoxelMesherBlocky
var _random := RandomNumberGenerator.new()
var _first_probe := Probe.new()
var _last_probe := Probe.new()


## Tells when nodes are processed in a frame
class Probe:
	extends Node
	var time := 0

	func _process(_delta: float) -> void:
		time = Time.get_ticks_usec()


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		var value := maxi(1, int(arg.get_slice("=", 1)))
		if arg.begins_with("--volumes="):
			_volume_count = value
		elif arg.begins_with("--frames="):
			_frame_count = value
		elif arg.begins_with("--edits="):
			_edit_count = value
	_run.call_deferred()


func _process(_delta: float) -> bool:
	frame_started.emit()
	return false


func _physics_process(_delta: float) -> bool:
	physics_frame_started.emit()
	return false


func _run() -> void:
	_random.seed = SEED
	OS.low_processor_usage_mode_sleep_usec = 1000
	_first_probe.process_priority = -1000000
	_last_probe.process_priority = 1000000
	root.add_child(_first_probe)
	root.add_child(_last_probe)
	_mesher = _make_mesher()

	print("Microseconds: median, 99th percentile, slowest")
	await _measure_many_volumes()
	for chunk_size: int in [16, 8]:
		await _measure_edits(chunk_size)
	if _failed:
		print("Volume meshes benchmark FAILED")
	quit(1 if _failed else 0)


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL ", what)


func _make_mesher() -> VoxelMesherBlocky:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	for color: Color in [Color.GRAY, Color.BROWN]:
		var model := VoxelBlockyModelCube.new()
		var material := StandardMaterial3D.new()
		material.albedo_color = color
		model.set_material_override(0, material)
		library.add_model(model)
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


## A solid box with some holes and other voxels in it
func _make_volume(chunk_size: int, size: Vector3i) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.max_size = 1024
	volume.build_meshes_when_headless = true
	volume.chunk_size = chunk_size
	volume.mesher = _mesher
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = STONE
	tool.do_box(Vector3i.ZERO, size - Vector3i.ONE)
	for i in size.x * size.y * size.z / 50:
		var pos := Vector3i(
				_random.randi_range(0, size.x - 1),
				_random.randi_range(0, size.y - 1),
				_random.randi_range(0, size.z - 1)
		)
		tool.set_voxel(pos, WOOD if i % 2 == 0 else 0)
	return volume


func _wait_until_meshed(volume: VoxelVolume) -> void:
	while not volume.is_meshed():
		await frame_started


func _print_times(title: String, times: PackedInt64Array) -> void:
	times.sort()
	@warning_ignore("integer_division")
	print("  %-62s %6d %6d %6d" % [title, times[times.size() / 2], times[times.size() * 99 / 100], times[-1]])


func _measure_many_volumes() -> void:
	print(_volume_count, " of each, moved together")
	await _measure_standing("standing, whole frame of the scene tree, nothing else")
	# 8 chunks each
	var volumes: Array[Node3D] = []
	for i in _volume_count:
		var volume := _make_volume(16, Vector3i(20, 20, 20))
		root.add_child(volume)
		volumes.append(volume)
	for volume: VoxelVolume in volumes:
		await _wait_until_meshed(volume)
	var meshes: Array[Node3D] = []
	var empties: Array[Node3D] = []
	for volume: VoxelVolume in volumes:
		var node := volume.convert_to_nodes(0)
		_check(node.get_child_count() == 8, "wrong number of chunks")
		root.add_child(node)
		meshes.append(node)
		var empty := Node3D.new()
		root.add_child(empty)
		empties.append(empty)
	await frame_started
	await frame_started
	for volume: VoxelVolume in volumes:
		_check(not process_frame.is_connected(Callable(volume, "_on_process_frame")), "a standing volume has work")
		_check(
				not process_frame.is_connected(Callable(volume, "_on_interpolation_frame")),
				"a standing volume is interpolated"
		)
	await _measure_standing("standing, whole frame of the scene tree, with the volumes")

	var kinds := {"Node3D": empties, "VoxelVolume with 8 chunks": volumes, "8 MeshInstance3D in a Node3D": meshes}
	for kind: String in kinds:
		await _measure_moving_in_frames(kind, kinds[kind])
	for kind: String in kinds:
		await _measure_moving_in_physics_frames(kind, kinds[kind])
	for nodes: Array[Node3D] in kinds.values():
		for node in nodes:
			node.free()


func _measure_standing(title: String) -> void:
	var times := PackedInt64Array()
	for i in _frame_count:
		await frame_started
		var start := Time.get_ticks_usec()
		await frame_started
		times.append(_last_probe.time - start)
	_print_times(title, times)


func _move(nodes: Array[Node3D], frame: int) -> void:
	for i in nodes.size():
		nodes[i].transform = Transform3D(Basis(Vector3.UP, 0.01 * frame), Vector3(40.0 * i, 0.1 * frame, 0.0))


func _measure_moving_in_frames(kind: String, nodes: Array[Node3D]) -> void:
	var times := PackedInt64Array()
	for i in _frame_count:
		await frame_started
		var start := Time.get_ticks_usec()
		_move(nodes, i)
		await frame_started
		# Nodes are told that they moved before the first one is processed
		times.append(_first_probe.time - start)
	_print_times("moving in process frames, " + kind, times)


## Frames between physics frames are measured too, because volumes have to interpolate there themselves
func _measure_moving_in_physics_frames(kind: String, nodes: Array[Node3D]) -> void:
	physics_interpolation = true
	var times := PackedInt64Array()
	var frame_times := PackedInt64Array()
	var moved_nodes: Array[Node3D] = []
	for node in nodes:
		moved_nodes.append(node)
		moved_nodes.append_array(node.get_children())
	for i in _frame_count:
		await physics_frame_started
		var start := Time.get_ticks_usec()
		_move(nodes, i)
		for node in moved_nodes:
			# The engine does this later in the frame, where it can't be measured
			node.force_update_transform()
		times.append(Time.get_ticks_usec() - start)
		await frame_started
		start = Time.get_ticks_usec()
		process_frame.emit()
		frame_times.append(Time.get_ticks_usec() - start)
	if nodes[0] is VoxelVolume:
		_check(
				process_frame.is_connected(Callable(nodes[0], "_on_interpolation_frame")),
				"a moving volume is not interpolated"
		)
	_print_times("moving in physics frames, " + kind, times)
	_print_times("  and interpolating in each process frame", frame_times)
	physics_interpolation = false


func _measure_edits(chunk_size: int) -> void:
	var size := Vector3i(128, 64, 128)
	var volume := _make_volume(chunk_size, size)
	root.add_child(volume)
	await _wait_until_meshed(volume)
	print("Edits of a volume of ", size, " with chunks of ", chunk_size)
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE

	# Near the middle
	var corner := Vector3i(64, 32, 64)
	await _measure_edit(volume, "one voxel inside a chunk", func(value: int) -> void:
		tool.set_voxel(corner + Vector3i(4, 4, 4), value))
	await _measure_edit(volume, "one voxel in the corner of 8 chunks", func(value: int) -> void:
		tool.set_voxel(corner, value))
	await _measure_edit(volume, "sphere with a radius of 5, in the corner of 8 chunks", func(value: int) -> void:
		tool.value = value
		tool.do_sphere(Vector3(corner), 5.0))
	await _measure_edit(volume, "box of 64x64x64", func(value: int) -> void:
		tool.value = value
		tool.do_box(Vector3i(32, 0, 32), Vector3i(95, 63, 95)))
	volume.free()


## Each edit is made twice: the second one comes while the first one is meshed, so its voxels are copied in the main
## thread.
func _measure_edit(volume: VoxelVolume, title: String, edit: Callable) -> void:
	var edit_times := PackedInt64Array()
	var start_times := PackedInt64Array()
	var copy_times := PackedInt64Array()
	var show_times := PackedInt64Array()
	var handler := Callable(volume, "_on_process_frame")
	var count := mini(_edit_count, 20) if title.begins_with("box") else _edit_count
	for i in count:
		await frame_started
		_check(not process_frame.is_connected(handler), "the volume is not ready")
		var start := Time.get_ticks_usec()
		edit.call(STONE if i % 2 == 0 else 0)
		edit_times.append(Time.get_ticks_usec() - start)
		start = Time.get_ticks_usec()
		process_frame.emit()
		start_times.append(Time.get_ticks_usec() - start)

		edit.call(WOOD)
		_check(process_frame.is_connected(handler), "the edit was not noticed")
		# `changed` comes, but the next batch has to wait
		process_frame.emit()
		while not process_frame.is_connected(handler):
			await frame_started
		start = Time.get_ticks_usec()
		process_frame.emit()
		copy_times.append(Time.get_ticks_usec() - start)
		var show_time := 0
		while not process_frame.is_connected(handler):
			await frame_started
			show_time += _last_probe.time - _first_probe.time
		show_times.append(show_time)
		process_frame.emit()
		_check(volume.is_meshed(), "the meshes are not up to date")
	print(" ", title)
	_print_times("edit", edit_times)
	_print_times("start of meshing", start_times)
	_print_times("start of meshing with copied voxels", copy_times)
	_print_times("end of meshing, in all frames together", show_times)
