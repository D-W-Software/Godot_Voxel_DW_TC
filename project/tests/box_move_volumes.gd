extends SceneTree
## Tests VoxelBoxMover.move_box_against from a script (fork addition, see FORK.md): boxes walk from a terrain onto turned
## and tilted volumes, up half blocks, through a narrow doorway and back to the terrain, with several frame rates. Also
## what results say, nodes that can't be used, and the example of the manual. Exits with 1 if anything is wrong. It prints
## some errors on purpose, for the nodes that can't be used.
##   godot --headless --path project -s res://tests/box_move_volumes.gd

const DOC_PATH := "res://../doc/source/blocky_terrain.md"
const TIMEOUT_FRAMES := 3000
const MARGIN := 0.001
const BOX := AABB(Vector3(-0.3, -0.9, -0.3), Vector3(0.6, 1.8, 0.6))
const GRAVITY := 20.0
const WALK_SPEED := 4.0
const COURSE_LENGTH := 13

enum { AIR, CUBE, HALF, DOOR_LEFT, DOOR_RIGHT }

var _failed := false
var _terrain: VoxelTerrain


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _make_model(boxes: Array[AABB]) -> VoxelBlockyModel:
	var model := VoxelBlockyModelEmpty.new()
	model.collision_aabbs = boxes
	return model


## The doorway is between two voxels, and as wide as given. It goes along X.
func _make_mesher(doorway_width: float) -> VoxelMesherBlocky:
	var side := 1.0 - doorway_width * 0.5
	var library := VoxelBlockyLibrary.new()
	library.models = [
		VoxelBlockyModelEmpty.new(),
		_make_model([AABB(Vector3.ZERO, Vector3.ONE)]),
		_make_model([AABB(Vector3.ZERO, Vector3(1.0, 0.5, 1.0))]),
		_make_model([AABB(Vector3.ZERO, Vector3(1.0, 1.0, side))]),
		_make_model([AABB(Vector3(0.0, 0.0, 1.0 - side), Vector3(1.0, 1.0, side))]),
	]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


## Half blocks up to a deck with a wall and a doorway, and down again. The middle of the way is at 0 on Z.
func _make_course(basis: Basis, origin: Vector3) -> VoxelVolume:
	# Size of the upright box across the doorway
	var across := basis.z.abs().dot(BOX.size)
	var volume := VoxelVolume.new()
	volume.mesher = _make_mesher(across + 0.1)
	volume.transform = Transform3D(basis, origin)
	root.add_child(volume)
	var vt := volume.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	for x in COURSE_LENGTH:
		# In half blocks
		var height := mini(mini(x + 1, COURSE_LENGTH - x), 4)
		for z in range(-4, 4):
			for y in range(0, height / 2):
				vt.set_voxel(Vector3i(x, y, z), CUBE)
			if height % 2 == 1:
				vt.set_voxel(Vector3i(x, height / 2, z), HALF)
	for z in range(-4, 4):
		for y in range(2, 5):
			vt.set_voxel(Vector3i(6, y, z), DOOR_LEFT if z == -1 else DOOR_RIGHT if z == 0 else CUBE)
	return volume


## Walks over a volume to a position on the terrain, and returns where it gets.
func _walk(pos: Vector3, target: Vector3, rate: int, volume: VoxelVolume, mover: VoxelBoxMover, what: String
) -> Vector3:
	var nodes := [_terrain, volume]
	var result := VoxelBoxMoveResult.new()
	var ground_nodes: Array[Object] = []
	var velocity_y := 0.0
	var climb_count := 0
	var delta := 1.0 / rate
	var way := Vector3(target.x - pos.x, 0.0, target.z - pos.z)
	# A bit more, for what it loses at each step
	var max_frames := int((way.length() / WALK_SPEED + 1.0) * rate)
	var frame := 0
	while frame < max_frames:
		frame += 1
		var to_target := Vector3(target.x - pos.x, 0.0, target.z - pos.z)
		if to_target.length() < 0.02 and result.is_on_ground():
			break
		var walk := to_target.limit_length(WALK_SPEED * delta)
		# Aim at the middle of the doorway. If the volume is tilted to a side, it is not above the middle of the floor.
		var local_pos := volume.transform.affine_inverse() * pos
		if local_pos.x > 0.0 and local_pos.x < COURSE_LENGTH:
			var side := Vector3(volume.basis.z.x, 0.0, volume.basis.z.z).normalized()
			walk += side * clampf(-local_pos.z, -0.5 * walk.length(), 0.5 * walk.length())
		velocity_y -= GRAVITY * delta
		pos += mover.move_box_against(pos, walk + Vector3(0.0, velocity_y * delta, 0.0), BOX, nodes, result)
		if result.is_on_ground():
			velocity_y = 0.0
			var node := result.get_ground_node()
			if ground_nodes.is_empty() or ground_nodes[-1] != node:
				ground_nodes.append(node)
		climb_count += int(result.get_climbed_height() > 0.0)
		if result.is_stuck() or not result.is_area_loaded():
			_check(false, "%s: stuck or not loaded at %s" % [what, pos])
			break
	_check(frame < max_frames, "%s: stopped at %s on the way to %s" % [what, pos, target])
	_check(ground_nodes == ([nodes[0], nodes[1], nodes[0]] as Array[Object]),
		"%s: walked on %s" % [what, ground_nodes])
	_check(climb_count >= 4, "%s: only climbed %d times" % [what, climb_count])
	_check(absf(pos.y - 0.9) < 0.01, "%s: does not stand on the terrain at the end: %s" % [what, pos])
	return pos


