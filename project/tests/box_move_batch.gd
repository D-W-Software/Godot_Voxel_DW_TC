extends SceneTree
## Tests VoxelBoxMover.move_boxes and VoxelBoxMoveBatch from a script (fork addition, see FORK.md): the same results as
## move_box, arrays that the script keeps, calls that can't work, and that calls create no objects. Exits with 1 if
## anything is wrong. It prints some errors on purpose, for the calls that can't work.
##   godot --headless --path project -s res://tests/box_move_batch.gd

const TIMEOUT_FRAMES := 3000
const BOX_COUNT := 50
const SIDES := (VoxelBoxMoveBatch.FLAG_BLOCKED_NEGATIVE_X | VoxelBoxMoveBatch.FLAG_BLOCKED_POSITIVE_X
	| VoxelBoxMoveBatch.FLAG_BLOCKED_NEGATIVE_Y | VoxelBoxMoveBatch.FLAG_BLOCKED_POSITIVE_Y
	| VoxelBoxMoveBatch.FLAG_BLOCKED_NEGATIVE_Z | VoxelBoxMoveBatch.FLAG_BLOCKED_POSITIVE_Z)

var _failed := false
var _mover := VoxelBoxMover.new()
var _batch := VoxelBoxMoveBatch.new()
var _positions := PackedVector3Array()
var _motions := PackedVector3Array()
var _boxes := PackedVector3Array()


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _check_empty(what: String) -> void:
	_check(
		_batch.get_motions().is_empty() and _batch.get_flags().is_empty() and _batch.get_climbed_heights().is_empty()
			and _batch.get_ground_voxels().is_empty() and _batch.get_ground_positions().is_empty(),
		"the batch is not empty: " + what)


