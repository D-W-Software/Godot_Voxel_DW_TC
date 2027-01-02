extends SceneTree
## Measures the body of VoxelVolume (fork addition, see FORK.md): how many shapes there are and how long they take to
## build, edits, and moves with and without things on the volumes. Checks no times. Exits with 1 if something did not
## happen that it should measure.
##   godot --headless --path project -s res://tests/volume_body_bench.gd [-- --frames=N --edits=N]

## Come before the handlers of `process_frame` and `physics_frame`
signal frame_started
signal physics_frame_started

const CUBE := 1
const SLAB := 2
const NODE_COUNT := 100

var _frame_count := 200
var _edit_count := 50
var _failed := false
var _mesher: VoxelMesherBlocky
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
		if arg.begins_with("--frames="):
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
	OS.low_processor_usage_mode_sleep_usec = 1000
	print("Physics engine: ", ProjectSettings.get_setting_with_override("physics/3d/physics_engine"))
	_first_probe.process_priority = -1000000
	_last_probe.process_priority = 1000000
	root.add_child(_first_probe)
	root.add_child(_last_probe)
	_mesher = _make_mesher()
	print("Microseconds: median, 99th percentile, slowest")
	for kind: String in ["solid", "house", "hull", "checkerboard"]:
		await _measure_shapes(kind)
	await _measure_moves()
	if _failed:
		print("Volume body benchmark FAILED")
	quit(1 if _failed else 0)


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL ", what)


func _make_mesher() -> VoxelMesherBlocky:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	var slab := VoxelBlockyModelCube.new()
	slab.collision_aabbs = [AABB(Vector3(), Vector3(1, 0.5, 1))]
	library.add_model(slab)
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


func _make_volume() -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = _mesher
	root.add_child(volume)
	return volume


func _wait_until_meshed(volume: VoxelVolume) -> void:
	while not volume.is_meshed():
		await process_frame


func _get_shape_count(volume: VoxelVolume) -> int:
	return PhysicsServer3D.body_get_shape_count(volume.get_body_rid())


func _print_times(title: String, times: PackedInt64Array) -> void:
	times.sort()
	@warning_ignore("integer_division")
	print("  %-62s %6d %6d %6d" % [title, times[times.size() / 2], times[times.size() * 99 / 100], times[-1]])


## 64x64x64 voxels, which are 64 chunks
func _fill(volume: VoxelVolume, kind: String) -> void:
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = CUBE
	match kind:
		"solid":
			tool.do_box(Vector3i.ZERO, Vector3i.ONE * 63)
		"house":
			# Walls, 8 floors with rooms of 16x16, and slabs on some of them
			for y in range(0, 64, 8):
				tool.do_box(Vector3i(0, y, 0), Vector3i(63, y, 63))
				tool.value = SLAB
				tool.do_box(Vector3i(3, y + 1, 3), Vector3i(12, y + 1, 30))
				tool.value = CUBE
			for i in range(0, 65, 16):
				var x := mini(i, 63)
				tool.do_box(Vector3i(x, 0, 0), Vector3i(x, 63, 63))
				tool.do_box(Vector3i(0, 0, x), Vector3i(63, 63, x))
		"hull":
			tool.do_sphere(Vector3.ONE * 32, 30.0)
			tool.value = 0
			tool.do_sphere(Vector3.ONE * 32, 28.0)
		"checkerboard":
			# Nothing can be merged. Only one chunk.
			for z in range(16, 32):
				for y in range(16, 32):
					for x in range(16 + (y + z) % 2, 32, 2):
						tool.set_voxel(Vector3i(x, y, z), CUBE)


