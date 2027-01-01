extends SceneTree
## Checks the addon in an empty project. See `test_addon.sh`, which copies this file into the project. The argument is
## the commit the library must come from.

const SOLID := 1
const EDITED := 2
const EDITED_POSITION := Vector3i(3, 4, 5)
const DATABASE_PATH := "res://save.sqlite"
const AREA := AABB(Vector3(-16, -16, -16), Vector3(32, 32, 32))
## Only there to end the check if something hangs
const TIMEOUT_MSEC := 60000


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	# Not by their names, so that this script also compiles, and can tell what is wrong, if the library did not load
	if not ClassDB.class_exists("VoxelTerrain") or not Engine.has_singleton("VoxelEngine"):
		_fail("the library is not loaded")
		return
	var expected_commit := OS.get_cmdline_user_args()[0]
	var commit: String = Engine.get_singleton("VoxelEngine").get_version_git_hash()
	if commit != expected_commit:
		_fail("the library comes from commit \"%s\" instead of \"%s\"" % [commit, expected_commit])
		return

	var viewer: Node3D = ClassDB.instantiate("VoxelViewer")
	viewer.view_distance = 32
	root.add_child(viewer)

	var terrain := _add_terrain()
	if not await _wait_until(func() -> bool: return terrain.is_area_meshed(AREA), "the terrain gets its meshes"):
		return
	if terrain.get_voxel_tool().get_voxel(Vector3i(0, -1, 0)) != SOLID:
		_fail("the generator made no ground")
		return

	var tool: Object = terrain.get_voxel_tool()
	tool.value = EDITED
	tool.do_point(EDITED_POSITION)
	if tool.get_voxel(EDITED_POSITION) != EDITED:
		_fail("a voxel can not be changed")
		return
	var tracker: Object = terrain.save_modified_blocks()
	if not await _wait_until(func() -> bool: return tracker.is_complete(), "saving ends"):
		return
	terrain.free()
	tool = null

	terrain = _add_terrain()
	if not await _wait_until(func() -> bool: return terrain.is_area_meshed(AREA), "the saved terrain gets its meshes"):
		return
	if terrain.get_voxel_tool().get_voxel(EDITED_POSITION) != EDITED:
		_fail("the edit is not in the saved terrain")
		return
	terrain.free()
	viewer.free()

	print("Addon check passed")
	quit(0)


func _add_terrain() -> Node3D:
	var library: Resource = ClassDB.instantiate("VoxelBlockyLibrary")
	library.add_model(ClassDB.instantiate("VoxelBlockyModelEmpty"))
	library.add_model(ClassDB.instantiate("VoxelBlockyModelCube"))
	library.add_model(ClassDB.instantiate("VoxelBlockyModelCube"))
	library.bake()
	var mesher: Resource = ClassDB.instantiate("VoxelMesherBlocky")
	mesher.library = library
	var generator: Resource = ClassDB.instantiate("VoxelGeneratorFlat")
	generator.channel = ClassDB.class_get_integer_constant("VoxelBuffer", "CHANNEL_TYPE")
	generator.voxel_type = SOLID
	var stream: Resource = ClassDB.instantiate("VoxelStreamSQLite")
	stream.database_path = DATABASE_PATH

	var terrain: Node3D = ClassDB.instantiate("VoxelTerrain")
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.stream = stream
	root.add_child(terrain)
	return terrain


func _wait_until(condition: Callable, description: String) -> bool:
	var end := Time.get_ticks_msec() + TIMEOUT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > end:
			_fail("%s: not after %d s" % [description, TIMEOUT_MSEC / 1000])
			return false
		await process_frame
	return true


func _fail(message: String) -> void:
	printerr("ERROR: Addon check failed: ", message)
	quit(1)
