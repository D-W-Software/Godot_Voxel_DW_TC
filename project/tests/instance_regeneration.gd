extends SceneTree
## Test of the instances of VoxelInstancer after their layer is regenerated, and of scenes that move (fork addition, see
## FORK.md). Edited blocks must keep their instances, the others must have those of the new settings. Scenes that moved to
## another part of their block must be saved once. Nothing must go to another stream when it changes. Instances are saved
## in a VoxelStreamMemory. Exits with 1 if anything is wrong. `-- N` only runs case N.
##   godot --headless --path project -s res://tests/instance_regeneration.gd

enum Kind { BODY, SCENE }
## When instances are removed: before their block unloads and loads again, or since it was loaded (then saved or not)
enum Edit { NONE, LOADED, SAVED, UNSAVED }

const ITEM_ID := 1
const OTHER_ITEM_ID := 2
const LOD_COUNT := 2
const DENSITY := 0.03
const OTHER_DENSITY := 0.05
const DATA_BLOCK_SIZE := 16
const HALF_SIDE := 64
const GROUND_HEIGHT := 8.5
## The instances nearest to these are removed. They are in different blocks.
const TARGETS: Array[Vector2] = [Vector2(40, 8), Vector2(-40, -8), Vector2(24, -56), Vector2(-8, 56)]
const TOLERANCE := 0.01
const TIMEOUT_FRAMES := 3000
## More than the terrain needs to go through all its steps (loading, meshing, spawning...) when no task is slow
const SETTLE_FRAMES := 10


## Counts errors, which can come from any thread. Script errors would otherwise only stop the running function.
class ErrorCounter extends Logger:
	var _mutex := Mutex.new()
	var _count := 0

	func _log_error(_function: String, _file: String, _line: int, _code: String, _rationale: String, _editor: bool,
			type: int, _backtraces: Array[ScriptBacktrace]) -> void:
		if type != ERROR_TYPE_WARNING:
			_mutex.lock()
			_count += 1
			_mutex.unlock()

	func get_count() -> int:
		_mutex.lock()
		var count := _count
		_mutex.unlock()
		return count


var _errors := ErrorCounter.new()
var _failed := false
var _case_number := 0
var _case := ""
var _terrain: VoxelNode
var _viewer: VoxelViewer
var _instancer: VoxelInstancer


func _initialize() -> void:
	OS.add_logger(_errors)
	_run.call_deferred()


func _process(_delta: float) -> bool:
	if _errors.get_count() > 0:
		printerr("FAILED: there were errors")
		quit(1)
		return true
	return false


func _run() -> void:
	for mesh_block_size: int in [16, 32]:
		for kind: Kind in [Kind.BODY, Kind.SCENE]:
			for edit: Edit in Edit.values():
				await _test_regenerate("fixed", mesh_block_size, 0, kind, edit)
				await _test_regenerate("octree", mesh_block_size, 1, kind, edit)
				await _test_regenerate("clipbox", mesh_block_size, 1, kind, edit)
	for remove_in_new_block: bool in [false, true]:
		await _test_moved_scene("fixed", 0, remove_in_new_block)
		await _test_moved_scene("octree", 1, remove_in_new_block)
		await _test_moved_scene("clipbox", 1, remove_in_new_block)
	await _test_remove_reused_scenes()
	for by_edit: bool in [false, true]:
		await _test_remove_moved_scene("fixed", 0, by_edit)
		await _test_remove_moved_scene("octree", 1, by_edit)
		await _test_remove_moved_scene("clipbox", 1, by_edit)
	for edit: Edit in [Edit.LOADED, Edit.SAVED, Edit.UNSAVED]:
		for move: bool in [false, true]:
			await _test_change_stream("fixed", 0, edit, move)
			await _test_change_stream("octree", 1, edit, move)
			await _test_change_stream("clipbox", 1, edit, move)
	print("Instance regeneration test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", _case, ": ", what)


## Returns false if the case must not run
func _begin_case(description: String) -> bool:
	_case_number += 1
	var only := OS.get_cmdline_user_args()
	if not only.is_empty() and only[0] != str(_case_number):
		return false
	_case = "case %d (%s)" % [_case_number, description]
	print(_case)
	return true


