extends SceneTree
## Test of scripts that react to removed instances of VoxelInstancer (fork addition, see FORK.md). Instances are removed
## in several ways, and the callback removes more of them, edits the terrain, unloads the blocks or removes the item.
## Every removed instance must give one callback, and the other instances must stay. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/instance_removal_callbacks.gd

const ITEM_ID := 1
const BLOCK_SIZE := 16
const BLOCKS_PER_SIDE := 3
const GROUND_HEIGHT := 8.5
const TIMEOUT_FRAMES := 1500
const TOTAL_TIMEOUT_FRAMES := 40000
## More than the terrain needs to go through all its steps (loading, meshing, spawning...) when no task is slow
const SETTLE_FRAMES := 10
## Reaches the origins of the blocks next to the one it is in. See `_get_known_position`.
const BLAST_RADIUS := 17.0
## Instances further than this don't explode, so some are left
const CHAIN_END_X := 16.0

var _failed := false
var _frames := 0
var _terrain: VoxelTerrain
var _viewer: VoxelViewer
var _instancer: VoxelInstancer
var _case := ""
## Origins of the instances that gave a callback
var _callbacks: Array[Vector3] = []


class CallbackItem extends VoxelInstanceLibraryMultiMeshItem:
	var callback: Callable

	func _on_instance_removed(instancer: VoxelInstancer, transform: Transform3D) -> void:
		callback.call(instancer, transform)


class RemovalScene extends Node3D:
	static var on_created := Callable()

	func _init() -> void:
		# Also runs when the scene is made
		if on_created.is_valid():
			on_created.call()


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
	var finished := 0
	var expected := 0
	for trigger: String in ["sphere", "dig", "notify", "free"]:
		for reaction: String in ["nothing", "remove", "dig", "unload", "remove_item", "clear_library"]:
			expected += 1
			if await _test_callback(trigger, reaction):
				finished += 1
	expected += 2
	if await _test_free_instancer():
		finished += 1
	if await _test_removal_scene():
		finished += 1
	_check(finished == expected, "all tests ran to their end")
	print("Instance removal callbacks test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", _case, ": ", what)


