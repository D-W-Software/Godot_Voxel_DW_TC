extends SceneTree
## Raycast test (fork addition, see FORK.md): VoxelTool.raycast with huge and infinite distances finds the same voxel as
## with a usual distance, on both kinds of terrain. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/huge_raycasts.gd

const TIMEOUT_FRAMES := 3000
const ORIGIN := Vector3(4.5, 10.5, 4.5)

var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _make_generator(channel: int) -> VoxelGeneratorFlat:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = channel
	generator.voxel_type = 1
	generator.height = 0.0
	return generator


func _test_terrain(terrain: Node3D, what: String) -> void:
	root.add_child(terrain)
	var vt: VoxelTool = terrain.get_voxel_tool()

	var usual: VoxelRaycastResult = null
	for i in TIMEOUT_FRAMES:
		usual = vt.raycast(ORIGIN, Vector3.DOWN, 50.0)
		if usual != null:
			break
		await process_frame

	if usual == null:
		_failed = true
		printerr("FAIL: ", what, ": nothing hit with a usual distance")
	else:
		for distance: float in [1e7, 1e10, 1e30, INF]:
			var hit := vt.raycast(ORIGIN, Vector3.DOWN, distance)
			if hit == null or hit.position != usual.position or not is_equal_approx(hit.distance, usual.distance):
				_failed = true
				printerr("FAIL: ", what, ": wrong result with distance ", distance)

	terrain.queue_free()
	await process_frame


func _run() -> void:
	var viewer := VoxelViewer.new()
	root.add_child(viewer)

	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var terrain := VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = _make_generator(VoxelBuffer.CHANNEL_TYPE)
	terrain.max_view_distance = 32
	await _test_terrain(terrain, "VoxelTerrain")

	var lod_terrain := VoxelLodTerrain.new()
	lod_terrain.mesher = VoxelMesherTransvoxel.new()
	lod_terrain.generator = _make_generator(VoxelBuffer.CHANNEL_SDF)
	lod_terrain.view_distance = 64
	await _test_terrain(lod_terrain, "VoxelLodTerrain")

	if not _failed:
		print("Huge raycasts test passed")
	quit(1 if _failed else 0)