func _test_regenerate(terrain_type: String, mesh_block_size: int, lod_index: int, kind: Kind, edit: Edit) -> void:
	if not _begin_case("%s, mesh blocks of %d, LOD %d, %s, edits: %s" % [
		terrain_type, mesh_block_size, lod_index, Kind.find_key(kind), Edit.find_key(edit)
	]):
		return

	# What the new settings generate where nothing was edited
	await _create_terrain(terrain_type, mesh_block_size, _create_item(kind, lod_index, OTHER_DENSITY))
	var expected := _get_positions()
	_check(expected.size() > 100, "there are enough instances (%d)" % expected.size())
	await _remove_terrain()

	var item := _create_item(kind, lod_index, DENSITY)
	await _create_terrain(terrain_type, mesh_block_size, item)
	_check(_get_instances().size() > 100, "there are enough instances (%d)" % _get_instances().size())

	var edited_blocks: Dictionary[Vector3i, bool] = {}
	if edit != Edit.NONE:
		for target in TARGETS:
			var instance := _find_nearest(target)
			edited_blocks[_get_data_block(instance.position, lod_index)] = true
			instance.free()
		if edit == Edit.LOADED:
			await _reload_blocks()
		elif edit == Edit.SAVED:
			_terrain.save_modified_blocks()
			await _settle()

	var kept: Dictionary[Node3D, Vector3] = {}
	for instance in _get_instances():
		if edited_blocks.has(_get_data_block(instance.position, lod_index)):
			kept[instance] = instance.position
	expected = expected.filter(
		func(p: Vector3) -> bool: return not edited_blocks.has(_get_data_block(p, lod_index))
	)
	expected.append_array(kept.values())

	item.generator.density = OTHER_DENSITY
	await _settle()

	# Without a renderer, Godot does not store the transforms of multimeshes, so the instancer finds every instance at the
	# origin of its block. That only matters if a part of a block is kept.
	if edit == Edit.NONE or kind == Kind.SCENE or mesh_block_size == 16 or DisplayServer.get_name() != "headless":
		_check_positions(expected, "after the layer is regenerated")
	if kind == Kind.SCENE:
		for instance: Variant in kept:
			_check(
				is_instance_valid(instance) and instance.position.distance_to(kept[instance]) < TOLERANCE,
				"a scene of an edited block was removed or used for another instance"
			)

	if edit != Edit.NONE:
		# Nothing of a new item was edited yet, so it must be in every block
		var before := _get_instances()
		_instancer.library.add_item(OTHER_ITEM_ID, _create_item(kind, lod_index, OTHER_DENSITY))
		await _settle()
		for instance in _get_instances():
			if not before.has(instance):
				edited_blocks.erase(_get_data_block(instance.position, lod_index))
		_check(edited_blocks.is_empty(), "a new item is not in the blocks where another one was edited")

	await _remove_terrain()


## A scene moves to another data block of its mesh block, then another scene is removed in one of these two blocks
func _test_moved_scene(terrain_type: String, lod_index: int, remove_in_new_block: bool) -> void:
	if not _begin_case("%s, LOD %d, moved scene, another one is removed in its %s block" % [
		terrain_type, lod_index, "new" if remove_in_new_block else "old"
	]):
		return
	await _create_terrain(terrain_type, 32, _create_item(Kind.SCENE, lod_index, DENSITY))

	var data_block_size := DATA_BLOCK_SIZE << lod_index
	var half := data_block_size / 2.0
	var moved := _find_nearest(Vector2(half, half))
	_check(_get_data_block(moved.position, lod_index) == Vector3i(0, 0, 0), "the scene is in the first block")
	moved.position.x += data_block_size
	_check(_get_data_block(moved.position, lod_index) == Vector3i(1, 0, 0), "the scene is in the second block")

	for instance in _get_instances():
		if (
			instance != moved
			and _get_data_block(instance.position, lod_index) == Vector3i(1 if remove_in_new_block else 0, 0, 0)
		):
			instance.free()
			break

	var expected := _get_positions()
	await _reload_blocks()
	_check_positions(expected, "after loading")
	await _remove_terrain()


