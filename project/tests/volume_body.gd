extends SceneTree
## Tests the body of VoxelVolume in the physics server (fork addition, see FORK.md): shapes match the voxels after any
## change, rigid bodies rest on volumes and are carried along, jumps give no velocity, and bodies can be changed and
## freed at any time. Exits with 1 if anything is wrong. Runs with and without `--headless`, and with any physics engine.
##   godot --headless --path project -s res://tests/volume_body.gd [-- --only=<functions, see TESTS>] [--seed=<number>]
##       [--engine=<name the physics engine must have>]

const TESTS: Array[String] = [
	"shapes", "edits", "voxel_mask", "transforms", "carry", "hole", "jumps", "areas", "worlds", "handlers", "random"
]
const TIMEOUT_MSEC := 30000
const TYPE := VoxelBuffer.CHANNEL_TYPE
const STEP := 1.0 / 60.0
const CUBE := 1
const SLAB := 2
const WATER := 3
## Physics engines let boxes sink in a little
const TOLERANCE := 0.03

var _failed := false
var _finished_tests := 0
var _random := RandomNumberGenerator.new()
var _mesher: VoxelMesherBlocky


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var only := PackedStringArray(TESTS)
	var physics_engine: String = ProjectSettings.get_setting_with_override("physics/3d/physics_engine")
	_random.seed = 371
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--only="):
			only = arg.trim_prefix("--only=").split(",")
		elif arg.begins_with("--seed="):
			_random.seed = arg.trim_prefix("--seed=").to_int()
		elif arg.begins_with("--engine="):
			var expected := arg.trim_prefix("--engine=")
			_check(physics_engine == expected, "the physics engine is %s, not %s" % [physics_engine, expected])
	print("Physics engine: %s, seed: %d" % [physics_engine, _random.seed])
	_mesher = _make_mesher()
	for test_name in only:
		var begin := Time.get_ticks_msec()
		await call("_test_" + test_name)
		print("%s: %d ms" % [test_name, Time.get_ticks_msec() - begin])
	# A script error stops a function without failing the test
	_check(_finished_tests == only.size(), "only %d of %d tests came to their end" % [_finished_tests, only.size()])
	_mesher = null
	await process_frame
	print("Volume body test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", what)


func _check_near(value: float, expected: float, tolerance: float, what: String) -> void:
	_check(absf(value - expected) <= tolerance, "%s: %f, expected %f" % [what, value, expected])


func _check_equal(value: Variant, expected: Variant, what: String) -> void:
	_check(value == expected, "%s: %s, expected %s" % [what, value, expected])


## Waits until the function returns true
func _wait_for(condition: Callable, what: String) -> bool:
	var deadline := Time.get_ticks_msec() + TIMEOUT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > deadline:
			_check(false, "timeout: " + what)
			return false
		await process_frame
	return true


func _steps(count: int) -> void:
	for i in count:
		await physics_frame


func _make_mesher() -> VoxelMesherBlocky:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	var slab := VoxelBlockyModelCube.new()
	slab.collision_aabbs = [AABB(Vector3(), Vector3(1, 0.5, 1))]
	library.add_model(slab)
	var water := VoxelBlockyModelCube.new()
	water.collision_mask = 2
	library.add_model(water)
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


## The box is filled with cubes. Waits for the shapes.
func _make_volume(begin: Vector3i, end: Vector3i, parent: Node = root) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = _mesher
	volume.body_enabled = true
	parent.add_child(volume)
	_fill(volume, begin, end, CUBE)
	await _wait_for(volume.is_meshed, "shapes of a new volume")
	return volume


## The end is not included
func _fill(volume: VoxelVolume, begin: Vector3i, end: Vector3i, value: int) -> void:
	var tool := volume.get_voxel_tool()
	tool.channel = TYPE
	tool.value = value
	tool.do_box(begin, end - Vector3i.ONE)


func _make_item(position: Vector3, size := 0.5) -> RigidBody3D:
	var item := RigidBody3D.new()
	var shape := CollisionShape3D.new()
	shape.shape = BoxShape3D.new()
	shape.shape.size = Vector3.ONE * size
	item.add_child(shape)
	item.position = position
	root.add_child(item)
	return item


