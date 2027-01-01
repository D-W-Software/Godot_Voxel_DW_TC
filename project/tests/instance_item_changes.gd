extends SceneTree
## Test of saved instances of items that are added to a VoxelInstanceLibrary, replaced, or change their LOD while blocks
## are loaded (fork addition, see FORK.md). They must appear, and saving edits made before, during or after that must not
## lose them. Exits with 1 if anything is wrong. `-- N` only runs case N.
##   godot --headless --path project -s res://tests/instance_item_changes.gd

## What happens to the tested item. "Without generator" is about the item after the change.
enum Change { ADD_WITHOUT_GENERATOR, ADD_WITH_GENERATOR, ADD_BEFORE_GENERATOR, REPLACE_WITHOUT_GENERATOR, LOD }

const ITEM_ID := 1
## An item that stays in the library, so that blocks are saved also when the tested one is not there
const OTHER_ITEM_ID := 2
const DENSITY := 0.03
const HALF_SIDE := 64
const GROUND_HEIGHT := 8.5
## In different data blocks at LOD 0 and 1. Instances are edited in these blocks, others are never saved.
const AREAS: Array[Vector2] = [Vector2(8, 8), Vector2(56, 24), Vector2(-24, -40), Vector2(24, -56)]
## Saved positions are slightly rounded
const TOLERANCE := 0.02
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
## Own folder, so that tests which run at the same time do not share the file
var _directory: DirAccess
var _database_path := ""
var _terrain: VoxelNode
var _viewer: VoxelViewer
var _instancer: VoxelInstancer
var _library: VoxelInstanceLibrary
## If not set, terrains use a file
var _memory_stream: VoxelStreamMemory
## Of the other item
var _lod_index := 0


func _initialize() -> void:
	OS.add_logger(_errors)
	_directory = DirAccess.create_temp("instance_item_changes")
	_database_path = _directory.get_current_dir().path_join("instances.sqlite")
	_run.call_deferred()


func _process(_delta: float) -> bool:
	if _errors.get_count() > 0:
		printerr("FAILED: there were errors")
		quit(1)
		return true
	return false


func _run() -> void:
	for change: Change in Change.values():
		for terrain_type: String in ["fixed", "octree", "clipbox"]:
			for mesh_block_size: int in [16, 32]:
				for with_memory_stream: bool in [false, true]:
					for with_scenes: bool in [false, true]:
						await _test(change, terrain_type, mesh_block_size, with_memory_stream, with_scenes)
	await _test_change_while_loading("fixed", true)
	for terrain_type: String in ["octree", "clipbox"]:
		for with_visuals: bool in [true, false]:
			await _test_change_while_loading(terrain_type, with_visuals)
	# Errors of threads can come after the last frame
	_failed = _failed or _errors.get_count() > 0
	print("Instance item changes test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", _case, ": ", what)


func _test(
	change: Change, terrain_type: String, mesh_block_size: int, with_memory_stream: bool, with_scenes: bool
) -> void:
	_case_number += 1
	var only := OS.get_cmdline_user_args()
	if not only.is_empty() and only[0] != str(_case_number):
		return
	_case = "case %d (%s, %s, mesh blocks of %d, %s stream, %s)" % [
		_case_number, Change.find_key(change), terrain_type, mesh_block_size,
		"memory" if with_memory_stream else "file", "scenes" if with_scenes else "bodies"
	]
	print(_case)
	_memory_stream = VoxelStreamMemory.new() if with_memory_stream else null
	_lod_index = 0 if terrain_type == "fixed" else 1

	# The items have different kinds, to tell their instances apart
	var item := _create_item(with_scenes, _lod_index)
	var other_item := _create_item(not with_scenes, _lod_index)
	other_item.generator.offset_along_normal = 1.0
	_library = VoxelInstanceLibrary.new()
	_library.add_item(ITEM_ID, item)
	_library.add_item(OTHER_ITEM_ID, other_item)
	await _create_terrain(terrain_type, mesh_block_size)
	_remove_one_per_area(ITEM_ID)
	_remove_one_per_area(OTHER_ITEM_ID)
	await _reload_blocks()

	if change == Change.LOD:
		await _test_lod_change(item, terrain_type)
	else:
		await _test_new_item(change, with_scenes)

	await _remove_terrain()