## A scene moves to another data block of its mesh block, then an operation removes it there. Its old block must be saved.
func _test_remove_moved_scene(terrain_type: String, lod_index: int, by_edit: bool) -> void:
	if not _begin_case("%s, LOD %d, moved scene is removed %s" % [
		terrain_type, lod_index, "by an edit" if by_edit else "in a sphere"
	]):
		return
	await _create_terrain(terrain_type, 32, _create_item(Kind.SCENE, lod_index, DENSITY))

	var data_block_size := DATA_BLOCK_SIZE << lod_index
	var moved := _find_nearest(Vector2(data_block_size, data_block_size) / 2.0)
	_check(_get_data_block(moved.position, lod_index) == Vector3i(0, 0, 0), "the scene is in the first block")
	# High above the ground, so that nothing else is removed
	moved.position += Vector3(data_block_size, 4.0, 0.0)
	_check(_get_data_block(moved.position, lod_index) == Vector3i(1, 0, 0), "the scene is in the second block")

	var expected := _get_positions()
	expected.erase(moved.position)
	if by_edit:
		var tool := _terrain.get_voxel_tool()
		tool.channel = VoxelBuffer.CHANNEL_SDF
		tool.mode = VoxelTool.MODE_REMOVE
		tool.do_box(Vector3i(moved.position.floor()), Vector3i(moved.position.floor()))
	else:
		_instancer.remove_instances_in_sphere(moved.position, 1.0)
	await _settle()
	_check_positions(expected, "after removing")
	await _reload_blocks()
	_check_positions(expected, "after loading")
	await _remove_terrain()


## The stream changes while blocks are loaded. Nothing of the previous one must get into the new one.
func _test_change_stream(terrain_type: String, lod_index: int, edit: Edit, move: bool) -> void:
	if not _begin_case("%s, LOD %d, change of the stream, edits: %s, %s" % [
		terrain_type, lod_index, Edit.find_key(edit), "moved scenes" if move else "no moved scenes"
	]):
		return
	await _create_terrain(terrain_type, 32, _create_item(Kind.SCENE, lod_index, DENSITY))
	var other_stream := _terrain.stream
	for target in TARGETS:
		_find_nearest(target).free()
	await _reload_blocks()
	var expected := _get_positions()

	_terrain.stream = VoxelStreamMemory.new()
	await _settle()
	_check(_get_instances().size() == expected.size() + TARGETS.size(), "the new stream has no edits")
	# Edit the same blocks, but not the same instances
	for target in TARGETS:
		for i in 2:
			_find_nearest(target).free()
	if edit == Edit.LOADED:
		await _reload_blocks()
	elif edit == Edit.SAVED:
		_terrain.save_modified_blocks()
		await _settle()
	if move:
		var data_block_size := DATA_BLOCK_SIZE << lod_index
		var moved_count := 0
		for instance in _get_instances():
			var block := _get_data_block(instance.position, lod_index)
			if posmod(block.x, 2) == 0:
				instance.position.x += data_block_size
				moved_count += 1
		_check(moved_count > 0, "there are scenes to move")

	_terrain.stream = other_stream
	await _settle()
	_check_positions(expected, "after changing the stream")
	# From the stream itself
	await _reload_blocks()
	_check_positions(expected, "after loading")
	await _remove_terrain()


## Scenes are used again in another data block of their mesh block. That block must be saved when they are removed.
func _test_remove_reused_scenes() -> void:
	if not _begin_case("scenes that were used again in another data block are removed"):
		return
	# With few scenes, removing one does not also save its data block because of another one
	var item := _create_item(Kind.SCENE, 0, 0.002)
	await _create_terrain("fixed", 32, item)
	var previous_blocks: Dictionary[Node3D, Vector3i] = {}
	for instance in _get_instances():
		previous_blocks[instance] = _get_data_block(instance.position, 0)
	item.generator.density = 0.003
	await _settle()

	var removed_count := 0
	for instance in _get_instances():
		if previous_blocks.has(instance) and previous_blocks[instance] != _get_data_block(instance.position, 0):
			instance.free()
			removed_count += 1
	_check(removed_count > 0, "scenes are used again in another data block")

	var expected := _get_positions()
	await _reload_blocks()
	_check_positions(expected, "after loading")
	await _remove_terrain()