func _get_space() -> PhysicsDirectSpaceState3D:
	return root.get_world_3d().direct_space_state


func _cast_ray(from: Vector3, to: Vector3, mask := 0xffffffff) -> Dictionary:
	return _get_space().intersect_ray(PhysicsRayQueryParameters3D.create(from, to, mask))


func _is_solid(position: Vector3, mask := 0xffffffff) -> bool:
	var parameters := PhysicsPointQueryParameters3D.new()
	parameters.position = position
	parameters.collision_mask = mask
	return not _get_space().intersect_point(parameters, 1).is_empty()


func _get_shape_count(volume: VoxelVolume) -> int:
	return volume.call("_test_get_body_stats").x


func _get_request_count(volume: VoxelVolume) -> int:
	return volume.call("_test_get_body_stats").z


func _get_body_velocity(volume: VoxelVolume) -> Vector3:
	return PhysicsServer3D.body_get_state(volume.get_body_rid(), PhysicsServer3D.BODY_STATE_LINEAR_VELOCITY)


func _test_shapes() -> void:
	var volume := await _make_volume(Vector3i(0, 0, 0), Vector3i(32, 16, 16))
	_check_equal(_get_shape_count(volume), 2, "shapes of two solid chunks")
	var hit := _cast_ray(Vector3(3.5, 20, 3.5), Vector3(3.5, 10, 3.5))
	_check(not hit.is_empty() and hit.collider == volume, "a ray should hit the volume, it hit %s" % hit)
	if not hit.is_empty():
		_check_near(hit.position.y, 16, 0.001, "height of the hit")
		_check_equal(hit.rid, volume.get_body_rid(), "RID of the hit")

	volume.collision_layer = 4
	volume.collision_mask = 8
	_check(not _is_solid(Vector3(3.5, 3.5, 3.5), 1), "the old layer should have no body")
	_check(_is_solid(Vector3(3.5, 3.5, 3.5), 4), "the new layer should have the body")
	_check_equal(PhysicsServer3D.body_get_collision_mask(volume.get_body_rid()), 8, "mask of the body")

	volume.chunk_size = 8
	# Things would fall through otherwise
	_check(_is_solid(Vector3(3.5, 3.5, 3.5)), "old shapes should remain until the new ones are there")
	await _wait_for(volume.is_meshed, "shapes of small chunks")
	_check_equal(_get_shape_count(volume), 16, "shapes of 16 small chunks")
	_check(_is_solid(Vector3(3.5, 3.5, 3.5)), "the volume should be solid with small chunks")

	volume.body_enabled = false
	_check(not volume.get_body_rid().is_valid(), "there should be no body")
	_check(not _is_solid(Vector3(3.5, 3.5, 3.5)), "nothing should be solid without a body")
	var count := _get_request_count(volume)
	_fill(volume, Vector3i(0, 0, 0), Vector3i(1, 1, 1), SLAB)
	await _wait_for(volume.is_meshed, "an edit without a body")
	_check_equal(_get_request_count(volume), count, "requested shapes without a body")
	volume.body_enabled = true
	_check_equal(PhysicsServer3D.body_get_collision_layer(volume.get_body_rid()), 4, "layer of the next body")
	await _wait_for(volume.is_meshed, "shapes after enabling the body again")
	_check(_is_solid(Vector3(3.5, 3.5, 3.5)), "the volume should be solid again")
	_check(not _is_solid(Vector3(0.5, 0.75, 0.5)), "the edit should be there")

	volume.mesher = null
	_check_equal(_get_shape_count(volume), 0, "shapes without a mesher")
	var cubes := VoxelMesherCubes.new()
	volume.mesher = cubes
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_COLOR
	tool.value = 0xffff
	tool.do_box(Vector3i(40, 0, 0), Vector3i(41, 2, 3))
	await _wait_for(volume.is_meshed, "shapes of cubes")
	_check(_is_solid(Vector3(40.5, 1.5, 1.5)), "colored cubes should be solid")
	_check(not _is_solid(Vector3(3.5, 3.5, 3.5)), "voxels without a color should not be solid")
	volume.queue_free()
	await process_frame
	await process_frame
	_check(not _is_solid(Vector3(40.5, 1.5, 1.5)), "nothing should be left of a freed volume")
	_finished_tests += 1