## Blocks that are loading start again when the generator changes. They must get the same instances as without that, also
## if the terrain has no mesh to show, and only collisions.
func _test_change_while_loading(terrain_type: String, with_visuals: bool) -> void:
	_case_number += 1
	var only := OS.get_cmdline_user_args()
	if not only.is_empty() and only[0] != str(_case_number):
		return
	_case = "case %d (generator changes while loading, %s, %s)" % [
		_case_number, terrain_type, "visuals" if with_visuals else "only collisions"
	]
	print(_case)
	_memory_stream = VoxelStreamMemory.new()
	_lod_index = 0 if terrain_type == "fixed" else 1
	var item := _create_item(true, _lod_index)
	_library = VoxelInstanceLibrary.new()
	_library.add_item(ITEM_ID, item)
	await _create_terrain(terrain_type, 16, with_visuals)
	var expected := _get_positions(ITEM_ID)
	_check(expected.size() > AREAS.size() * 2, "there are enough instances")

	_viewer.position.x = 100000.0
	await _settle()
	_check(_get_positions(ITEM_ID).is_empty(), "blocks unload")
	# It does not take the results of loading tasks until it processes again
	_instancer.set_process_internal(false)
	_viewer.position.x = 0.0
	await _settle()
	_check(_get_positions(ITEM_ID).is_empty(), "the item is still loading")
	item.generator.density = DENSITY * 2.0
	item.generator.density = DENSITY
	_instancer.set_process_internal(true)
	await _settle()
	_check_same(ITEM_ID, expected, "after the change")

	await _remove_terrain()


func _remove_terrain() -> void:
	if _memory_stream == null:
		(_terrain.stream as VoxelStreamSQLite).database_path = ""
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


func _test_new_item(change: Change, with_scenes: bool) -> void:
	var expected := _get_positions(ITEM_ID)
	var has_generator := change == Change.ADD_WITH_GENERATOR or change == Change.ADD_BEFORE_GENERATOR
	if not has_generator:
		var saved_blocks: Array[Vector2i] = []
		for area in AREAS:
			saved_blocks.append(_get_data_block(Vector3(area.x, 0, area.y), _lod_index))
		expected = _get_positions_in_blocks(ITEM_ID, saved_blocks, _lod_index)
	var expected_other := _get_positions(OTHER_ITEM_ID)
	_check(expected.size() > AREAS.size() * 2, "there are enough instances")

	var item := _create_item(with_scenes, _lod_index)
	if not has_generator:
		item.generator = null
	if change == Change.REPLACE_WITHOUT_GENERATOR:
		_library.set("item_%d" % ITEM_ID, item)
	else:
		_library.remove_item(ITEM_ID)
		await _reload_blocks()
		_check(_get_positions(ITEM_ID).is_empty(), "the item has no instances when it is not in the library")
		_check_same(OTHER_ITEM_ID, expected_other, "without the item")
		# Saved while the item is not in the library
		_erase(expected_other, _remove_one_per_area(OTHER_ITEM_ID))
		await _save()
		if change == Change.ADD_BEFORE_GENERATOR:
			var generator := item.generator
			item.generator = null
			_library.add_item(ITEM_ID, item)
			item.generator = generator
		else:
			_library.add_item(ITEM_ID, item)
	# Saved while the instances of the item are loading
	_erase(expected_other, _remove_one_per_area(OTHER_ITEM_ID))
	await _save()
	_check_same(ITEM_ID, expected, "after the change")
	_check_same(OTHER_ITEM_ID, expected_other, "after the change")

	_erase(expected_other, _remove_one_per_area(OTHER_ITEM_ID))
	await _reload_blocks()
	_check_same(ITEM_ID, expected, "after an edit of the other item")
	_check_same(OTHER_ITEM_ID, expected_other, "after an edit of the other item")
	_erase(expected, _remove_one_per_area(ITEM_ID))
	await _reload_blocks()
	_check_same(ITEM_ID, expected, "after an edit of the item")
	_check_same(OTHER_ITEM_ID, expected_other, "after an edit of the item")


func _test_lod_change(item: VoxelInstanceLibraryItem, terrain_type: String) -> void:
	# Fixed LOD terrains have no instances there
	var is_shown_at_new_lod := terrain_type != "fixed"
	var new_lod_index := 1 - _lod_index
	# Not saved yet when the LOD changes
	_remove_one_per_area(ITEM_ID)
	var expected := _get_positions(ITEM_ID)
	var expected_other := _get_positions(OTHER_ITEM_ID)
	_check(expected.size() > AREAS.size() * 2, "there are enough instances")

	item.lod_index = new_lod_index
	await _settle()
	_check(_get_positions(ITEM_ID).is_empty() != is_shown_at_new_lod, "there are only instances if the LOD is shown")
	# Only blocks with edits are saved. In others, the borders to another LOD can have more instances until they reload.
	var saved_blocks: Array[Vector2i] = []
	if is_shown_at_new_lod:
		for position in _remove_one_per_area(ITEM_ID):
			saved_blocks.append(_get_data_block(position, new_lod_index))
	var expected_at_new_lod := _get_positions_in_blocks(ITEM_ID, saved_blocks, new_lod_index)
	# Saves blocks at the previous LOD without the item
	_erase(expected_other, _remove_one_per_area(OTHER_ITEM_ID))
	await _save()
	_erase(expected_other, _remove_one_per_area(OTHER_ITEM_ID))
	await _reload_blocks()
	_check_same(ITEM_ID, expected_at_new_lod, "at the new LOD", saved_blocks, new_lod_index)
	_check_same(OTHER_ITEM_ID, expected_other, "at the new LOD")

	item.lod_index = _lod_index
	# Saved while the instances of the item are loading
	_erase(expected_other, _remove_one_per_area(OTHER_ITEM_ID))
	await _save()
	_check_same(ITEM_ID, expected, "back at the first LOD")
	_check_same(OTHER_ITEM_ID, expected_other, "back at the first LOD")
	_erase(expected, _remove_one_per_area(ITEM_ID))
	await _reload_blocks()
	_check_same(ITEM_ID, expected, "back at the first LOD, after loading")
	_check_same(OTHER_ITEM_ID, expected_other, "back at the first LOD, after loading")

	item.lod_index = new_lod_index
	await _settle()
	_check_same(ITEM_ID, expected_at_new_lod, "at the new LOD again", saved_blocks, new_lod_index)
	# Before anything loads
	item.lod_index = _lod_index
	item.lod_index = new_lod_index
	item.lod_index = _lod_index
	await _settle()
	_check_same(ITEM_ID, expected, "after several changes at once")


