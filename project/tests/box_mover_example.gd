extends SceneTree
## Runs the example of "Move and slide" in doc/source/blocky_terrain.md (fork addition, see FORK.md): a character waits
## for the terrain, falls on the ground, walks up steps, stops at a wall and jumps. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/box_mover_example.gd

const DOC_PATH := "res://../doc/source/blocky_terrain.md"
const TIMEOUT_FRAMES := 3000
const HALF_HEIGHT := 0.9
const MARGIN := 0.001

var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


## Gets the code block of the page that contains a text
func _get_example(text: String) -> String:
	var page := FileAccess.get_file_as_string(ProjectSettings.globalize_path(DOC_PATH)).replace("\r\n", "\n")
	for part in page.split("```gdscript\n").slice(1):
		var code := part.get_slice("```", 0)
		if code.contains(text):
			return code
	return ""


func _wait(condition: Callable) -> bool:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return true
		await physics_frame
	return false


func _run() -> void:
	var half_block := VoxelBlockyModelEmpty.new()
	half_block.collision_aabbs = [AABB(Vector3.ZERO, Vector3(1.0, 0.5, 1.0))]
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), half_block]
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = 0.0
	var terrain := VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 32
	root.add_child(terrain)

	var script := GDScript.new()
	script.source_code = _get_example("VoxelBoxMover.new()")
	if script.source_code.is_empty() or script.reload() != OK:
		printerr("FAIL: the example was not found or has errors")
		quit(1)
		return
	var character := Node3D.new()
	character.set_script(script)
	character.set("terrain", terrain)
	character.position = Vector3(0.5, 4.0, 0.5)
	root.add_child(character)

	# Nothing is loaded without a viewer, so the character has to wait
	for i in 10:
		await physics_frame
	_check(character.position.y == 4.0, "the character fell before the terrain was loaded")

	var viewer := VoxelViewer.new()
	root.add_child(viewer)
	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var area := AABB(Vector3(-8, -8, -8), Vector3(16, 16, 16))
	_check(await _wait(func() -> bool: return vt.is_area_editable(area)), "the terrain did not load")

	# Two steps of half a block, then a wall
	for z in range(-2, 4):
		vt.set_voxel(Vector3i(3, 0, z), 2)
		vt.set_voxel(Vector3i(4, 0, z), 1)
		for y in 4:
			vt.set_voxel(Vector3i(5, y, z), 1)

	var is_on_floor := func() -> bool: return character.get("on_floor")
	_check(await _wait(is_on_floor), "the character did not land")
	_check(absf(character.position.y - HALF_HEIGHT - MARGIN) < 0.0001, "wrong height on the ground")

	Input.action_press("ui_right")
	var wall_x := 5.0 - 0.4 - MARGIN
	_check(
		await _wait(func() -> bool: return absf(character.position.x - wall_x) < 0.0001),
		"the character did not reach the wall")
	_check(absf(character.position.y - 1.0 - HALF_HEIGHT - MARGIN) < 0.0001, "wrong height on the steps")
	Input.action_release("ui_right")

	Input.action_press("ui_accept")
	_check(await _wait(func() -> bool: return character.position.y > 2.5), "the character did not jump")
	Input.action_release("ui_accept")
	_check(await _wait(is_on_floor), "the character did not land after jumping")

	# The other settings can be used from scripts
	var mover := VoxelBoxMover.new()
	_check(not mover.is_falling_step_climbing_enabled(), "the falling option is on by default")
	mover.set_step_climbing_enabled(true)
	var box := AABB(Vector3(-0.4, -0.9, -0.4), Vector3(0.8, 1.8, 0.8))
	var start := Vector3(2.5, 0.55 + HALF_HEIGHT, 0.5)
	var motion := Vector3(0.3, -0.2, 0.0)
	_check(mover.get_motion(start, motion, box, terrain).x < 0.11, "stepped onto an edge without the option")
	mover.set_falling_step_climbing_enabled(true)
	_check(mover.is_falling_step_climbing_enabled(), "the falling option was not set")
	var result := mover.get_motion(start, motion, box, terrain)
	_check(mover.has_stepped_up() and result.is_equal_approx(Vector3(0.3, -0.05 + MARGIN, 0.0)),
		"did not step onto the edge: %s" % result)

	character.queue_free()
	terrain.queue_free()
	await process_frame
	if _failed:
		quit(1)
		return
	print("Box mover example test passed")
	quit(0)