func _test_course(yaw: float, pitch: float, roll: float) -> void:
	var basis := (Basis(Vector3.UP, deg_to_rad(yaw)) * Basis(Vector3.BACK, deg_to_rad(pitch))
		* Basis(Vector3.RIGHT, deg_to_rad(roll)))
	var direction := Vector3(basis.x.x, 0.0, basis.x.z).normalized()
	# Tilted to a side, half a block is higher than half a voxel at one side of the box
	var volume := _make_course(basis, Vector3(0.5, 0.0 if roll == 0.0 else -0.1, 0.5) - direction * 6.0)
	var mover := VoxelBoxMover.new()
	mover.set_step_climbing_enabled(true)
	for rate: int in [30, 60, 144]:
		var what := "yaw %s, pitch %s, roll %s, %d frames a second" % [yaw, pitch, roll, rate]
		var start := volume.position - direction * 2.0
		start.y = 0.9 + MARGIN
		var end := start + direction * (COURSE_LENGTH + 4)
		var pos := _walk(start, end, rate, volume, mover, what)
		if pitch == 0.0:
			# Otherwise the other end is too high
			_walk(pos, start, rate, volume, mover, what + ", back")
	volume.free()


func _make_floor(transform: Transform3D) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = _make_mesher(1.0)
	volume.transform = transform
	root.add_child(volume)
	var vt := volume.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	vt.value = CUBE
	vt.do_box(Vector3i(-3, -1, -3), Vector3i(2, -1, 2))
	return volume


func _test_results() -> void:
	var mover := VoxelBoxMover.new()
	var result := VoxelBoxMoveResult.new()
	_check(not result.is_stuck() and result.get_ground_node() == null and result.get_ground_normal() == Vector3.ZERO,
		"wrong new result")
	_check(is_equal_approx(mover.get_max_ground_angle(), PI / 4.0), "wrong default angle")

	# Without volumes, and with volumes that are far away, results are those of move_box
	var far := _make_floor(Transform3D(Basis(Vector3.UP, 0.5), Vector3(0.0, 50.0, 0.0)))
	var on_ground := Vector3(0.5, 0.9 + MARGIN, 0.5)
	var expected := VoxelBoxMoveResult.new()
	for motion: Vector3 in [Vector3(0.1, -0.1, 0.0), Vector3(0.1, 0.2, 0.3), Vector3.ZERO]:
		for nodes: Array in [[_terrain], [_terrain, far], [far, _terrain]]:
			mover.move_box(on_ground, motion, BOX, _terrain, expected)
			var moved := mover.move_box_against(on_ground, motion, BOX, nodes, result)
			_check(moved == expected.get_motion() and result.get_motion() == moved
				and result.is_on_ground() == expected.is_on_ground()
				and result.get_blocked_sides() == expected.get_blocked_sides()
				and result.get_ground_voxel() == expected.get_ground_voxel()
				and result.get_ground_position() == expected.get_ground_position()
				and result.get_ground_node() == expected.get_ground_node()
				and result.get_ground_normal() == expected.get_ground_normal(),
				"not the result of move_box: %s, %s instead of %s" % [motion, moved, expected.get_motion()])
	mover.move_box_against(on_ground, Vector3(0.0, -0.1, 0.0), BOX, [far, _terrain], result)
	_check(result.get_ground_node() == _terrain and result.get_ground_normal() == Vector3.UP, "wrong ground")
	far.free()

	# On a tilted volume. The result says where it stands.
	var volume := _make_floor(Transform3D(Basis(Vector3.RIGHT, deg_to_rad(20.0)), Vector3(0.0, 10.0, 0.0)))
	var nodes: Array = [_terrain, volume]
	var above := Vector3(0.5, 12.0, 0.5)
	mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX, nodes, result)
	_check(result.is_on_ground() and result.get_ground_node() == volume, "not on the volume")
	_check(result.get_ground_normal().is_equal_approx(volume.basis.y), "wrong normal %s" % result.get_ground_normal())
	_check(result.get_ground_voxel() == Vector3i(0, -1, 0), "wrong voxel %s" % result.get_ground_voxel())
	_check(absf((volume.transform.affine_inverse() * result.get_ground_position()).y) < 0.001, "wrong ground position")
	mover.set_max_ground_angle(deg_to_rad(15.0))
	mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX, nodes, result)
	_check(not result.is_on_ground() and result.get_ground_node() == null, "stands on ground that is too steep")
	mover.set_max_ground_angle(10.0)
	_check(is_equal_approx(mover.get_max_ground_angle(), deg_to_rad(85.0)), "the angle is not limited")
	mover.set_max_ground_angle(PI / 4.0)

	# Calls create no objects
	var count := Performance.get_monitor(Performance.OBJECT_COUNT)
	for i in 1000:
		mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX, nodes, result)
	_check(Performance.get_monitor(Performance.OBJECT_COUNT) == count, "calls created objects")

	# More nodes than fit in the small list
	var many: Array = []
	for i in 40:
		many.append(_terrain)
	many.append(volume)
	mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX, many, result)
	_check(result.get_ground_node() == volume, "wrong ground with many nodes")

	# Nodes that can't be used are left out. The others still count.
	var other_node := Node3D.new()
	var volume_without_mesher := VoxelVolume.new()
	root.add_child(volume_without_mesher)
	var freed := VoxelVolume.new()
	freed.free()
	print("The next 5 errors are expected")
	mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX,
		[null, freed, other_node, 5, volume_without_mesher, volume], result)
	_check(result.get_ground_node() == volume, "a node that can't be used stopped the others from counting")
	other_node.free()
	volume_without_mesher.free()

	# The ground is freed
	volume.free()
	_check(result.is_on_ground() and result.get_ground_node() == null, "the result has a node that was freed")
	print("The next error is expected")
	_check(mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX, nodes, result) == Vector3(0.0, -3.0, 0.0),
		"stopped by a volume that was freed")
	_check(not result.is_on_ground(), "on a volume that was freed")
	_check(mover.move_box_against(above, Vector3(1.0, 2.0, 3.0), BOX, [], result) == Vector3(1.0, 2.0, 3.0),
		"stopped by nothing")
	print("The next error is expected")
	_check(mover.move_box_against(above, Vector3(0.0, -3.0, 0.0), BOX, [_terrain], null) == Vector3.ZERO,
		"moved without a result")

	# Unloaded ground of the terrain is a wall
	var outside := Vector3(1000.5, 0.9, 0.5)
	_check(mover.move_box_against(outside, Vector3(0.1, 0.0, 0.0), BOX, [_terrain], result) == Vector3.ZERO,
		"moved where nothing is loaded")
	_check(not result.is_area_loaded() and not result.is_stuck(), "wrong result where nothing is loaded")