func _test_edits() -> void:
	var volume := await _make_volume(Vector3i(0, 0, 0), Vector3i(32, 16, 32))
	for voxel: Vector3i in [Vector3i(5, 5, 5), Vector3i(15, 15, 15), Vector3i(16, 0, 15)]:
		var count := _get_request_count(volume)
		_fill(volume, voxel, voxel + Vector3i.ONE, 0)
		_check(not volume.is_meshed(), "an edit should not be there at once")
		_check(_is_solid(Vector3(voxel) + Vector3.ONE * 0.5), "the shape should remain until `meshed`")
		await _wait_for(volume.is_meshed, "shapes after a change")
		_check_equal(_get_request_count(volume) - count, 1, "chunks with new shapes after an edit at %s" % voxel)
		_check(not _is_solid(Vector3(voxel) + Vector3.ONE * 0.5), "there should be a hole at %s" % voxel)
		_check(_is_solid(Vector3(voxel) + Vector3(0.5, 0.5, -0.5)), "the voxel beside %s should be solid" % voxel)
	volume.clear()
	await _wait_for(volume.is_meshed, "shapes after a change")
	_check_equal(_get_shape_count(volume), 0, "shapes of an empty volume")
	volume.free()
	_finished_tests += 1


func _test_voxel_mask() -> void:
	var volume := await _make_volume(Vector3i(0, 0, 0), Vector3i(4, 1, 4))
	_fill(volume, Vector3i(0, 1, 0), Vector3i(4, 2, 4), WATER)
	await _wait_for(volume.is_meshed, "shapes after a change")
	_check(_is_solid(Vector3(1.5, 1.5, 1.5)), "all models should have shapes by default")
	volume.collision_voxel_mask = 1
	await _wait_for(volume.is_meshed, "shapes after a change")
	_check(not _is_solid(Vector3(1.5, 1.5, 1.5)), "water should have no shapes")
	_check(_is_solid(Vector3(1.5, 0.5, 1.5)), "cubes should have shapes")
	volume.collision_voxel_mask = 2
	await _wait_for(volume.is_meshed, "shapes after a change")
	_check(_is_solid(Vector3(1.5, 1.5, 1.5)), "water should have shapes")
	_check(not _is_solid(Vector3(1.5, 0.5, 1.5)), "cubes should have no shapes")
	volume.free()
	_finished_tests += 1


## Rays hit turned, scaled and mirrored volumes where the voxels are
func _test_transforms() -> void:
	var volume := await _make_volume(Vector3i(0, 0, 0), Vector3i(4, 1, 2))
	_fill(volume, Vector3i(0, 1, 0), Vector3i(1, 2, 1), CUBE)
	await _wait_for(volume.is_meshed, "shapes after a change")
	var turned := Basis.from_euler(Vector3(0.3, 1.0, -0.4))
	for basis: Basis in [
		Basis(), turned, turned.scaled_local(Vector3(2, 2, 2)), turned.scaled_local(Vector3(0.5, 3, 1)),
		turned.scaled_local(Vector3(-1, 1, 1)), turned.scaled_local(Vector3(1, -2, 1)), Basis.from_scale(-Vector3.ONE),
		turned
	]:
		volume.global_transform = Transform3D(basis, Vector3(20, -7, 3))
		await physics_frame
		await physics_frame
		for voxel: Vector3i in [
			Vector3i(0, 0, 0), Vector3i(3, 0, 1), Vector3i(0, 1, 0), Vector3i(1, 1, 0), Vector3i(0, 1, 1),
			Vector3i(-1, 0, 0), Vector3i(3, 0, 2), Vector3i(4, 0, 0)
		]:
			var box := AABB(Vector3(), Vector3(4, 1, 2))
			var center := Vector3(voxel) + Vector3.ONE * 0.5
			var expected := box.has_point(center) or voxel == Vector3i(0, 1, 0)
			for corner: Vector3 in [Vector3(), Vector3(0.45, 0.45, 0.45), Vector3(-0.45, 0.45, -0.45)]:
				_check_equal(
					_is_solid(volume.global_transform * (center + corner)), expected,
					"solid at %s with %s" % [center + corner, basis]
				)
	# Without thickness there is no body, and it comes back
	volume.global_transform = Transform3D(Basis.from_scale(Vector3(1, 0, 1)), Vector3())
	await physics_frame
	await physics_frame
	_check(not _is_solid(Vector3(2, 0, 1)), "a flat volume should have no body")
	volume.global_transform = Transform3D()
	await physics_frame
	await physics_frame
	_check(_is_solid(Vector3(2, 0.5, 1)), "the body should be back")
	volume.free()
	_finished_tests += 1


