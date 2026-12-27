extends SceneTree
## Compares the instances of a VoxelTerrain after its bounds changed with those of a new terrain, and checks that edited
## and saved instances stay as they are (fork addition).
## Prints "Instance bounds test passed" and exits with 0, or exits with 1.
##   godot --headless --path project -s res://tests/instance_bounds.gd

enum Kind { MULTIMESH, SCENE }
enum Storage { STREAM, NO_STREAM, NOT_PERSISTENT }

const ITEM_ID := 1
const LARGE := AABB(Vector3(-64, -32, -64), Vector3(128, 64, 128))
## Starts at X = -48 and ends at X = -16, in the middle of mesh blocks if they have 32 voxels
const SMALL := AABB(Vector3(-48, -32, -64), Vector3(32, 64, 128))
## Overlaps with half of the small bounds
const MOVED := AABB(Vector3(-32, -32, -48), Vector3(64, 64, 80))
const GROUND_HEIGHT := 8.5
const RADIUS := 5
## Centers of areas where instances are removed. In data blocks that the small bounds keep, but whose mesh blocks can be
## cut.
const INSIDE: Array[Vector2] = [Vector2(-24, 8), Vector2(-40, -24)]
## Outside of the small bounds, but in the same mesh blocks if they have 32 voxels
const OUTSIDE: Array[Vector2] = [Vector2(-8, 8), Vector2(-56, -24)]
## Center of a dug area that is only edited while the bounds are small. It reaches the edge.
const AT_EDGE := Vector2(-20, 40)
## In the same data block as the first area
const DUG_WHILE_LOADING := Vector2(-29, 13)
const DATA_BLOCK_SIZE := 16
const TOLERANCE := 0.02
const TIMEOUT_FRAMES := 3000
## Frames without tasks after which nothing more is expected to happen
const SETTLE_FRAMES := 10

var _failed := false
var _case := ""
var _terrain: VoxelNode
var _instancer: VoxelInstancer
var _viewer: VoxelViewer


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	for mesh_block_size: int in [16, 32]:
		for kind: Kind in Kind.values():
			await _test_same_as_new(mesh_block_size, kind)
			await _test_change_while_loading(mesh_block_size, kind)
			for storage: Storage in Storage.values():
				await _test_edited(mesh_block_size, kind, storage)
		await _test_saves(mesh_block_size)
	if _failed:
		print("Instance bounds test FAILED")
	else:
		print("Instance bounds test passed")
	quit(1 if _failed else 0)


func _begin_case(description: String, mesh_block_size: int, kind: Kind) -> void:
	_case = "%s, mesh blocks of %d, %s" % [description, mesh_block_size, Kind.find_key(kind)]
	print(_case)


func _test_same_as_new(mesh_block_size: int, kind: Kind) -> void:
	_begin_case("same as a new terrain", mesh_block_size, kind)
	var expected := {}
	for bounds: AABB in [LARGE, SMALL, MOVED]:
		await _create_terrain(mesh_block_size, bounds, _create_item(kind))
		expected[bounds] = _get_positions()
		_check(expected[bounds].size() > 20, "a new terrain has instances")
		_check_inside(bounds, "in a new terrain")
		await _remove_terrain()

	await _create_terrain(mesh_block_size, LARGE, _create_item(kind))
	for bounds: AABB in [SMALL, LARGE, MOVED, SMALL, MOVED, LARGE]:
		_terrain.bounds = bounds
		await _settle()
		_check_same(_get_positions(), expected[bounds], "after bounds became %s" % bounds)
	await _remove_terrain()


## Meshes and instances requested with other bounds must not be used
func _test_change_while_loading(mesh_block_size: int, kind: Kind) -> void:
	_begin_case("changes while loading", mesh_block_size, kind)
	await _create_terrain(mesh_block_size, SMALL, _create_item(kind))
	var expected_small := _get_positions()
	await _remove_terrain()
	await _create_terrain(mesh_block_size, LARGE, _create_item(kind), Storage.STREAM)
	var expected_large := _get_positions()
	# Loading tasks finish, but the instancer gets the results of the first ones last
	_instancer.set_process_internal(false)
	_terrain.bounds = SMALL
	await _settle()
	_instancer._debug_hold_loading_results(-1)
	_terrain.bounds = LARGE
	await _settle()
	_instancer.set_process_internal(true)
	await _settle()
	_instancer._debug_release_loading_results()
	await _settle()
	_check_same(_get_positions(), expected_large, "after late results")

	for frames: int in [1, 2, 3, 5]:
		for i in 6:
			_terrain.bounds = SMALL if i % 2 == 0 else LARGE
			for j in frames:
				await process_frame
		await _settle()
		_check_same(_get_positions(), expected_large, "after changes every %d frames, larger" % frames)
		_terrain.bounds = SMALL
		await _settle()
		_check_same(_get_positions(), expected_small, "after changes every %d frames, smaller" % frames)
		_terrain.bounds = LARGE
		await _settle()
	await _remove_terrain()


