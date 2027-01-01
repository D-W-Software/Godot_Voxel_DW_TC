extends SceneTree
## Runs the example of "Path search in blocky terrain" in doc/source/navigation.md, then the demo in
## res://examples/path_search with its own check, which needs the argument --check (fork addition, see FORK.md). Exits
## with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/path_search_demo.gd -- --check

const DEMO := "res://examples/path_search/path_search.tscn"
const DOC_PATH := "res://../doc/source/navigation.md"
const TIMEOUT_FRAMES := 3000
const CHANNEL := VoxelBuffer.CHANNEL_TYPE

const AIR := 0
const CUBE := 1
const HALF := 2

const WALL_X := 3
## Z of the gaps in the wall
const NEAR_GAP := 0
const FAR_GAP := 6

var _failed := false
var _terrain: VoxelTerrain
var _tool: VoxelTool
var _characters: Array[Node3D] = []


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _wait(condition: Callable, what: String) -> bool:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return true
		await physics_frame
	_check(false, "waited too long: " + what)
	return false


func _run() -> void:
	await _check_example()
	if _failed:
		quit(1)
		return
	print("The example of the manual works")
	if not "--check" in OS.get_cmdline_user_args():
		printerr("FAIL: the demo needs the argument --check to check itself")
		quit(1)
		return
	# It prints the success line and quits
	change_scene_to_file(DEMO)


func _get_example() -> GDScript:
	var page := FileAccess.get_file_as_string(ProjectSettings.globalize_path(DOC_PATH)).replace("\r\n", "\n")
	var script := GDScript.new()
	script.source_code = page.get_slice("```gdscript\n", 1).get_slice("```", 0)
	if not script.source_code.contains("request_path(") or script.reload() != OK:
		_check(false, "the example was not found or has errors")
		return null
	return script


func _set_voxel(pos: Vector3i, id: int) -> void:
	_tool.set_voxel(pos, id)
	for character in _characters:
		character.call("on_voxels_edited", AABB(pos, Vector3.ONE))


func _set_gap(z: int, id: int) -> void:
	for y in 2:
		_set_voxel(Vector3i(WALL_X, y, z), id)


func _get_status(character: Node3D) -> int:
	var path: VoxelPathResult = character.get("path")
	return path.get_status() if path != null and character.get("request_id") == 0 else -1


func _goes_through(character: Node3D, z: int) -> bool:
	return Vector3(WALL_X + 0.5, 0.0, z + 0.5) in character.get("path").get_points()


func _check_example() -> void:
	var half_block := VoxelBlockyModelEmpty.new()
	half_block.collision_aabbs = [AABB(Vector3.ZERO, Vector3(1.0, 0.5, 1.0))]
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), half_block]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = CHANNEL
	generator.voxel_type = CUBE
	generator.height = 0.0
	_terrain = VoxelTerrain.new()
	_terrain.mesher = mesher
	_terrain.generator = generator
	_terrain.bounds = AABB(Vector3(-16, -16, -16), Vector3(32, 32, 32))
	# Paths are in the space of the terrain, so this must not matter
	_terrain.position = Vector3(5.0, 3.0, -7.0)
	root.add_child(_terrain)
	_terrain.add_child(VoxelViewer.new())
	_tool = _terrain.get_voxel_tool()
	_tool.channel = CHANNEL
	if not await _wait(_tool.is_area_editable.bind(_terrain.bounds), "loading"):
		return
	for z in range(-16, 16):
		for y in 2:
			_tool.set_voxel(Vector3i(WALL_X, y, z), AIR if z in [NEAR_GAP, FAR_GAP] else CUBE)
	# A step on the way through both gaps
	for z in range(-16, 16):
		_tool.set_voxel(Vector3i(WALL_X + 3, 0, z), HALF)

	var pathfinder := VoxelPathfinder.new()
	pathfinder.terrain = _terrain
	root.add_child(pathfinder)
	var script := _get_example()
	if script == null:
		return
	for i in 3:
		var character := Node3D.new()
		character.set_script(script)
		character.set("pathfinder", pathfinder)
		_terrain.add_child(character)
		character.position = Vector3(-6.5, 0.0, i * 2 - 1.5)
		_characters.append(character)

	var target := Vector3(8.5, 0.0, 0.5)
	var have_results := func() -> bool:
		return _characters.all(func(c: Node3D) -> bool: return _get_status(c) != -1)
	var check_all := func(status: VoxelPathResult.Status, gap: int, what: String) -> void:
		for character in _characters:
			_check(_get_status(character) == status, "wrong status %d: %s" % [_get_status(character), what])
			for z: int in [NEAR_GAP, FAR_GAP]:
				_check(_goes_through(character, z) == (z == gap), "wrong way: " + what)

	for character in _characters:
		character.call("go_to", target)
	if not await _wait(have_results, "the first ways"):
		return
	check_all.call(VoxelPathResult.STATUS_FOUND, NEAR_GAP, "two gaps")

	_set_gap(NEAR_GAP, CUBE)
	_check(not have_results.call(), "the characters did not ask again")
	await _wait(have_results, "ways after an edit")
	check_all.call(VoxelPathResult.STATUS_FOUND, FAR_GAP, "one gap")

	# This edit comes when the searches are done, but before their results
	pathfinder.process_mode = Node.PROCESS_MODE_DISABLED
	for character in _characters:
		character.call("go_to", target)
	await _wait(func() -> bool: return VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"] == 0, "searches")
	_set_gap(FAR_GAP, CUBE)
	pathfinder.process_mode = Node.PROCESS_MODE_INHERIT
	await _wait(have_results, "ways after an edit while waiting")
	check_all.call(VoxelPathResult.STATUS_PARTIAL, -1, "no gap")

	_set_gap(NEAR_GAP, AIR)
	await _wait(have_results, "ways after opening the wall")
	check_all.call(VoxelPathResult.STATUS_FOUND, NEAR_GAP, "opened gap")
	var have_arrived := func() -> bool:
		return _characters.all(func(c: Node3D) -> bool: return c.position.distance_to(target) < 0.02)
	await _wait(have_arrived, "arriving")

	_terrain.free()
	pathfinder.free()
	_characters.clear()