## A rigid body falls onto a volume, rests on it and is carried along
func _test_carry() -> void:
	var volume := await _make_volume(Vector3i(-4, 0, -4), Vector3i(4, 1, 4))
	var item := _make_item(Vector3(0, 2, 0))
	await _wait_for(func() -> bool: return item.sleeping, "the item should come to rest")
	_check_near(item.position.y, 1.25, TOLERANCE, "height of the item at rest")

	# It sleeps when the volume starts to move. Slowly at first, so that it does not slide.
	var start := item.position - volume.position
	for i in 300:
		volume.position.x += minf(i / 60.0, 3.0) * STEP
		await physics_frame
	_check(volume.position.x > 10, "the volume should have moved, it is at %s" % volume.position)
	_check_near(item.position.x - volume.position.x, start.x, 0.1, "place on the volume while it moves")
	_check_near(item.linear_velocity.x, 3.0, 0.05, "velocity of the item")
	_check_near(_get_body_velocity(volume).x, 3.0, 0.05, "velocity of the body")
	_check_near(item.position.y, 1.25, TOLERANCE, "height of the moving item")

	# Edits during a move, also large ones that take the body out of its space for a moment
	for i in 120:
		volume.position.x += 3.0 * STEP
		if i % 30 == 0:
			var size := 8 if i % 60 == 0 else 1
			for j in size:
				_fill(volume, Vector3i(-4 + j, -5, -4), Vector3i(-3 + j, -4, 4), CUBE if (j + i / 30) % 2 == 0 else SLAB)
		await physics_frame
	_check_near(item.position.x - volume.position.x, start.x, 0.15, "place on the volume after edits")
	_check_near(item.position.y, 1.25, TOLERANCE, "height of the item after edits")
	await _steps(2)
	_check_near(_get_body_velocity(volume).length(), 0.0, 0.001, "velocity of the body at rest")

	# So slow that physics engines let the item sleep
	await _wait_for(func() -> bool: return item.sleeping, "the item should rest again")
	start = item.position - volume.position
	for i in 300:
		volume.position.z += 0.05 * STEP
		await physics_frame
	await physics_frame
	_check_near(item.position.z - volume.position.z, start.z, 0.01, "place on a slow volume")

	# Turning and lifting
	start = volume.to_local(item.position)
	for i in 200:
		volume.rotation.y += 0.5 * STEP
		volume.position.y += minf(i / 60.0, 1.0) * STEP
		await physics_frame
	await physics_frame
	var local := volume.to_local(item.position)
	_check(local.distance_to(start) < 0.1, "place on a turning volume: %s, expected %s" % [local, start])
	item.free()
	volume.free()
	_finished_tests += 1


## A body that sleeps falls once the voxel below it is removed
func _test_hole() -> void:
	var volume := await _make_volume(Vector3i(-4, 0, -4), Vector3i(4, 1, 4))
	var item := _make_item(Vector3(0.5, 1.3, 0.5))
	var other_item := _make_item(Vector3(-2.5, 1.3, 0.5))
	await _wait_for(func() -> bool: return item.sleeping and other_item.sleeping, "the items should come to rest")
	_fill(volume, Vector3i(0, 0, 0), Vector3i(1, 1, 1), 0)
	await _wait_for(func() -> bool: return item.position.y < -2, "the item should fall through the hole")
	_check_near(other_item.position.y, 1.25, TOLERANCE, "height of the item beside the hole")

	# The same if the body is gone
	await _wait_for(func() -> bool: return other_item.sleeping, "the other item should rest again")
	volume.body_enabled = false
	await _wait_for(func() -> bool: return other_item.position.y < -2, "the item should fall without the body")
	volume.body_enabled = true
	await _wait_for(volume.is_meshed, "shapes after a change")
	for action: Callable in [func() -> void: root.remove_child(volume), volume.free]:
		if not volume.is_inside_tree():
			root.add_child(volume)
		var next_item := _make_item(Vector3(-2.5, 1.3, 0.5))
		await _wait_for(func() -> bool: return next_item.sleeping, "the next item should rest")
		_check_near(next_item.position.y, 1.25, TOLERANCE, "height of the next item")
		action.call()
		await _wait_for(func() -> bool: return next_item.position.y < -2, "the item should fall without the volume")
		next_item.free()
	item.free()
	other_item.free()
	_finished_tests += 1