## Runs the example of "Walking on volumes" in doc/source/blocky_terrain.md
func _test_example() -> void:
	var page := FileAccess.get_file_as_string(ProjectSettings.globalize_path(DOC_PATH)).replace("\r\n", "\n")
	var script := GDScript.new()
	for part in page.split("```gdscript\n").slice(1):
		var code := part.get_slice("```", 0)
		if code.contains("move_box_against("):
			script.source_code = code
	if script.source_code.is_empty() or script.reload() != OK:
		_check(false, "the example was not found or has errors")
		return

	# The top of the floor begins at the ground and goes up towards positive X
	var volume := _make_floor(Transform3D(Basis(Vector3.BACK, deg_to_rad(8.0)), Vector3(6.0, 0.5, 0.5)))
	var character := Node3D.new()
	character.set_script(script)
	character.set("terrain", _terrain)
	character.set("volumes", [volume] as Array[VoxelVolume])
	character.position = Vector3(0.5, 2.0, 0.5)
	root.add_child(character)
	for i in TIMEOUT_FRAMES:
		if absf(character.position.y - 0.9 - MARGIN) < 0.0001:
			break
		await physics_frame
	_check(character.get("carrier") == null, "the character is not on the terrain: %s" % character.position)
	Input.action_press("ui_right")
	for i in TIMEOUT_FRAMES:
		if character.position.x > 6.0:
			break
		await physics_frame
	Input.action_release("ui_right")
	_check(character.get("carrier") == volume and character.position.y > 1.3,
		"the character did not walk onto the volume: %s" % character.position)
	await physics_frame
	await physics_frame
	var rest_position := character.position
	for i in 20:
		await physics_frame
	_check(character.position == rest_position, "the character slides from %s to %s" % [
		rest_position, character.position])
	character.free()
	volume.free()


func _run() -> void:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = CUBE
	generator.height = 0.0
	_terrain = VoxelTerrain.new()
	_terrain.mesher = _make_mesher(1.0)
	_terrain.generator = generator
	_terrain.max_view_distance = 48
	root.add_child(_terrain)
	root.add_child(VoxelViewer.new())
	var vt := _terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var loaded := false
	for i in TIMEOUT_FRAMES:
		loaded = vt.is_area_editable(AABB(Vector3(-24, -16, -24), Vector3(48, 32, 48)))
		if loaded:
			break
		await physics_frame
	_check(loaded, "the terrain did not load")

	_test_results()
	await _test_example()
	for yaw: float in [0.0, 30.0, 45.0, 90.0]:
		_test_course(yaw, 0.0, 0.0)
		_test_course(yaw, 8.0, 0.0)
		_test_course(yaw, 0.0, 8.0)

	_terrain.queue_free()
	await process_frame
	if _failed:
		quit(1)
		return
	print("Box move volumes test passed")
	quit(0)
