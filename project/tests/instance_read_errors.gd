extends SceneTree
## Test of saved instances of a VoxelInstancer that can not be read or written for some time, or are damaged (fork
## addition, see FORK.md). The saved ones must not be lost, and neither must edits made meanwhile. Errors about the
## database are expected. Exits with 1 if anything is wrong. `-- N` only runs case N.
##   godot --headless --path project -s res://tests/instance_read_errors.gd

enum Kind {
	## No instance can be read
	READ_BLOCKS,
	## The same, and the blocks unload before reading works again
	READ_BLOCKS_AND_UNLOAD,
	## Instances of an item can not be read, those of another one were loaded before
	READ_ITEM,
	## What is in the database can not be decoded
	DAMAGED,
	## Instances were read, but can not be saved
	SAVE,
	## The same, and the blocks unload before saving works again
	SAVE_AND_UNLOAD,
	## No instance can be read when the terrain gets another stream, and when it is freed
	CHANGE_STREAM,
	## Nothing fails, but instances are removed before they are there
	REMOVE_WHILE_LOADING,
}

const ITEM_ID := 1
const OTHER_ITEM_ID := 2
const DENSITY := 0.03
const HALF_SIDE := 64
const GROUND_HEIGHT := 8.5
## In different data blocks at LOD 0 and 1. Instances are edited in these blocks, others are never saved.
const AREAS: Array[Vector2] = [Vector2(8, 8), Vector2(56, 24), Vector2(-24, -40), Vector2(24, -56)]
## Saved positions are slightly rounded
const TOLERANCE := 0.02
## More than what is remembered for a block that is loading
const MANY_REMOVALS := 1500
const MAX_FPS := 120
## Longer than the time between two attempts to read
const TIMEOUT_FRAMES := 60 * MAX_FPS
## More than the terrain needs to go through all its steps (loading, meshing, spawning...) when no task is slow
const SETTLE_FRAMES := 10
## End of the data of each block, in the byte order of the file
const TRAILING_MAGIC: Array[int] = [0x0d, 0xf0, 0x0d, 0x90]


## Errors can come from any thread. Script errors would otherwise only stop the running function.
class ErrorLogger extends Logger:
	var _mutex := Mutex.new()
	var _script_error_count := 0
	var _unread_messages: Array[String] = []

	func _log_error(_function: String, _file: String, _line: int, code: String, rationale: String, _editor: bool,
			type: int, _backtraces: Array[ScriptBacktrace]) -> void:
		var message := code + rationale
		_mutex.lock()
		if type == ERROR_TYPE_SCRIPT:
			_script_error_count += 1
		elif message.contains("Could not read saved instances at block"):
			_unread_messages.append(message)
		_mutex.unlock()

	func get_script_error_count() -> int:
		_mutex.lock()
		var count := _script_error_count
		_mutex.unlock()
		return count

	## Returns messages about blocks that could not be read, and forgets them
	func take_unread_messages() -> Array[String]:
		_mutex.lock()
		var messages := _unread_messages.duplicate()
		_unread_messages.clear()
		_mutex.unlock()
		return messages


var _errors := ErrorLogger.new()
var _failed := false
var _case_number := 0
var _finished_count := 0
var _case := ""
## Own folder, so that tests which run at the same time do not share the file
var _directory: DirAccess
var _database_path := ""
var _terrain: VoxelNode
var _viewer: VoxelViewer
var _instancer: VoxelInstancer
var _library: VoxelInstanceLibrary


func _initialize() -> void:
	OS.add_logger(_errors)
	_directory = DirAccess.create_temp("instance_read_errors")
	_database_path = _directory.get_current_dir().path_join("instances.sqlite")
	_run.call_deferred()


func _process(_delta: float) -> bool:
	if _errors.get_script_error_count() > 0:
		printerr("FAILED: there were script errors")
		quit(1)
		return true
	return false