## Jumps leave things where they are, and give no velocity
func _test_jumps() -> void:
	var volume := await _make_volume(Vector3i(-8, 0, -8), Vector3i(8, 1, 8))
	var item := _make_item(Vector3(0, 1.3, 0))
	await _wait_for(func() -> bool: return item.sleeping, "the item should come to rest")
	for jump_name: String in ["teleport", "teleport after a move", "outside of physics frames"]:
		var start := item.position
		if jump_name == "outside of physics frames":
			await process_frame
			volume.position.x += 2
		else:
			await physics_frame
			if jump_name == "teleport after a move":
				volume.position.x -= 1
			volume.teleport(volume.global_transform.translated(Vector3(2, 0, 0)))
		for i in 10:
			await physics_frame
			_check_near(_get_body_velocity(volume).length(), 0.0, 0.001, "velocity of the body after: " + jump_name)
		_check_near(item.position.x, start.x, 0.01, "position of the item after: " + jump_name)
		_check_near(item.position.y, 1.25, TOLERANCE, "height of the item after: " + jump_name)
		var hit := _cast_ray(volume.position + Vector3(-7.9, 3, 0), volume.position + Vector3(-7.9, -3, 0))
		_check(not hit.is_empty(), "the body should be at the new place after: " + jump_name)
		# The next move has a velocity again
		volume.position.x += 1.0 * STEP
		await physics_frame
		await physics_frame
		volume.position.x += 1.0 * STEP
		await physics_frame
		_check_near(_get_body_velocity(volume).x, 1.0, 0.01, "velocity of a move after: " + jump_name)
		await physics_frame
	# The item is not below the volume anymore
	await physics_frame
	volume.teleport(Transform3D(Basis(), Vector3(100, 0, 0)))
	await _wait_for(func() -> bool: return item.position.y < -2, "the item should fall after the volume is gone")
	item.free()
	volume.free()
	_finished_tests += 1


## Areas only see that a volume leaves or enters if it does
func _test_areas() -> void:
	var volume := await _make_volume(Vector3i(-16, 0, -16), Vector3i(16, 16, 16))
	var area := Area3D.new()
	var shape := CollisionShape3D.new()
	shape.shape = BoxShape3D.new()
	area.add_child(shape)
	area.position = Vector3(5, 14, 5)
	root.add_child(area)
	# For lambdas, which copy other variables
	var events: Array[String] = []
	area.body_entered.connect(func(_body: Node) -> void: events.append("entered"))
	area.body_exited.connect(func(_body: Node) -> void: events.append("exited"))
	await _wait_for(func() -> bool: return not events.is_empty(), "the area should see the volume")
	_check_equal(events, ["entered"] as Array[String], "events of the area at the start")
	events.clear()
	var actions: Dictionary[String, Callable] = {
		"an edit": func() -> void: _fill(volume, Vector3i(-15, 1, -15), Vector3i(-14, 2, -14), SLAB),
		"a teleport": func() -> void: volume.teleport(Transform3D(Basis(), Vector3(0.5, 0, 0))),
		"a move": func() -> void: volume.position.x += 0.1,
		"a new scale": func() -> void: volume.scale = Vector3(1.1, 1, 1),
	}
	for action_name: String in actions:
		await physics_frame
		actions[action_name].call()
		await _wait_for(volume.is_meshed, "shapes after " + action_name)
		await _steps(5)
		_check_equal(events, [] as Array[String], "events of the area after " + action_name)
		_check(area.overlaps_body(volume), "the area should contain the volume after " + action_name)
		events.clear()
	volume.teleport(Transform3D(Basis(), Vector3(100, 0, 0)))
	await _wait_for(func() -> bool: return not events.is_empty(), "the area should see that the volume left")
	_check_equal(events, ["exited"] as Array[String], "events of the area at the end")
	area.free()
	volume.free()
	_finished_tests += 1