## Compares each box with a call of move_box. Returns all flags that any box had.
func _check_batch(terrain: VoxelTerrain, what: String) -> int:
	var motions := _batch.get_motions()
	var flags := _batch.get_flags()
	var climbed_heights := _batch.get_climbed_heights()
	var ground_voxels := _batch.get_ground_voxels()
	var ground_positions := _batch.get_ground_positions()
	var count := _positions.size()
	if (motions.size() != count or flags.size() != count or climbed_heights.size() != count
			or ground_voxels.size() != count * 3 or ground_positions.size() != count):
		_check(false, "wrong size of results: " + what)
		return 0
	var any_flags := 0
	var any_stepped_up := false
	var stepped_up := _mover.has_stepped_up()
	var result := VoxelBoxMoveResult.new()
	for i in count:
		var box := AABB(_boxes[i * 2], _boxes[i * 2 + 1])
		var motion := _mover.move_box(_positions[i], _motions[i], box, terrain, result)
		var ground_voxel := Vector3i(ground_voxels[i * 3], ground_voxels[i * 3 + 1], ground_voxels[i * 3 + 2])
		_check(
			motions[i] == motion and climbed_heights[i] == result.get_climbed_height()
				and ground_voxel == result.get_ground_voxel() and ground_positions[i] == result.get_ground_position(),
			"wrong result of box %d: %s" % [i, what])
		_check(
			(flags[i] & SIDES) == result.get_blocked_sides()
				and bool(flags[i] & VoxelBoxMoveBatch.FLAG_ON_GROUND) == result.is_on_ground()
				and bool(flags[i] & VoxelBoxMoveBatch.FLAG_ON_CEILING) == result.is_on_ceiling()
				and bool(flags[i] & VoxelBoxMoveBatch.FLAG_CLIMBED) == _mover.has_stepped_up()
				and bool(flags[i] & VoxelBoxMoveBatch.FLAG_AREA_LOADED) == result.is_area_loaded(),
			"wrong flags of box %d: %s" % [i, what])
		any_flags |= flags[i]
		any_stepped_up = any_stepped_up or _mover.has_stepped_up()
	_check(stepped_up == any_stepped_up, "has_stepped_up does not tell if any box climbed: " + what)
	return any_flags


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
	terrain.position = Vector3(0.25, 1.5, -2.75)
	root.add_child(terrain)
	root.add_child(VoxelViewer.new())

	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var loaded := false
	for i in TIMEOUT_FRAMES:
		loaded = vt.is_area_editable(AABB(Vector3(-10, -8, -10), Vector3(20, 16, 20)))
		if loaded:
			break
		await physics_frame
	_check(loaded, "the terrain did not load")
	# Steps, and a ceiling over some of them
	for x in range(-8, 8, 3):
		for z in range(-8, 8):
			vt.set_voxel(Vector3i(x, 0, z), 1)
			if z < 0:
				vt.set_voxel(Vector3i(x, 3, z), 1)
	# Walls
	for x in range(-9, 9):
		for y in 3:
			vt.set_voxel(Vector3i(x, y, 1), 1)
			vt.set_voxel(Vector3i(x, y, 5), 1)

	_mover.set_step_climbing_enabled(true)
	_mover.set_max_step_height(1.0)

	var rng := RandomNumberGenerator.new()
	rng.seed = 131183
	for i in BOX_COUNT:
		var size := Vector3(0.6, rng.randf_range(0.5, 1.8), 0.6)
		_positions.append(terrain.position + Vector3(rng.randf_range(-8, 8), 0.001, rng.randf_range(-8, 8)))
		_motions.append(Vector3(rng.randf_range(-1, 1), [-0.1, 4.0][i % 2], rng.randf_range(-1, 1)))
		_boxes.append(Vector3(-0.3, 0.0, -0.3))
		_boxes.append(size)
	# Not loaded
	_positions[7] = Vector3(1000, 0, 0)

	_check_empty("new")
	_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
	var any_flags := _check_batch(terrain, "first call")
	_check(any_flags == 1023, "the test does not cover all flags: %d" % any_flags)

	# A script that keeps arrays has the old results
	var old_motions := _batch.get_motions()
	var old_flags := _batch.get_flags()
	var expected_motions := Array(old_motions)
	var expected_flags := Array(old_flags)
	_motions.reverse()
	_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
	_check_batch(terrain, "while the script keeps arrays")
	_check(Array(old_motions) == expected_motions and Array(old_flags) == expected_flags, "kept arrays changed")
	_check(old_motions != _batch.get_motions(), "the results did not change")

	# Changing an array of the script does not change the batch
	var motions := _batch.get_motions()
	var expected := Array(motions)
	motions[0] = Vector3(1, 2, 3)
	motions.resize(1)
	_check(Array(_batch.get_motions()) == expected, "changing an array of the script changed the batch")

	# The same box for all
	var one_box := PackedVector3Array([Vector3(-0.3, 0.0, -0.3), Vector3(0.6, 1.8, 0.6)])
	_mover.move_boxes(_positions, _motions, one_box, terrain, _batch)
	_boxes.clear()
	for i in BOX_COUNT:
		_boxes.append_array(one_box)
	_check_batch(terrain, "the same box for all")

	var count := Performance.get_monitor(Performance.OBJECT_COUNT)
	for i in 1000:
		_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
	var new_count := Performance.get_monitor(Performance.OBJECT_COUNT)
	_check(new_count == count, "calls created %s objects" % (new_count - count))
	_check(_batch.get_reference_count() == 1, "something holds the batch")

	# Calls that can't work
	var terrain_without_mesher := VoxelTerrain.new()
	root.add_child(terrain_without_mesher)
	var other_node := Node3D.new()
	var freed_node: Variant = Node3D.new()
	freed_node.free()
	for node: Variant in [null, freed_node, other_node, terrain_without_mesher]:
		_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
		_check(_batch.get_flags().size() == BOX_COUNT and _mover.has_stepped_up(), "did not work after an error")
		_mover.move_boxes(_positions, _motions, _boxes, node, _batch)
		_check_empty("invalid terrain %s" % node)
		_check(not _mover.has_stepped_up(), "stepped up without a terrain")
	_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
	_mover.move_boxes(_positions, _motions, PackedVector3Array([Vector3.ONE]), terrain, _batch)
	_check_empty("wrong number of boxes")
	_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
	_mover.move_boxes(_positions, _motions, _boxes, terrain, null)
	_check(not _mover.has_stepped_up(), "stepped up without a batch")
	_mover.move_boxes(_positions, _motions, _boxes, terrain, _batch)
	_check_batch(terrain, "after errors")

	# No boxes
	var nothing := PackedVector3Array()
	_mover.move_boxes(nothing, nothing, nothing, terrain, _batch)
	_check_empty("no boxes")
	_check(not _mover.has_stepped_up(), "stepped up without boxes")

	other_node.free()
	terrain_without_mesher.queue_free()
	terrain.queue_free()
	await process_frame
	if _failed:
		quit(1)
		return
	print("Box move batch test passed")
	quit(0)