## Instances that were removed do not come back in blocks that stay loaded, also if they are not saved
func _test_edited(mesh_block_size: int, kind: Kind, storage: Storage) -> void:
	_begin_case("edited, %s" % Storage.find_key(storage), mesh_block_size, kind)
	var item := _create_item(kind)
	item.persistent = storage != Storage.NOT_PERSISTENT
	await _create_terrain(mesh_block_size, LARGE, item, storage)
	var before := _get_positions()
	_remove_instances(INSIDE[0])
	_dig(INSIDE[1])
	await _settle()
	var edited := _in_data_blocks(_get_positions(), INSIDE)
	_check(edited.size() < _in_data_blocks(before, INSIDE).size(), "instances are removed")
	_check(edited.size() > 0, "instances are left")

	for i in 2:
		_terrain.bounds = SMALL
		await _settle()
		_check_inside(SMALL, "when smaller")
		_check_same(_in_data_blocks(_get_positions(), INSIDE), edited, "in edited blocks when smaller")
		_terrain.bounds = LARGE
		await _settle()
		_check_same(_in_data_blocks(_get_positions(), INSIDE), edited, "in edited blocks when larger again")

	# Bounds change again before the block is loaded
	_instancer.set_process_internal(false)
	for bounds: AABB in [SMALL, LARGE, SMALL]:
		_terrain.bounds = bounds
		await _settle()
	_instancer.set_process_internal(true)
	await _settle()
	_check_inside(SMALL, "after changes while loading")
	_check_same(_in_data_blocks(_get_positions(), INSIDE), edited, "in edited blocks after changes while loading")

	# Edited when the terrain has just processed the new bounds, so instances at the edge are not there yet
	_terrain.bounds = LARGE
	await _settle()
	var is_in_hole := func(p: Vector3) -> bool: return Vector2(p.x, p.z).distance_to(DUG_WHILE_LOADING) < RADIUS - 1
	_check(_get_positions().any(is_in_hole), "there are instances to dig")
	_terrain.bounds = SMALL
	await process_frame
	_dig(DUG_WHILE_LOADING)
	await _settle()
	_check(not _get_positions().any(is_in_hole), "instances above removed ground are gone")
	await _remove_terrain()


## Saved instances outside smaller bounds are not lost, whatever is saved or unloads in the meantime
func _test_saves(mesh_block_size: int) -> void:
	for save_while_small: bool in [false, true]:
		for unload_while_small: bool in [false, true]:
			_begin_case(
				"saved, save: %s, unload: %s" % [save_while_small, unload_while_small], mesh_block_size, Kind.MULTIMESH
			)
			await _create_terrain(mesh_block_size, LARGE, _create_item(Kind.MULTIMESH), Storage.STREAM)
			for area in INSIDE + OUTSIDE:
				_remove_instances(area)
			await _settle()
			var edited := _in_data_blocks(_get_positions(), INSIDE + OUTSIDE)
			var edited_inside := _in_data_blocks(edited, INSIDE)
			_check(edited.size() > edited_inside.size(), "instances are left outside")

			_terrain.bounds = SMALL
			await _settle()
			_check_inside(SMALL, "when smaller")
			_check_same(_in_data_blocks(_get_positions(), INSIDE), edited_inside, "when smaller")
			# Marks blocks at the edge as modified
			_dig(AT_EDGE)
			_dig(Vector2(INSIDE[0].x, INSIDE[0].y + 5))
			_remove_instances(OUTSIDE[0])
			await _settle()
			edited_inside = _in_data_blocks(_get_positions(), INSIDE)
			var edge := _in_data_blocks(_get_positions(), [AT_EDGE])
			if save_while_small:
				_terrain.save_modified_blocks()
				await _settle()
			if unload_while_small:
				_viewer.position.x = 100000.0
				await _settle()
				_check(_get_positions().is_empty(), "blocks unload")
				_viewer.position.x = 0.0
				await _settle()
				_check_same(_in_data_blocks(_get_positions(), INSIDE), edited_inside, "after loading when smaller")

			_terrain.bounds = LARGE
			await _settle()
			var expected := _in_data_blocks(edited, OUTSIDE) + edited_inside
			_check_same(_in_data_blocks(_get_positions(), INSIDE + OUTSIDE), expected, "when larger again")
			_check_same(_in_data_blocks(_get_positions(), [AT_EDGE]), edge, "at the edge when larger again")

			# From the stream
			_viewer.position.x = 100000.0
			await _settle()
			_viewer.position.x = 0.0
			await _settle()
			_check_same(_in_data_blocks(_get_positions(), INSIDE + OUTSIDE), expected, "after loading")
			await _remove_terrain()


