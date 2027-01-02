extends SceneTree
## Measures how long VoxelRaycaster takes for one ray at 100 volumes of 500 voxels, of which it passes 3 (fork addition,
## see FORK.md), and at fewer volumes and a terrain. Checks no times. Exits with 1 if a ray did not hit what it should.
##   godot --headless --path project -s res://tests/voxel_raycaster_bench.gd [-- --rays=N]

const TIMEOUT_FRAMES := 3000
const ROUNDS := 9

var _ray_count := 2000
var _failed := false
var _mesher: VoxelMesherBlocky


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--rays="):
			_ray_count = maxi(1, int(arg.get_slice("=", 1)))
	_run.call_deferred()


func _run() -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	_mesher = VoxelMesherBlocky.new()
	_mesher.library = library

	# Hollow boxes of 10 x 10 x 10 voxels, all turned
	var volumes: Array[Node3D] = []
	for i in 97:
		volumes.append(_make_volume(Vector3((i % 10) * 20 - 90, (i / 10) * 20 - 100, -60)))
	# The ray passes the used boxes of these, through the holes in the first two
	for i in 3:
		volumes.append(_make_volume(Vector3(0, 110, -30 - i * 20), i < 2))

	print("Microseconds for one ray: median of %d rounds with %d rays, fastest, slowest" % [ROUNDS, _ray_count])
	var origin := Vector3(0.0, 110.0, 0.0)
	_measure("100 volumes, passes 2 and hits the third", origin, Vector3.FORWARD, volumes, volumes[99])
	_measure("100 volumes, hits nothing", origin, Vector3.BACK, volumes, null)
	_measure("3 volumes, passes 2 and hits the third", origin, Vector3.FORWARD, volumes.slice(97), volumes[99])
	_measure("1 volume, hits it", origin, Vector3.FORWARD, volumes.slice(99), volumes[99])
	_measure("No nodes", origin, Vector3.FORWARD, [], null)
	_measure_tool("VoxelTool.raycast at 1 volume", origin, Vector3.FORWARD, volumes[99])

	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = 0.0
	var terrain := VoxelTerrain.new()
	terrain.mesher = _mesher
	terrain.generator = generator
	terrain.position = Vector3(0, 80, 0)
	terrain.max_view_distance = 64
	root.add_child(terrain)
	var viewer := VoxelViewer.new()
	viewer.position = terrain.position
	root.add_child(viewer)
	for i in TIMEOUT_FRAMES:
		if VoxelRaycaster.cast_ray(origin, Vector3.DOWN, [terrain], 50.0) != null:
			break
		await process_frame
	_measure("Terrain, hits it after 30 voxels", origin, Vector3.DOWN, [terrain], terrain)
	_measure_tool("VoxelTool.raycast at the terrain", origin, Vector3.DOWN, terrain)
	_measure("Terrain and 100 volumes, hits the third", origin, Vector3.FORWARD, volumes + [terrain], volumes[99])

	if _failed:
		print("Voxel raycaster benchmark FAILED")
	quit(1 if _failed else 0)


## 500 voxels in a box of 10 x 10 x 10: the 488 of its walls, and some inside
func _make_volume(position: Vector3, with_hole: bool = false) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = _mesher
	volume.position = position
	volume.rotation = Vector3(0.1, 0.2, 0.3)
	root.add_child(volume)
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 1
	tool.do_box(Vector3i(-5, -5, -5), Vector3i(4, 4, 4))
	tool.value = 0
	tool.do_box(Vector3i(-4, -4, -4), Vector3i(3, 3, 3))
	var hole_count := 0
	if with_hole:
		for z: int in [-5, 4]:
			tool.do_box(Vector3i(-3, -3, z), Vector3i(2, 2, z))
			hole_count += 36
	tool.value = 1
	# Away from the middle
	var missing := 12 + hole_count
	for x in [-4, 3, -3, 2]:
		for y in range(-4, 4):
			for z in range(-4, 4):
				if missing > 0 and absi(x) + absi(y) > 5:
					tool.set_voxel(Vector3i(x, y, z), 1)
					missing -= 1
	_check(volume.get_voxel_count() == 500, "a volume has %d voxels" % volume.get_voxel_count())
	return volume


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _measure(what: String, origin: Vector3, direction: Vector3, nodes: Array, expected: Node3D) -> void:
	var hit := VoxelRaycaster.cast_ray(origin, direction, nodes, 200.0)
	_check((hit == null) if expected == null else (hit != null and hit.node == expected), "%s: wrong hit" % what)
	var times: Array[float] = []
	for i in ROUNDS:
		var start := Time.get_ticks_usec()
		for j in _ray_count:
			VoxelRaycaster.cast_ray(origin, direction, nodes, 200.0)
		times.append(float(Time.get_ticks_usec() - start) / _ray_count)
	_print_times(what, times)


func _measure_tool(what: String, origin: Vector3, direction: Vector3, node: VoxelNode) -> void:
	var tool: VoxelTool = node.get_voxel_tool()
	_check(tool.raycast(origin, direction, 200.0) != null, "%s: no hit" % what)
	var times: Array[float] = []
	for i in ROUNDS:
		var start := Time.get_ticks_usec()
		for j in _ray_count:
			tool.raycast(origin, direction, 200.0)
		times.append(float(Time.get_ticks_usec() - start) / _ray_count)
	_print_times(what, times)


func _print_times(what: String, times: Array[float]) -> void:
	times.sort()
	@warning_ignore("integer_division")
	print("%-45s %7.2f %7.2f %7.2f" % [what, times[ROUNDS / 2], times[0], times[-1]])