func _create_item(kind: Kind, lod_index: int, density: float) -> VoxelInstanceLibraryItem:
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
		item.collision_shapes = [BoxShape3D.new(), Transform3D()]
	item.persistent = true
	item.lod_index = lod_index
	item.generator = VoxelInstanceGenerator.new()
	# Vertices can be exactly between two blocks
	item.generator.emit_mode = VoxelInstanceGenerator.EMIT_FROM_FACES
	item.generator.density = density
	# Not on the sides of the terrain
	item.generator.max_slope_degrees = 45.0
	return item


func _create_terrain(terrain_type: String, mesh_block_size: int, item: VoxelInstanceLibraryItem) -> void:
	var bounds := AABB(Vector3(-HALF_SIDE, -64, -HALF_SIDE), Vector3(HALF_SIDE * 2, 128, HALF_SIDE * 2))
	if terrain_type == "fixed":
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 256
		terrain.bounds = bounds
		terrain.mesh_block_size = mesh_block_size
		_terrain = terrain
	else:
		var terrain := VoxelLodTerrain.new()
		terrain.streaming_system = (
			VoxelLodTerrain.STREAMING_SYSTEM_LEGACY_OCTREE
			if terrain_type == "octree"
			else VoxelLodTerrain.STREAMING_SYSTEM_CLIPBOX
		)
		terrain.lod_count = LOD_COUNT
		# All of the terrain has LOD 0
		terrain.lod_distance = 128.0
		terrain.view_distance = 256
		terrain.voxel_bounds = bounds
		terrain.mesh_block_size = mesh_block_size
		_terrain = terrain
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_SDF
	generator.height = GROUND_HEIGHT
	_terrain.generator = generator
	_terrain.stream = VoxelStreamMemory.new()
	_terrain.mesher = VoxelMesherTransvoxel.new()
	_terrain.generate_collisions = false

	var library := VoxelInstanceLibrary.new()
	library.add_item(ITEM_ID, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = library
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	_viewer.position = Vector3(0, GROUND_HEIGHT, 0)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _settle()


func _remove_terrain() -> void:
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


func _reload_blocks() -> void:
	_viewer.position.x = 100000.0
	await _settle()
	_check(_get_instances().is_empty(), "blocks unload")
	_viewer.position.x = 0.0
	await _settle()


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


## Bodies or scenes of the instances
func _get_instances() -> Array[Node3D]:
	var instances: Array[Node3D] = []
	for child in _instancer.get_children():
		if child is Node3D and not child.is_queued_for_deletion():
			instances.append(child)
	return instances


func _get_positions() -> Array[Vector3]:
	var positions: Array[Vector3] = []
	for instance in _get_instances():
		positions.append(instance.position)
	return positions


func _find_nearest(target: Vector2) -> Node3D:
	var nearest: Node3D = null
	var nearest_distance := INF
	for instance in _get_instances():
		var distance := Vector2(instance.position.x, instance.position.z).distance_to(target)
		if distance < nearest_distance:
			nearest_distance = distance
			nearest = instance
	return nearest


func _get_data_block(position: Vector3, lod_index: int) -> Vector3i:
	return Vector3i((position / (DATA_BLOCK_SIZE << lod_index)).floor())


func _check_positions(expected: Array[Vector3], when: String) -> void:
	var positions := _get_positions()
	_check(positions.size() == expected.size(), "%d instances instead of %d %s" % [
		positions.size(), expected.size(), when
	])
	var missing := 0
	for position in expected:
		if not positions.any(func(p: Vector3) -> bool: return p.distance_to(position) < TOLERANCE):
			missing += 1
	_check(missing == 0, "%d instances are missing %s" % [missing, when])
