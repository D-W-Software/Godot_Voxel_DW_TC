extends SceneTree
## Tests the collisions, instances and light of a VoxelTerrain when its bounds shrink and grow (fork addition).
## Prints "BOUNDS SHRINK OK" and exits with 0, or exits with 1.
##   godot --headless --path project -s res://tests/bounds_shrink.gd

const LARGE := AABB(Vector3(-64, -32, -64), Vector3(128, 64, 128))
## Starts at X = -48 and ends at X = -16, in the middle of mesh blocks if they have 32 voxels
const SMALL := AABB(Vector3(-48, -32, -64), Vector3(32, 64, 128))

const AIR := 0
const LAMP := 2
## A lamp outside the small bounds lights a tunnel that starts inside of them
const LAMP_POS := Vector3i(-12, -20, 4)
const TUNNEL_BEGIN_X := -20
const TUNNEL_POS := Vector3i(-18, -20, 4)

var _terrain: VoxelTerrain
var _instancer: VoxelInstancer
var _viewer: VoxelViewer
var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	for mesh_block_size: int in [16, 32]:
		# Blocks are also meshed after their light changed, so without light, bounds alone must be enough
		for with_light: bool in [false, true]:
			print("Mesh blocks of ", mesh_block_size, ", with light" if with_light else ", without light")
			await _test(mesh_block_size, with_light)
	print("BOUNDS SHRINK ", "FAILED" if _failed else "OK")
	quit(1 if _failed else 0)


func _test(mesh_block_size: int, with_light: bool) -> void:
	_create_scene(mesh_block_size, with_light)
	await _settle()
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	for x in range(TUNNEL_BEGIN_X, LAMP_POS.x):
		tool.set_voxel(Vector3i(x, LAMP_POS.y, LAMP_POS.z), AIR)
	tool.set_voxel(LAMP_POS, LAMP)
	await _settle()
	await _check_edges("at the start", LARGE)
	_check_light(tool, "at the start", 15 - (LAMP_POS.x - TUNNEL_POS.x))
	var instances := _count_instances()
	_check(instances > 0, "there are instances")

	for i in 2:
		_terrain.bounds = SMALL
		await _settle()
		await _check_edges("smaller bounds", SMALL)
		_check_light(tool, "smaller bounds", 0)
		print("instances: ", instances, " -> ", _count_instances())
		_check(_count_instances() < instances and _count_instances() > 0, "instances outside are removed")

		_terrain.bounds = LARGE
		await _settle()
		await _check_edges("larger bounds", LARGE)
		_check_light(tool, "larger bounds", 15 - (LAMP_POS.x - TUNNEL_POS.x))
		_check(_count_instances() == instances, "%d of %d instances are back" % [_count_instances(), instances])

	_terrain.free()
	_viewer.free()


func _create_scene(mesh_block_size: int, with_light: bool) -> void:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	var lamp := VoxelBlockyModelCube.new()
	lamp.light_emission = 15
	library.add_model(lamp)
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = with_light
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = 8

	_terrain = VoxelTerrain.new()
	_terrain.bounds = LARGE
	_terrain.mesh_block_size = mesh_block_size
	_terrain.generator = generator
	_terrain.stream = VoxelStreamMemory.new() # Keeps the lamp while it is outside the bounds
	_terrain.light_enabled = with_light
	_terrain.mesher = mesher
	_terrain.generate_collisions = true
	_terrain.max_view_distance = 256

	var instance_generator := VoxelInstanceGenerator.new()
	instance_generator.density = 0.2
	instance_generator.max_slope_degrees = 30
	instance_generator.min_height = 0.0 # Not in the tunnel, which is dug later
	var item := VoxelInstanceLibraryMultiMeshItem.new()
	item.generator = instance_generator
	item.set_mesh(BoxMesh.new(), 0)
	var instance_library := VoxelInstanceLibrary.new()
	instance_library.add_item(1, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = instance_library
	_terrain.add_child(_instancer)
	root.add_child(_terrain)

	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	_viewer.requires_collisions = true
	root.add_child(_viewer)


## Rays below the ground, from outside the bounds, must hit the sides of the terrain at its edges.
func _check_edges(what: String, bounds: AABB) -> void:
	for i in 3:
		await physics_frame
	for side: float in [-1.0, 1.0]:
		var expected_x := bounds.end.x if side > 0.0 else bounds.position.x
		var query := PhysicsRayQueryParameters3D.create(Vector3(90 * side, -10.5, 4.5), Vector3(-90 * side, -10.5, 4.5))
		var hit := root.world_3d.direct_space_state.intersect_ray(query)
		print(what, ": ray hits ", hit.position if hit else "nothing")
		_check(not hit.is_empty() and is_equal_approx(hit.position.x, expected_x), "%s: solid edge" % what)


## Light of the lamp must not stay in the tunnel when the lamp is outside the bounds.
func _check_light(tool: VoxelTool, what: String, expected: int) -> void:
	if not _terrain.light_enabled:
		return
	var light := tool.get_voxel_light(TUNNEL_POS).y
	print(what, ": block light ", light)
	_check(light == expected, "%s: block light is %d, expected %d" % [what, light, expected])


func _count_instances() -> int:
	var total := 0
	var counts := _instancer.debug_get_instance_counts()
	for layer_id: int in counts:
		total += counts[layer_id]
	return total


## Waits until nothing loads, meshes, unloads or gets light for a while.
func _settle() -> void:
	var quiet_frames := 0
	var previous := []
	var begin := Time.get_ticks_msec()
	while quiet_frames < 60:
		await create_timer(0.005).timeout
		var tasks: Dictionary = VoxelEngine.get_stats().tasks
		var stats := _terrain.get_statistics()
		var is_lit: bool = stats["light_unlit_blocks"] == 0 and stats["light_queued_blocks"] == 0 \
				and stats["light_tasks_running"] == 0
		var state := [tasks.hash(), stats["meshed_blocks"], stats["light_tasks"], _count_instances()]
		quiet_frames = quiet_frames + 1 if is_lit and state == previous else 0
		previous = state
		if Time.get_ticks_msec() - begin > 60000:
			_check(false, "the terrain settles")
			return


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAILED: ", what)
