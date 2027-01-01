extends SceneTree
## Tests VoxelBoxMover.move_box and VoxelBoxMoveResult from a script (fork addition, see FORK.md): what a result says,
## using it again for other boxes, calls that can't work, and that calls create no objects. Exits with 1 if anything is
## wrong. It prints some errors on purpose, for the calls that can't work.
##   godot --headless --path project -s res://tests/box_move_result.gd

const TIMEOUT_FRAMES := 3000
const MARGIN := 0.001
const BOX := AABB(Vector3(-0.3, -0.9, -0.3), Vector3(0.6, 1.8, 0.6))
const GRAVITY := Vector3(0.0, -0.1, 0.0)

var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _check_cleared(result: VoxelBoxMoveResult, what: String) -> void:
	_check(
		result.get_motion() == Vector3.ZERO and not result.is_on_ground() and result.get_blocked_sides() == 0
			and not result.is_on_ceiling() and result.get_climbed_height() == 0.0
			and result.get_ground_voxel() == Vector3i.ZERO and result.get_ground_position() == Vector3.ZERO
			and not result.is_area_loaded(),
		"the result was not cleared: " + what)


func _run() -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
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

	var mover := VoxelBoxMover.new()
	mover.set_step_climbing_enabled(true)
	mover.set_max_step_height(1.0)
	var result := VoxelBoxMoveResult.new()
	_check_cleared(result, "new")
	var on_ground := Vector3(0.5, 0.9 + MARGIN, 0.5)

	# Nothing is loaded without a viewer
	_check(mover.move_box(on_ground, GRAVITY, BOX, terrain, result) == GRAVITY, "stopped by voxels that are not loaded")
	_check(not result.is_area_loaded() and not result.is_on_ground(), "wrong result before loading")

	root.add_child(VoxelViewer.new())
	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var loaded := false
	for i in TIMEOUT_FRAMES:
		loaded = vt.is_area_editable(AABB(Vector3(-8, -8, -8), Vector3(16, 16, 16)))
		if loaded:
			break
		await physics_frame
	_check(loaded, "the terrain did not load")
	vt.set_voxel(Vector3i(2, 0, 0), 1)
	vt.set_voxel(Vector3i(0, 3, 0), 1)

	_check(ClassDB.is_class_enum_bitfield("VoxelBoxMoveResult", "Side"), "the sides are not flags")

	# On the ground
	var motion := mover.move_box(on_ground, Vector3(0.1, -0.1, 0.0), BOX, terrain, result)
	_check(motion.is_equal_approx(Vector3(0.1, 0.0, 0.0)), "wrong motion on the ground: %s" % motion)
	_check(result.get_motion() == motion, "the motion of the result is not the one returned")
	_check(motion == mover.get_motion(on_ground, Vector3(0.1, -0.1, 0.0), BOX, terrain), "not the motion of get_motion")
	_check(result.is_on_ground() and result.is_area_loaded(), "not on ground")
	_check(result.get_blocked_sides() == VoxelBoxMoveResult.SIDE_NEGATIVE_Y, "wrong sides on the ground")
	_check(result.get_ground_voxel() == Vector3i(0, -1, 0), "wrong ground voxel")
	_check(vt.get_voxel(result.get_ground_voxel()) == 1, "VoxelTool finds nothing at the ground voxel")
	_check(result.get_ground_position().is_equal_approx(Vector3(0.6, 0.0, 0.5)), "wrong ground position")

	# Climbs, using the same result
	mover.move_box(on_ground + Vector3(1.0, 0.0, 0.0), Vector3(0.6, -0.1, 0.0), BOX, terrain, result)
	_check(mover.has_stepped_up() and is_equal_approx(result.get_climbed_height(), 1.0), "wrong climbed height")
	_check(result.get_ground_voxel() == Vector3i(2, 0, 0), "wrong ground voxel after climbing")

	# Hits its head. Nothing of the last box is left.
	mover.move_box(Vector3(0.5, 1.5, 0.5), Vector3(0.0, 2.0, 0.0), BOX, terrain, result)
	_check(result.is_on_ceiling() and not result.is_on_ground(), "not on the ceiling")
	_check(result.get_blocked_sides() == VoxelBoxMoveResult.SIDE_POSITIVE_Y, "wrong sides at the ceiling")
	_check(result.get_climbed_height() == 0.0, "climbed height was not reset")
	_check(result.get_ground_voxel() == Vector3i.ZERO and result.get_ground_position() == Vector3.ZERO,
		"ground was not reset")

	var count := Performance.get_monitor(Performance.OBJECT_COUNT)
	for i in 10000:
		mover.move_box(on_ground, GRAVITY, BOX, terrain, result)
	var new_count := Performance.get_monitor(Performance.OBJECT_COUNT)
	_check(new_count == count, "calls created %s objects" % (new_count - count))
	_check(result.is_on_ground() and result.get_reference_count() == 1, "wrong result after many calls")

	# Calls that can't work
	var terrain_without_mesher := VoxelTerrain.new()
	root.add_child(terrain_without_mesher)
	var other_node := Node3D.new()
	for node: Node in [null, other_node, terrain_without_mesher]:
		mover.move_box(on_ground + Vector3(1.0, 0.0, 0.0), Vector3(0.6, -0.1, 0.0), BOX, terrain, result)
		_check(result.is_on_ground() and mover.has_stepped_up(), "did not climb")
		_check(mover.move_box(on_ground, GRAVITY, BOX, node, result) == Vector3.ZERO, "moved without a terrain")
		_check_cleared(result, "invalid terrain %s" % node)
		_check(not mover.has_stepped_up(), "stepped up without a terrain")
	_check(mover.move_box(on_ground, GRAVITY, BOX, terrain, null) == Vector3.ZERO, "moved without a result")

	other_node.free()
	terrain_without_mesher.queue_free()
	terrain.queue_free()
	await process_frame
	if _failed:
		quit(1)
		return
	print("Box move result test passed")
	quit(0)