func _create_terrain(item: VoxelInstanceLibraryMultiMeshItem) -> void:
	var instance_generator := VoxelInstanceGenerator.new()
	instance_generator.density = 0.05
	item.generator = instance_generator
	item.mesh = BoxMesh.new()
	item.collision_shapes = [BoxShape3D.new(), Transform3D()]
	var library := VoxelInstanceLibrary.new()
	library.add_item(ITEM_ID, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = library

	_terrain = VoxelTerrain.new()
	_terrain.mesher = VoxelMesherTransvoxel.new()
	_terrain.generator = _create_generator()
	_terrain.generate_collisions = false
	_terrain.max_view_distance = 64
	var side := BLOCKS_PER_SIDE * BLOCK_SIZE
	_terrain.bounds = AABB(Vector3(), Vector3(side, BLOCK_SIZE, side))
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 64
	_viewer.position = Vector3(side, BLOCK_SIZE, side) / 2.0
	root.add_child(_terrain)
	root.add_child(_viewer)
	_callbacks.clear()


func _create_generator() -> VoxelGenerator:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_SDF
	generator.height = GROUND_HEIGHT
	return generator


func _free_terrain() -> void:
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


## Waits until the terrain has nothing left to do, however slow the machine is
func _settle() -> void:
	var settled_frames := 0
	for i in TIMEOUT_FRAMES:
		await process_frame
		for j in 10000:
			if VoxelEngine.get_stats().thread_pools.general.tasks == 0:
				break
			OS.delay_msec(1)
		var stats := VoxelEngine.get_stats()
		var is_idle: bool = stats.thread_pools.general.tasks == 0 and stats.tasks.main_thread == 0
		settled_frames = settled_frames + 1 if is_idle else 0
		if settled_frames == SETTLE_FRAMES:
			return
	_check(false, "timed out waiting until the terrain has nothing left to do")


func _get_bodies() -> Array[VoxelInstancerRigidBody]:
	var bodies: Array[VoxelInstancerRigidBody] = []
	for child in _instancer.get_children():
		if child is VoxelInstancerRigidBody and not child.is_queued_for_deletion():
			bodies.append(child)
	return bodies


func _get_instance_count() -> int:
	return _instancer.debug_get_instance_counts().get(ITEM_ID, 0)


func _get_block_origin(position: Vector3) -> Vector3:
	return (position / BLOCK_SIZE).floor() * BLOCK_SIZE


## Without a renderer, Godot does not store the transforms of multimeshes. The instancer then finds every instance at the
## origin of its block.
func _get_known_position(position: Vector3) -> Vector3:
	return _get_block_origin(position) if DisplayServer.get_name() == "headless" else position


## Digs the ground of a block, but not at the origins of the next ones
func _dig(position: Vector3) -> void:
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_SDF
	tool.mode = VoxelTool.MODE_REMOVE
	var origin := Vector3i(_get_block_origin(position))
	tool.do_box(origin, origin + Vector3i.ONE * (BLOCK_SIZE - 3))


func _react(reaction: String, instancer: VoxelInstancer, transform: Transform3D) -> void:
	_callbacks.append(transform.origin)
	_check(instancer == _instancer, "the callback gets the instancer")
	if _callbacks.size() > 5000:
		# The same instances are removed again and again
		_check(false, "too many callbacks")
		return
	match reaction:
		"remove":
			if transform.origin.x < CHAIN_END_X:
				instancer.remove_instances_in_sphere(transform.origin, BLAST_RADIUS)
		"dig":
			# The same block again, then the next one
			_dig(transform.origin)
			if transform.origin.x < CHAIN_END_X:
				_dig(transform.origin + Vector3(BLOCK_SIZE, 0, 0))
		"unload":
			# Unloads all blocks at once
			_terrain.generator = _create_generator()
		"remove_item":
			if instancer.library.get_all_item_ids().has(ITEM_ID):
				instancer.library.remove_item(ITEM_ID)
		"clear_library":
			instancer.library = null


## Positions of the instances that have to be removed, by index
func _get_expected_removals(
	positions: Array[Vector3], trigger: String, reaction: String, target: int
) -> Dictionary[int, bool]:
	var removed: Dictionary[int, bool] = {}
	var pending: Array[int] = []
	var remove_where := func(condition: Callable) -> void:
		for i in positions.size():
			if not removed.has(i) and condition.call(positions[i]):
				removed[i] = true
				pending.append(i)
	var blast := func(center: Vector3) -> void:
		remove_where.call(func(p: Vector3) -> bool: return p.distance_squared_to(center) < BLAST_RADIUS * BLAST_RADIUS)
	var dig := func(center: Vector3) -> void:
		remove_where.call(func(p: Vector3) -> bool: return _get_block_origin(p) == _get_block_origin(center))

	match trigger:
		"sphere":
			blast.call(positions[target])
		"dig":
			dig.call(positions[target])
		_:
			removed[target] = true
			pending.append(target)
	while not pending.is_empty():
		var position := positions[pending.pop_back()]
		if reaction == "remove" and position.x < CHAIN_END_X:
			blast.call(position)
		elif reaction == "dig":
			dig.call(position)
			if position.x < CHAIN_END_X:
				dig.call(position + Vector3(BLOCK_SIZE, 0, 0))
	return removed


## Returns true if it ran to the end (a script error stops it)
func _test_callback(trigger: String, reaction: String) -> bool:
	_case = "%s, then %s" % [trigger, reaction]
	# Only the library keeps the item
	var item := CallbackItem.new()
	item.removal_behavior = VoxelInstanceLibraryMultiMeshItem.REMOVAL_BEHAVIOR_CALLBACK
	item.callback = func(instancer: VoxelInstancer, transform: Transform3D) -> void: _react(reaction, instancer, transform)
	_create_terrain(item)
	item = null
	await _settle()

	var bodies := _get_bodies()
	var positions: Array[Vector3] = []
	var target := -1
	for body in bodies:
		if target == -1 and _get_block_origin(body.position) == Vector3():
			target = positions.size()
		positions.append(_get_known_position(body.position))
	_check(bodies.size() > 50 and target != -1, "there are enough instances")
	_check(bodies.size() == _get_instance_count(), "every instance has a body")
	var expected := _get_expected_removals(positions, trigger, reaction, target)

	match trigger:
		"sphere":
			_instancer.remove_instances_in_sphere(positions[target], BLAST_RADIUS)
		"dig":
			_dig(positions[target])
		"notify":
			bodies[target].queue_free_and_notify_instancer()
		"free":
			bodies[target].free()

	var left := _get_bodies()
	var count := _get_instance_count()
	if reaction in ["unload", "remove_item", "clear_library"]:
		_check(left.is_empty() and count == 0, "no instance is left")
	else:
		_check(left.size() == count, "%d instances and %d bodies are left" % [count, left.size()])
		_check(
			_callbacks.size() == bodies.size() - count,
			"%d callbacks for %d removed instances" % [_callbacks.size(), bodies.size() - count]
		)
		_check(count > 0, "some instances are left")
		for body in left:
			_check(body.get_library_item_id() == ITEM_ID, "bodies know their item")

	# Which instances are at the edge of a hole depends on the shape of the ground
	if DisplayServer.get_name() == "headless" or (trigger != "dig" and reaction != "dig"):
		_check(
			_callbacks.size() == expected.size(),
			"%d callbacks instead of %d" % [_callbacks.size(), expected.size()]
		)
		var expected_positions: Array[Vector3] = []
		for i in bodies.size():
			if expected.has(i):
				expected_positions.append(positions[i])
			elif reaction in ["nothing", "remove", "dig"]:
				_check(is_instance_valid(bodies[i]) and left.has(bodies[i]), "instance %d is left" % i)
		_callbacks.sort()
		expected_positions.sort()
		for i in mini(_callbacks.size(), expected_positions.size()):
			if not _callbacks[i].is_equal_approx(expected_positions[i]):
				_check(false, "callback at %s instead of %s" % [_callbacks[i], expected_positions[i]])
				break

	# Bodies that are left still remove their own instance
	if not left.is_empty() and reaction == "nothing":
		left[0].free()
		_check(_get_instance_count() == count - 1, "another instance can be removed")

	await _settle()
	if reaction == "unload":
		_check(_get_instance_count() == bodies.size(), "instances are back when the blocks load again")
	await _free_terrain()
	return true


## The instances after the first one have nothing to be removed from anymore
func _test_free_instancer() -> bool:
	_case = "free the instancer"
	var item := CallbackItem.new()
	item.removal_behavior = VoxelInstanceLibraryMultiMeshItem.REMOVAL_BEHAVIOR_CALLBACK
	item.callback = func(instancer: VoxelInstancer, transform: Transform3D) -> void:
		_callbacks.append(transform.origin)
		instancer.free()
	_create_terrain(item)
	await _settle()
	_check(_get_instance_count() > 1, "there are enough instances")
	_instancer.remove_instances_in_sphere(_viewer.position, 1000.0)
	_check(not is_instance_valid(_instancer), "the instancer is gone")
	_check(_callbacks.size() == 1, "%d callbacks instead of 1" % _callbacks.size())
	await _settle()
	await _free_terrain()
	return true


## Scripts of a removal scene also run when an instance is removed
func _test_removal_scene() -> bool:
	_case = "removal scene"
	var node := RemovalScene.new()
	var scene := PackedScene.new()
	scene.pack(node)
	node.free()
	var item := VoxelInstanceLibraryMultiMeshItem.new()
	item.removal_behavior = VoxelInstanceLibraryMultiMeshItem.REMOVAL_BEHAVIOR_INSTANTIATE
	item.removal_scene = scene
	_create_terrain(item)
	await _settle()

	var count := _get_instance_count()
	RemovalScene.on_created = func() -> void:
		if _callbacks.size() < 5000:
			_callbacks.append(Vector3())
			_instancer.remove_instances_in_sphere(Vector3(BLOCK_SIZE, 0, 0), BLAST_RADIUS)
	_instancer.remove_instances_in_sphere(Vector3(), BLAST_RADIUS)
	RemovalScene.on_created = Callable()
	var removed := count - _get_instance_count()
	_check(removed > 0 and removed < count, "some instances are removed")
	_check(_get_bodies().size() == count - removed, "removed instances have no body")
	await process_frame
	var scene_count := 0
	for child in _instancer.get_children():
		if child is RemovalScene:
			scene_count += 1
	_check(scene_count == removed, "%d scenes for %d removed instances" % [scene_count, removed])

	# The scene can be gone when it is its turn
	RemovalScene.on_created = func() -> void: item.removal_scene = null
	_instancer.remove_instances_in_sphere(Vector3(BLOCK_SIZE, 0, BLOCK_SIZE) * 2, 1000.0)
	RemovalScene.on_created = Callable()
	_check(_get_instance_count() == 0, "all instances are removed")
	await _free_terrain()
	return true