func _run() -> void:
	Engine.max_fps = MAX_FPS
	var only := OS.get_cmdline_user_args()
	var expected_count := 0
	for kind: Kind in Kind.values():
		for terrain_type: String in ["fixed", "octree", "clipbox"]:
			for mesh_block_size: int in [16, 32]:
				_case_number += 1
				if not only.is_empty() and only[0] != str(_case_number):
					continue
				expected_count += 1
				_case = "case %d (%s, %s, mesh blocks of %d)" % [
					_case_number, Kind.find_key(kind), terrain_type, mesh_block_size
				]
				print(_case)
				await _test(kind, terrain_type, mesh_block_size)
	_check(_finished_count == expected_count and expected_count > 0, "all cases ran to their end")
	print("Instance read errors test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", _case, ": ", what)


func _test(kind: Kind, terrain_type: String, mesh_block_size: int) -> void:
	var lod_index := 0 if terrain_type == "fixed" else 1
	# The items have different kinds, to tell their instances apart
	_library = VoxelInstanceLibrary.new()
	_library.add_item(ITEM_ID, _create_item(true, lod_index))
	_library.add_item(OTHER_ITEM_ID, _create_item(false, lod_index))
	_library.get_item(OTHER_ITEM_ID).generator.offset_along_normal = 1.0
	await _create_terrain(terrain_type, mesh_block_size)
	var expected := {}
	for id: int in [ITEM_ID, OTHER_ITEM_ID]:
		expected[id] = _get_positions(id)
		_remove_one_per_area(id, expected[id], lod_index)
	_check(await _save(), "the first save works")
	await _reload_blocks()
	_check_all_same(expected, "before the errors")
	_errors.take_unread_messages()

	match kind:
		Kind.READ_BLOCKS, Kind.READ_BLOCKS_AND_UNLOAD:
			await _test_read_blocks(expected, lod_index, kind == Kind.READ_BLOCKS_AND_UNLOAD)
		Kind.READ_ITEM:
			await _test_read_item(expected, lod_index)
		Kind.DAMAGED:
			await _test_damaged(lod_index)
		Kind.SAVE, Kind.SAVE_AND_UNLOAD:
			await _test_save(expected, lod_index, kind == Kind.SAVE_AND_UNLOAD)
		Kind.CHANGE_STREAM:
			await _test_change_stream(expected, lod_index)
		Kind.REMOVE_WHILE_LOADING:
			await _test_remove_while_loading(expected, lod_index)

	(_terrain.stream as VoxelStreamSQLite).database_path = ""
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame
	_finished_count += 1


func _test_read_blocks(expected: Dictionary, lod_index: int, with_unload: bool) -> void:
	# Voxels stay loaded, instances load again
	_instancer.library = null
	_break_stream()
	_instancer.library = _library
	# Instances that are not there yet must not appear later. Here, it is not known yet that they can not be read.
	for id: int in expected:
		_remove_one_per_area(id, expected[id], lod_index)
	await _settle()
	_check_unread_messages()

	for id: int in expected:
		_remove_one_per_area(id, expected[id], lod_index)
	# Nothing is there, so these must not remove anything, also if there are too many to remember
	for i in MANY_REMOVALS:
		_instancer.remove_instances_in_sphere(Vector3(8.0 + i * 0.001, GROUND_HEIGHT + 5.0, 8.0), TOLERANCE)
	await _save()
	if with_unload:
		_viewer.position.x = 100000.0
		await _settle()
		_check(_instancer.get_child_count() == 0, "blocks unload")
	_repair_stream()
	if with_unload:
		_viewer.position.x = 0.0
		await _settle()
	else:
		# Most likely before instances are read
		_check(await _save(), "saving works again")
	await _wait_until_all_same(expected, "once reading works again")
	_check(await _save(), "saving works once instances are there")
	await _reload_blocks()
	_check_all_same(expected, "after loading what was saved")


func _test_remove_while_loading(expected: Dictionary, lod_index: int) -> void:
	# Loading tasks start here, and their results are only used in the next frame
	_instancer.library = null
	_instancer.library = _library
	for id: int in expected:
		_remove_one_per_area(id, expected[id], lod_index)
	await _settle()
	_check(_errors.take_unread_messages().is_empty(), "everything can be read")
	_check_all_same(expected, "after removing instances that were loading")
	# Otherwise the edits are lost when the library changes
	_check(await _save(), "saving works once instances are there")

	# The same if the blocks unload before their instances are there
	_instancer.library = null
	_instancer.library = _library
	for id: int in expected:
		_remove_one_per_area(id, expected[id], lod_index)
	_viewer.position.x = 100000.0
	await _settle()
	_check(_instancer.get_child_count() == 0, "blocks unload")
	_viewer.position.x = 0.0
	await _settle()
	_check_all_same(expected, "after removing instances that were loading in blocks that unloaded")
	_check(await _save(), "saving works once instances are there")
	await _reload_blocks()
	_check_all_same(expected, "after loading what was saved")