## Removes an instance of the item in the data block of each area, and returns their positions
func _remove_one_per_area(item_id: int) -> Array[Vector3]:
	var removed: Array[Vector3] = []
	var positions := _get_positions(item_id)
	for area in AREAS:
		for position in positions:
			if _get_data_block(position, _lod_index) == _get_data_block(Vector3(area.x, 0, area.y), _lod_index):
				_instancer.remove_instances_in_sphere(position, TOLERANCE)
				removed.append(position)
				break
	_check(removed.size() == AREAS.size(), "there is an instance to remove in each area")
	return removed


func _erase(positions: Array[Vector3], removed: Array[Vector3]) -> void:
	for position in removed:
		for i in positions.size():
			if positions[i].distance_to(position) < TOLERANCE:
				positions.remove_at(i)
				break


## Without the height, which is the same for all instances of an item
func _get_data_block(position: Vector3, lod_index: int) -> Vector2i:
	return Vector2i((Vector2(position.x, position.z) / float(16 << lod_index)).floor())


func _get_positions_in_blocks(item_id: int, blocks: Array[Vector2i], lod_index: int) -> Array[Vector3]:
	return _get_positions(item_id).filter(func(p: Vector3) -> bool: return _get_data_block(p, lod_index) in blocks)


## If blocks are given, others are not checked
func _check_same(
	item_id: int, expected: Array[Vector3], when: String, blocks: Array[Vector2i] = [], lod_index := 0
) -> void:
	var positions := _get_positions(item_id)
	if not blocks.is_empty():
		positions = _get_positions_in_blocks(item_id, blocks, lod_index)
	var missing := expected.duplicate()
	_erase(missing, positions)
	_check(
		positions.size() == expected.size() and missing.is_empty(),
		"item %d has %d instances instead of %d, %d are missing, %s"
		% [item_id, positions.size(), expected.size(), missing.size(), when]
	)


func _create_item(is_scene: bool, lod_index: int) -> VoxelInstanceLibraryItem:
	var item: VoxelInstanceLibraryItem
	if is_scene:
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
	item.generator.density = DENSITY
	# Not on the sides of the terrain
	item.generator.max_slope_degrees = 45.0
	return item


func _create_terrain(terrain_type: String, mesh_block_size: int, with_visuals := true) -> void:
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
		terrain.lod_count = 2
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
	DirAccess.remove_absolute(_database_path)
	if _memory_stream == null:
		_terrain.stream = VoxelStreamSQLite.new()
		_terrain.stream.database_path = _database_path
	else:
		_terrain.stream = _memory_stream
	_terrain.mesher = VoxelMesherTransvoxel.new()
	_terrain.generate_collisions = not with_visuals

	_instancer = VoxelInstancer.new()
	_instancer.library = _library
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	_viewer.requires_visuals = with_visuals
	_viewer.requires_collisions = not with_visuals
	_viewer.position = Vector3(0, GROUND_HEIGHT, 0)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _settle()


func _save() -> void:
	var tracker := _terrain.save_modified_blocks()
	await _settle()
	_check(tracker.is_complete() and not tracker.has_failed(), "saving completes")


func _reload_blocks() -> void:
	_viewer.position.x = 100000.0
	await _settle()
	_check(_instancer.get_child_count() == 0, "blocks unload")
	# Next blocks load from the stream and not from a cache
	if _memory_stream != null:
		_terrain.stream = null
		_terrain.stream = _memory_stream
	else:
		var stream: VoxelStreamSQLite = _terrain.stream
		stream.flush()
		stream.database_path = ""
		stream = VoxelStreamSQLite.new()
		stream.database_path = _database_path
		_terrain.stream = stream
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


func _get_positions(item_id: int) -> Array[Vector3]:
	var item := _library.get_item(item_id)
	var positions: Array[Vector3] = []
	if item == null:
		return positions
	for child in _instancer.get_children():
		if child is Node3D and not child.is_queued_for_deletion():
			if child is PhysicsBody3D == item is VoxelInstanceLibraryMultiMeshItem:
				positions.append(child.position)
	return positions