func _measure_shapes(kind: String) -> void:
	var volume := _make_volume()
	_fill(volume, kind)
	await _wait_until_meshed(volume)
	var build_times := PackedInt64Array()
	for i in 7:
		volume.body_enabled = false
		await process_frame
		await process_frame
		volume.body_enabled = true
		var start := Time.get_ticks_usec()
		await _wait_until_meshed(volume)
		build_times.append(Time.get_ticks_usec() - start)
	print("%s: %d voxels, %d shapes" % [kind, volume.get_voxel_count(), _get_shape_count(volume)])
	_print_times("until all shapes are there, in threads", build_times)

	# One voxel inside a chunk
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	var voxel := Vector3i(20, 20, 20)
	var start_times := PackedInt64Array()
	var end_times := PackedInt64Array()
	for i in _edit_count:
		await frame_started
		var had_voxel := tool.get_voxel(voxel) != 0
		tool.set_voxel(voxel, 0 if had_voxel else CUBE)
		var start := Time.get_ticks_usec()
		process_frame.emit()
		start_times.append(Time.get_ticks_usec() - start)
		var end_time := 0
		while not volume.is_meshed():
			await frame_started
			# Tasks are applied in between
			end_time += _last_probe.time - _first_probe.time
			process_frame.emit()
		end_times.append(end_time)
		_check(_is_solid(volume, voxel) != had_voxel, "an edit did not change the shapes")
	_print_times("edit of one voxel, start", start_times)
	_print_times("edit of one voxel, end", end_times)
	volume.free()


func _is_solid(volume: VoxelVolume, voxel: Vector3i) -> bool:
	var parameters := PhysicsPointQueryParameters3D.new()
	parameters.position = volume.to_global(Vector3(voxel) + Vector3.ONE * 0.5)
	return not root.get_world_3d().direct_space_state.intersect_point(parameters, 1).is_empty()


## Nodes with 8 shapes each. The time has all the work that a move makes until the physics engine steps.
func _measure_moves() -> void:
	print("Moving %d nodes in a physics frame" % NODE_COUNT)
	var kinds: Dictionary[String, Array] = {}
	for kind: String in ["Node3D", "AnimatableBody3D", "VoxelVolume without a body", "VoxelVolume with a body"]:
		var nodes: Array[Node3D] = []
		for i in NODE_COUNT:
			var node: Node3D
			if kind.begins_with("VoxelVolume"):
				var volume := _make_volume()
				var tool := volume.get_voxel_tool()
				tool.channel = VoxelBuffer.CHANNEL_TYPE
				tool.value = CUBE
				tool.do_box(Vector3i.ZERO, Vector3i.ONE * 19)
				volume.body_enabled = kind.ends_with("with a body")
				await _wait_until_meshed(volume)
				node = volume
			else:
				node = Node3D.new() if kind == "Node3D" else AnimatableBody3D.new()
				root.add_child(node)
				if kind == "AnimatableBody3D":
					for j in 8:
						var shape := CollisionShape3D.new()
						shape.shape = BoxShape3D.new()
						shape.shape.size = Vector3(10, 10, 10)
						shape.position = Vector3(5 + j % 2 * 10, 5 + j / 2 % 2 * 10, 5 + j / 4 * 10)
						node.add_child(shape)
			nodes.append(node)
		kinds[kind] = nodes
		await _measure_move(kind, nodes)
		if kind == "VoxelVolume with a body":
			_check(_get_shape_count(nodes[0]) == 8, "wrong number of shapes")
			var items: Array[RigidBody3D] = []
			for i in NODE_COUNT * 10:
				var item := RigidBody3D.new()
				var shape := CollisionShape3D.new()
				shape.shape = BoxShape3D.new()
				item.add_child(shape)
				item.position = nodes[i / 10].position + Vector3(1 + i % 10 * 1.8, 20.5, 10)
				root.add_child(item)
				items.append(item)
			await _measure_move(kind + ", 10 rigid bodies on each", nodes)
			for item in items:
				_check(item.position.y > 20.4, "a rigid body fell down")
				item.free()
		for node in nodes:
			node.free()


func _measure_move(title: String, nodes: Array[Node3D]) -> void:
	var times := PackedInt64Array()
	for i in _frame_count:
		await physics_frame_started
		var start := Time.get_ticks_usec()
		for j in nodes.size():
			nodes[j].position = Vector3(40.0 * j, 0.0, 0.01 * i)
			# The engine does this later in the frame, where it can't be measured
			nodes[j].force_update_transform()
		times.append(Time.get_ticks_usec() - start)
	_print_times(title, times)