func _test_read_item(expected: Dictionary, lod_index: int) -> void:
	var item := _library.get_item(ITEM_ID)
	_library.remove_item(ITEM_ID)
	await _settle()
	_check_same(OTHER_ITEM_ID, expected[OTHER_ITEM_ID], "without the item")
	_break_stream()
	_library.add_item(ITEM_ID, item)
	await _settle()
	_check_unread_messages()

	for id: int in expected:
		_remove_one_per_area(id, expected[id], lod_index)
	_check(not await _save(), "a save fails if the instances to keep can not be read")
	_check_same(OTHER_ITEM_ID, expected[OTHER_ITEM_ID], "while the item can not be read")
	_repair_stream()
	# Nothing new to save. Most likely before instances of the item are read.
	_check(await _save(), "what could not be saved is saved the next time")
	await _wait_until_all_same(expected, "once reading works again")
	_check(await _save(), "saving works once instances are there")
	await _reload_blocks()
	_check_all_same(expected, "after loading what was saved")


func _test_damaged(lod_index: int) -> void:
	_viewer.position.x = 100000.0
	await _settle()
	_close_stream()
	_damage_database()
	_open_stream()
	_viewer.position.x = 0.0
	await _settle()

	# What was saved is lost, so these blocks are like new ones
	var expected := {}
	for id: int in [ITEM_ID, OTHER_ITEM_ID]:
		expected[id] = _get_positions(id)
	_remove_one_per_area(ITEM_ID, expected[ITEM_ID], lod_index)
	_check(await _save(), "damaged blocks can be saved")
	await _reload_blocks()
	_check_all_same(expected, "after saving damaged blocks")


func _test_save(expected: Dictionary, lod_index: int, with_unload: bool) -> void:
	_break_stream()
	for id: int in expected:
		_remove_one_per_area(id, expected[id], lod_index)
	_check(not await _save(), "a save fails without a database")
	if with_unload:
		_viewer.position.x = 100000.0
		await _settle()
		_check(_instancer.get_child_count() == 0, "blocks unload")
	_check(not await _save(), "saving again fails too")
	_repair_stream()
	_check(await _save(), "what could not be saved is saved the next time")
	await _reload_blocks()
	_check_all_same(expected, "after loading what was saved")


func _test_change_stream(expected: Dictionary, lod_index: int) -> void:
	_instancer.library = null
	_break_stream()
	_instancer.library = _library
	await _settle()
	_check_unread_messages()
	for id: int in expected:
		_remove_one_per_area(id, expected[id].duplicate(), lod_index)

	# Nothing is saved there, and edits made with the first stream must not have an effect
	var other_path := _directory.get_current_dir().path_join("other.sqlite")
	DirAccess.remove_absolute(other_path)
	var other_stream := VoxelStreamSQLite.new()
	other_stream.database_path = other_path
	_terrain.stream = other_stream
	await _settle()
	for id: int in expected:
		_check(_get_positions(id).size() == expected[id].size() + AREAS.size(), "item %d is generated" % id)
	_check(await _save(), "saving to another stream works")
	other_stream.database_path = ""

	# The edits are lost, but nothing else
	_open_stream()
	await _settle()
	_check_all_same(expected, "with the first stream again")

	_instancer.library = null
	_break_stream()
	_instancer.library = _library
	await _settle()
	_check_unread_messages()


## Neither reading nor writing works after this, like when another program locks the database. Its folder is missing.
func _break_stream() -> void:
	var stream: VoxelStreamSQLite = _terrain.stream
	_check(stream.try_flush(), "the flush works")
	stream.database_path = _directory.get_current_dir().path_join("missing/instances.sqlite")


func _repair_stream() -> void:
	(_terrain.stream as VoxelStreamSQLite).database_path = _database_path


func _open_stream() -> void:
	var stream := VoxelStreamSQLite.new()
	stream.database_path = _database_path
	_terrain.stream = stream