func _remove_instances(area: Vector2) -> void:
	_instancer.remove_instances_in_sphere(Vector3(area.x, GROUND_HEIGHT, area.y), RADIUS)


func _dig(area: Vector2) -> void:
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_SDF
	tool.mode = VoxelTool.MODE_REMOVE
	tool.do_box(
		Vector3i(int(area.x) - RADIUS, 2, int(area.y) - RADIUS),
		Vector3i(int(area.x) + RADIUS, 12, int(area.y) + RADIUS)
	)


func _create_item(kind: Kind) -> VoxelInstanceLibraryItem:
	var item: VoxelInstanceLibraryItem
	if kind == Kind.SCENE:
		var node := Node3D.new()
		var scene := PackedScene.new()
		scene.pack(node)
		node.free()
		item = VoxelInstanceLibrarySceneItem.new()
		item.scene = scene
	else:
		item = VoxelInstanceLibraryMultiMeshItem.new()
		item.mesh = BoxMesh.new()
		# Bodies tell positions
		item.collision_shapes = [BoxShape3D.new(), Transform3D()]
	item.persistent = true
	item.generator = VoxelInstanceGenerator.new()
	# Vertices can be exactly between two blocks
	item.generator.emit_mode = VoxelInstanceGenerator.EMIT_FROM_FACES
	item.generator.density = 0.05
	# Not on the sides of the terrain
	item.generator.max_slope_degrees = 45.0
	return item


func _create_terrain(
	mesh_block_size: int, bounds: AABB, item: VoxelInstanceLibraryItem, storage := Storage.NO_STREAM
) -> void:
	_terrain = VoxelTerrain.new()
	_terrain.bounds = bounds
	_terrain.mesh_block_size = mesh_block_size
	_terrain.max_view_distance = 256
	_terrain.generate_collisions = false
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_SDF
	generator.height = GROUND_HEIGHT
	_terrain.generator = generator
	if storage != Storage.NO_STREAM:
		_terrain.stream = VoxelStreamMemory.new()
	_terrain.mesher = VoxelMesherTransvoxel.new()
	var library := VoxelInstanceLibrary.new()
	library.add_item(ITEM_ID, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = library
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _settle()


func _remove_terrain() -> void:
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
	_check(false, "the terrain settles")


## Bodies or scenes of the instances
func _get_positions() -> Array[Vector3]:
	var positions: Array[Vector3] = []
	for child in _instancer.get_children():
		if child is Node3D and not child.is_queued_for_deletion():
			positions.append(child.position)
	_check(
		positions.size() == _instancer.debug_get_instance_counts().get(ITEM_ID, 0), "each instance has a body or scene"
	)
	return positions


## Gets positions that are in the same columns of data blocks as one of the areas
func _in_data_blocks(positions: Array[Vector3], areas: Array[Vector2]) -> Array[Vector3]:
	var columns := areas.map(func(area: Vector2) -> Vector2: return (area / DATA_BLOCK_SIZE).floor())
	return positions.filter(
		func(p: Vector3) -> bool: return (Vector2(p.x, p.z) / DATA_BLOCK_SIZE).floor() in columns
	)


func _check_inside(bounds: AABB, when: String) -> void:
	var outside := _get_positions().filter(func(p: Vector3) -> bool: return not bounds.grow(TOLERANCE).has_point(p))
	_check(outside.is_empty(), "%d instances are outside %s, such as %s" % [outside.size(), when, outside.slice(0, 1)])


func _check_same(positions: Array[Vector3], expected: Array[Vector3], when: String) -> void:
	_check(positions.size() == expected.size(), "%d instances instead of %d %s" % [positions.size(), expected.size(), when])
	var wrong := _get_others(positions, expected)
	_check(wrong.is_empty(), "%d wrong instances %s, such as %s" % [wrong.size(), when, wrong.slice(0, 1)])
	var missing := _get_others(expected, positions)
	_check(missing.is_empty(), "%d missing instances %s, such as %s" % [missing.size(), when, missing.slice(0, 1)])


## Gets positions that are not in the second array
func _get_others(positions: Array[Vector3], others: Array[Vector3]) -> Array[Vector3]:
	return positions.filter(
		func(p: Vector3) -> bool:
			return not others.any(func(other: Vector3) -> bool: return p.distance_to(other) < TOLERANCE)
	)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAILED: ", _case, ": ", what)
