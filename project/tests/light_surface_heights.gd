extends SceneTree
## Test of VoxelTerrain.light_surface_heights_enabled (fork addition, see FORK.md): a pit in a terrain whose bounds end
## below the generated ground is dark, and lit by the sky if the surface heights of the generator are not used. Exits
## with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/light_surface_heights.gd

const AIR := 0
const STONE := 1
const GROUND_HEIGHT := 100
const TIMEOUT_FRAMES := 3000
const TOTAL_TIMEOUT_FRAMES := 20000
const PIT_BOTTOM := Vector3i(4, 10, 4)

var _failed := false
var _frames := 0


class StoneWithHeights extends VoxelGeneratorScript:
	func _generate_block(buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		if origin.y < GROUND_HEIGHT:
			buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _get_surface_heights(_origin: Vector2i, size: Vector2i) -> PackedInt32Array:
		var heights := PackedInt32Array()
		heights.resize(size.x * size.y)
		heights.fill(GROUND_HEIGHT - 1)
		return heights


func _initialize() -> void:
	_run.call_deferred()


## A script error stops the test before it can quit
func _process(_delta: float) -> bool:
	_frames += 1
	if _frames > TOTAL_TIMEOUT_FRAMES:
		printerr("FAIL: the test did not finish")
		quit(1)
	return false


func _run() -> void:
	Engine.max_fps = 60
	var flat := VoxelGeneratorFlat.new()
	flat.channel = VoxelBuffer.CHANNEL_TYPE
	flat.voxel_type = STONE
	flat.height = GROUND_HEIGHT
	var finished := 0
	for generator: VoxelGenerator in [flat, StoneWithHeights.new()]:
		if await _test_generator(generator):
			finished += 1
	_check(finished == 2, "all generators were tested")
	print("Light surface heights test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


## Waits until lighting had nothing to do for a while
func _settle(terrain: VoxelTerrain) -> void:
	var quiet := 0
	for i in TIMEOUT_FRAMES:
		await process_frame
		var s := terrain.get_statistics()
		var idle: bool = s.light_blocks_lit > 0 and s.light_unlit_blocks == 0 and s.light_queued_blocks == 0 \
				and s.light_tasks_running == 0
		quiet = quiet + 1 if idle else 0
		if quiet >= 40:
			return
	_check(false, "timed out waiting for light to settle")


## Returns true if it ran to the end (a script error stops it)
func _test_generator(generator: VoxelGenerator) -> bool:
	var what := generator.get_class()
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = true
	var terrain := VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 32
	terrain.generate_collisions = false
	terrain.bounds = AABB(Vector3(-32, 0, -32), Vector3(64, 32, 64))
	_check(terrain.light_surface_heights_enabled, "on by default")
	terrain.light_enabled = true
	root.add_child(terrain)
	var viewer := VoxelViewer.new()
	viewer.view_distance = 32
	terrain.add_child(viewer)
	# Change it while blocks load
	for i in 10:
		terrain.light_surface_heights_enabled = not terrain.light_surface_heights_enabled
		await process_frame
	_check(terrain.light_surface_heights_enabled, "on after an even number of changes")
	await _settle(terrain)

	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	vt.value = AIR
	vt.do_box(PIT_BOTTOM, Vector3i(PIT_BOTTOM.x + 1, 31, PIT_BOTTOM.z + 1))
	await _settle(terrain)
	_check(vt.get_voxel(PIT_BOTTOM) == AIR, "%s: the pit was dug" % what)
	_check(vt.get_voxel_light(PIT_BOTTOM).x == 0, "%s: dark with surface heights" % what)

	terrain.light_surface_heights_enabled = false
	await _settle(terrain)
	_check(vt.get_voxel_light(PIT_BOTTOM).x == 15, "%s: lit without surface heights" % what)

	terrain.light_surface_heights_enabled = true
	await _settle(terrain)
	_check(vt.get_voxel_light(PIT_BOTTOM).x == 0, "%s: dark again" % what)

	# Changed while light is off
	terrain.light_enabled = false
	terrain.light_surface_heights_enabled = false
	terrain.light_enabled = true
	await _settle(terrain)
	_check(vt.get_voxel_light(PIT_BOTTOM).x == 15, "%s: changed while light is off" % what)
	terrain.queue_free()
	await process_frame
	return true