func _test_worlds() -> void:
	var viewport := SubViewport.new()
	viewport.own_world_3d = true
	root.add_child(viewport)
	var parent := Node3D.new()
	parent.position = Vector3(0, 10, 0)
	viewport.add_child(parent)
	var volume := await _make_volume(Vector3i(0, 0, 0), Vector3i(2, 2, 2))
	_check(_is_solid(Vector3.ONE), "the volume should be in the first world")
	volume.reparent(parent, false)
	_check(not _is_solid(Vector3.ONE), "the volume should not be in the first world anymore")
	var parameters := PhysicsPointQueryParameters3D.new()
	parameters.position = Vector3(1, 11, 1)
	var space := viewport.find_world_3d().direct_space_state
	_check_equal(space.intersect_point(parameters).size(), 1, "bodies in the other world")
	parent.remove_child(volume)
	_check_equal(space.intersect_point(parameters).size(), 0, "bodies in the other world after leaving it")
	# Shapes are also built outside of the tree
	_fill(volume, Vector3i(0, 0, 0), Vector3i(2, 1, 2), 0)
	await _wait_for(volume.is_meshed, "shapes outside of the tree")
	root.add_child(volume)
	_check(not _is_solid(Vector3(1, 0.5, 1)), "the lower half should be gone")
	_check(_is_solid(Vector3(1, 1.5, 1)), "the upper half should be there")
	volume.free()
	viewport.free()
	_finished_tests += 1


## Everything that can be done in handlers of the signals of bodies and volumes
func _test_handlers() -> void:
	var actions: Dictionary[String, Callable] = {
		"free": func(volume: VoxelVolume) -> void: volume.free(),
		"disable": func(volume: VoxelVolume) -> void: volume.body_enabled = false,
		"teleport": func(volume: VoxelVolume) -> void: volume.teleport(Transform3D(Basis(), Vector3(50, 0, 0))),
		"scale": func(volume: VoxelVolume) -> void: volume.scale = Vector3(2, 2, 2),
		"clear": func(volume: VoxelVolume) -> void: volume.clear(),
		"leave": func(volume: VoxelVolume) -> void: root.remove_child(volume),
		"chunks": func(volume: VoxelVolume) -> void: volume.chunk_size = 8,
	}
	for action_name: String in actions:
		for signal_name: String in ["body_entered", "area_entered", "meshed", "changed"]:
			var volume := await _make_volume(Vector3i(-2, 0, -2), Vector3i(2, 1, 2))
			# For lambdas, which copy other variables. They still get signals after the volume was freed.
			var state := {"done": false, "volume": volume}
			var handler := func(_argument: Variant = null) -> void:
				if state.done:
					return
				state.done = true
				if action_name == "free" and signal_name in ["meshed", "changed"]:
					# Godot does not allow to free an object while it emits a signal
					state.volume.queue_free()
				else:
					actions[action_name].call(state.volume)
			var item := _make_item(Vector3(0, 1.5, 0))
			var area := Area3D.new()
			area.add_child(item.get_child(0).duplicate())
			match signal_name:
				"body_entered":
					item.contact_monitor = true
					item.max_contacts_reported = 4
					item.body_entered.connect(handler)
				"area_entered":
					root.add_child(area)
					area.body_shape_entered.connect(
						func(_rid: RID, body: Node, _a: int, _b: int) -> void:
							if not state.done and body == state.volume:
								handler.call()
					)
					area.position = Vector3(0, 0.5, 0)
				"meshed", "changed":
					volume.connect(signal_name, handler)
					_fill(volume, Vector3i(0, 5, 0), Vector3i(1, 6, 1), CUBE)
			await _wait_for(func() -> bool: return state.done, "%s in %s" % [action_name, signal_name])
			await _steps(3)
			if is_instance_valid(volume):
				await _wait_for(volume.is_meshed, "shapes after %s in %s" % [action_name, signal_name])
				if action_name in ["clear", "leave", "teleport", "disable"]:
					_check(not _is_solid(Vector3(1.5, 0.5, 1.5)), "nothing after %s in %s" % [action_name, signal_name])
				else:
					_check(_is_solid(Vector3(1.5, 0.5, 1.5)), "solid after %s in %s" % [action_name, signal_name])
				volume.free()
			item.free()
			area.free()
	_finished_tests += 1