func _close_stream() -> void:
	var stream: VoxelStreamSQLite = _terrain.stream
	_check(stream.try_flush(), "the flush works")
	stream.database_path = ""


## Only instances are saved in this test, so all blocks in the file have them
func _damage_database() -> void:
	var bytes := FileAccess.get_file_as_bytes(_database_path)
	var damaged_count := 0
	var i := bytes.find(TRAILING_MAGIC[0])
	while i != -1 and i + 4 <= bytes.size():
		if bytes[i + 1] == TRAILING_MAGIC[1] and bytes[i + 2] == TRAILING_MAGIC[2] and bytes[i + 3] == TRAILING_MAGIC[3]:
			bytes[i + 3] = 0
			damaged_count += 1
		i = bytes.find(TRAILING_MAGIC[0], i + 1)
	_check(damaged_count >= AREAS.size(), "blocks are damaged")
	var file := FileAccess.open(_database_path, FileAccess.WRITE)
	_check(file != null, "the database can be damaged")
	file.store_buffer(bytes)
	file.close()


func _check_unread_messages() -> void:
	var messages := _errors.take_unread_messages()
	var unique_messages := {}
	for message in messages:
		unique_messages[message] = true
	_check(messages.size() > 0, "blocks that can not be read are reported")
	_check(messages.size() == unique_messages.size(), "each block that can not be read is reported once")


## Removes an instance of the item in the data block of each area, also from the given positions. The instance does not
## have to be there yet.
func _remove_one_per_area(item_id: int, positions: Array[Vector3], lod_index: int) -> void:
	var removed_count := 0
	for area in AREAS:
		for i in positions.size():
			var position := positions[i]
			if _get_data_block(position, lod_index) == _get_data_block(Vector3(area.x, 0, area.y), lod_index):
				_instancer.remove_instances_in_sphere(position, TOLERANCE)
				positions.remove_at(i)
				removed_count += 1
				break
	_check(removed_count == AREAS.size(), "there is an instance of item %d to remove in each area" % item_id)


## Without the height, which is the same for all instances of an item
func _get_data_block(position: Vector3, lod_index: int) -> Vector2i:
	return Vector2i((Vector2(position.x, position.z) / float(16 << lod_index)).floor())


func _count_missing(expected: Array[Vector3], positions: Array[Vector3]) -> int:
	var missing_count := 0
	for expected_position in expected:
		if not positions.any(func(p: Vector3) -> bool: return p.distance_to(expected_position) < TOLERANCE):
			missing_count += 1
	return missing_count


func _check_same(item_id: int, expected: Array[Vector3], when: String) -> void:
	var positions := _get_positions(item_id)
	var missing_count := _count_missing(expected, positions)
	_check(
		positions.size() == expected.size() and missing_count == 0 and expected.size() > AREAS.size(),
		"item %d has %d instances instead of %d, %d are missing, %s"
		% [item_id, positions.size(), expected.size(), missing_count, when]
	)


func _check_all_same(expected: Dictionary, when: String) -> void:
	for id: int in expected:
		_check_same(id, expected[id], when)


func _wait_until_all_same(expected: Dictionary, when: String) -> void:
	for i in TIMEOUT_FRAMES:
		if expected.keys().all(func(id: int) -> bool: return _get_positions(id).size() == expected[id].size()):
			break
		await process_frame
	await _settle()
	_check_all_same(expected, when)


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


func _create_terrain(terrain_type: String, mesh_block_size: int) -> void:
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
	_open_stream()
	_terrain.mesher = VoxelMesherTransvoxel.new()
	_terrain.generate_collisions = false

	_instancer = VoxelInstancer.new()
	_instancer.library = _library
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	_viewer.position = Vector3(0, GROUND_HEIGHT, 0)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _settle()


## Returns true if everything is saved
func _save() -> bool:
	var tracker := _terrain.save_modified_blocks()
	await _settle()
	_check(tracker.is_complete(), "saving completes")
	return not tracker.has_failed()


func _reload_blocks() -> void:
	_viewer.position.x = 100000.0
	await _settle()
	_check(_instancer.get_child_count() == 0, "blocks unload")
	# Next blocks load from the stream and not from a cache
	_close_stream()
	_open_stream()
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