## Random changes while tasks run. Afterwards, shapes must be where voxels are.
func _test_random() -> void:
	var volumes: Array[VoxelVolume] = []
	var checked_count := 0
	var created_count := 0
	for round_index in 12:
		for frame in 60:
			if volumes.size() < 8:
				var volume := VoxelVolume.new()
				volume.mesher = _mesher
				volume.body_enabled = _random.randi() % 2 == 0
				# They must not touch each other
				volume.position = Vector3(created_count % 20, 0, created_count / 20) * 100
				created_count += 1
				root.add_child(volume)
				volumes.append(volume)
			for i in 6:
				var index := _random.randi() % volumes.size()
				if index < volumes.size() and is_instance_valid(volumes[index]):
					if not _do_random_action(volumes[index]):
						volumes.remove_at(index)
						break
			if _random.randi() % 2 == 0:
				await process_frame
			else:
				await physics_frame
		for volume in volumes:
			await _wait_for(volume.is_meshed, "shapes after random changes")
			if not volume.is_inside_tree():
				root.add_child(volume)
		await physics_frame
		await physics_frame
		for volume in volumes:
			checked_count += 1
			_check_solid_voxels(volume)
	_check(checked_count >= 40, "too few volumes were checked: %d" % checked_count)
	for volume in volumes:
		volume.free()
	_finished_tests += 1


## Returns false if the volume is gone
func _do_random_action(volume: VoxelVolume) -> bool:
	var a := Vector3i(_random.randi_range(-12, 12), _random.randi_range(-12, 12), _random.randi_range(-12, 12))
	match _random.randi() % 20:
		0:
			volume.body_enabled = not volume.body_enabled
		1:
			volume.chunk_size = 8 if volume.chunk_size == 16 else 16
		2:
			volume.collision_voxel_mask = _random.randi_range(1, 3)
		3:
			volume.remesh_all_blocks()
		4:
			if _random.randi() % 3 == 0:
				volume.clear()
		5:
			if volume.is_inside_tree():
				root.remove_child(volume)
			else:
				root.add_child(volume)
		6:
			volume.scale = Vector3(
				_random.randf_range(0.5, 2), _random.randf_range(0.5, 2), _random.randf_range(-2, -0.5)
			)
		7:
			volume.rotation = Vector3(_random.randf(), _random.randf(), _random.randf())
		8:
			if volume.is_inside_tree():
				volume.teleport(volume.global_transform.translated(Vector3(0.5, 0, 0)))
		9:
			volume.mesher = null if _random.randi() % 2 == 0 else _mesher
		10:
			if _random.randi() % 4 == 0:
				volume.free()
				return false
		11:
			volume.load_from_bytes(volume.save_to_bytes())
		12, 13:
			_fill(volume, a, a + Vector3i(9, 3, 7), _random.randi_range(0, 3))
		_:
			_fill(volume, a, a + Vector3i.ONE * _random.randi_range(1, 2), _random.randi_range(0, 3))
	return true


func _check_solid_voxels(volume: VoxelVolume) -> void:
	var tool := volume.get_voxel_tool()
	tool.channel = TYPE
	var box := volume.get_used_box().grow(1)
	var wrong_count := 0
	var first := ""
	var has_shapes := volume.body_enabled and volume.mesher != null
	for z in range(box.position.z, box.end.z):
		for y in range(box.position.y, box.end.y):
			for x in range(box.position.x, box.end.x):
				var value := tool.get_voxel(Vector3i(x, y, z))
				var mask := 2 if value == WATER else 1
				var expected := has_shapes and value != 0 and (mask & volume.collision_voxel_mask) != 0
				# In the lower half, so slabs are solid too
				if _is_solid(volume.global_transform * (Vector3(x, y, z) + Vector3(0.5, 0.25, 0.5))) != expected:
					wrong_count += 1
					if first.is_empty():
						first = "%s with the value %d" % [Vector3i(x, y, z), value]
	_check_equal(wrong_count, 0, "voxels with wrong shapes, first %s" % first)
