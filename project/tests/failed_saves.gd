extends SceneTree
## Test of saves that fail (fork addition, see FORK.md): instances that could not be saved are still there when their
## block loads again but don't go to another stream, VoxelSaveCompletionTracker.has_failed reports failures until the
## blocks are saved, the next call saves them again, and script streams still work. Tested with VoxelTerrain and
## VoxelLodTerrain. Errors about blocks that can't be saved are expected. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/failed_saves.gd

const AIR := 0
const STONE := 1
const GROUND_HEIGHT := 8
const PROP_GROUP := "test_props"
const OTHER_PROP_GROUP := "test_other_props"
const DATABASE_PATH := "user://failed_saves_test.sqlite"
const OTHER_DATABASE_PATH := "user://failed_saves_test_other.sqlite"
const NEARBY := Vector3(8, 8, 8)
const FAR_AWAY := Vector3(10000, 0, 0)
const TIMEOUT_FRAMES := 1500
const TOTAL_TIMEOUT_FRAMES := 20000
## More than the terrain needs to go through all its steps (loading, meshing, spawning...) when no task is slow
const SETTLE_FRAMES := 30

var _failed := false
var _frames := 0
var _terrain: VoxelNode
var _viewer: VoxelViewer


## Has a method named like one of the native class, which must keep compiling
class ScriptStream extends VoxelStreamScript:
	var mutex := Mutex.new()
	var blocks := {}

	func _load_voxel_block(out_buffer: VoxelBuffer, position: Vector3i, _lod: int) -> int:
		mutex.lock()
		var saved: VoxelBuffer = blocks.get(position)
		mutex.unlock()
		if saved == null:
			return RESULT_BLOCK_NOT_FOUND
		out_buffer.copy_channel_from(saved, VoxelBuffer.CHANNEL_TYPE)
		return RESULT_BLOCK_FOUND

	func _save_voxel_block(buffer: VoxelBuffer, position: Vector3i, _lod: int) -> void:
		mutex.lock()
		blocks[position] = buffer
		mutex.unlock()

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	@warning_ignore("native_method_override")
	func flush() -> void:
		pass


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
	Engine.max_fps = 60
	var finished := 0
	var tests: Array[Callable] = [
		_test_instances.bind(false),
		_test_instances.bind(true),
		_test_instances_saved_again.bind(false),
		_test_instances_saved_again.bind(true),
		_test_item_loading_after_failed_save.bind(false),
		_test_item_loading_after_failed_save.bind(true),
		_test_voxels.bind(false),
		_test_voxels.bind(true),
		_test_script_stream,
		_test_no_stream,
	]
	for test in tests:
		if await test.call():
			finished += 1
	_check(finished == tests.size(), "all tests ran to their end")
	print("Failed saves test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


## Returns false on timeout
func _wait_until(condition: Callable, what: String) -> bool:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return true
		await process_frame
	_check(false, "timed out waiting until " + what)
	return false


func _create_generator() -> VoxelGenerator:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = STONE
	generator.height = GROUND_HEIGHT
	return generator


## A terrain of flat ground, of a single block or the smallest one that has two LODs
func _create_terrain(stream: VoxelStream, with_lods := false) -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var bounds := AABB(Vector3(), Vector3(16, 16, 16))
	if with_lods:
		var terrain := VoxelLodTerrain.new()
		# Blocks of the last LOD don't unload
		terrain.lod_count = 2
		terrain.view_distance = 32
		terrain.generate_collisions = false
		terrain.voxel_bounds = bounds
		_terrain = terrain
	else:
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 32
		terrain.generate_collisions = false
		terrain.bounds = bounds
		_terrain = terrain
	_terrain.mesher = mesher
	_terrain.generator = _create_generator()
	_terrain.stream = stream
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 32
	_viewer.position = NEARBY


func _free_terrain() -> void:
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


func _is_loaded() -> bool:
	if _terrain is VoxelLodTerrain:
		# 0 is not loaded, 1 is loading
		return _terrain.debug_get_data_block_info(Vector3i(), 0).loading_state == 2
	return _terrain.has_data_block(Vector3i())


func _unload() -> void:
	_viewer.position = FAR_AWAY
	await _wait_until(func() -> bool: return not _is_loaded(), "the block is unloaded")


func _load() -> void:
	_viewer.position = NEARBY
	await _wait_until(_is_loaded, "the block is loaded")


func _wait_for_io() -> void:
	await _wait_until(func() -> bool: return VoxelEngine.get_stats().tasks.streaming == 0, "I/O tasks are done")


## Waits until the terrain has nothing left to do, however slow the machine is: threads finish their tasks before each
## frame, so what remains only takes frames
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


## Returns true if a block could not be written
func _save() -> bool:
	var tracker := _terrain.save_modified_blocks()
	await _wait_until(tracker.is_complete, "blocks are saved")
	return tracker.has_failed()


## Same as `_save`, but no frame is processed meanwhile, so the terrain does not know the result yet
func _save_in_this_frame() -> bool:
	var tracker := _terrain.save_modified_blocks()
	for i in 10000:
		if tracker.is_complete():
			return tracker.has_failed()
		OS.delay_msec(1)
	_check(false, "timed out saving blocks in one frame")
	return true


func _create_database_stream(path: String) -> VoxelStreamSQLite:
	var stream := VoxelStreamSQLite.new()
	stream.database_path = path
	return stream


## They can still be open for a moment after the previous test
func _remove_databases() -> void:
	for path: String in [DATABASE_PATH, OTHER_DATABASE_PATH]:
		await _wait_until(
			func() -> bool: return not FileAccess.file_exists(path) or DirAccess.remove_absolute(path) == OK,
			"the previous database is removed"
		)


func _get_props() -> Array[Node]:
	return get_nodes_in_group(PROP_GROUP).filter(func(n: Node) -> bool: return not n.is_queued_for_deletion())


func _create_prop_item(group: String) -> VoxelInstanceLibrarySceneItem:
	var prop := Node3D.new()
	prop.add_to_group(group, true)
	var scene := PackedScene.new()
	scene.pack(prop)
	prop.free()
	var prop_generator := VoxelInstanceGenerator.new()
	prop_generator.density = 0.2
	var item := VoxelInstanceLibrarySceneItem.new()
	item.scene = scene
	item.generator = prop_generator
	item.persistent = true
	return item


## Always from the same block, so its saves follow each other
func _get_first_prop() -> Node3D:
	for prop: Node3D in _get_props():
		if AABB(Vector3.ONE, Vector3.ONE * 14).has_point(prop.global_position):
			return prop
	_check(false, "there is a prop to remove")
	return null


func _remove_prop() -> void:
	_get_first_prop().queue_free()
	await process_frame


func _check_prop_count(expected: int, what: String) -> void:
	await _settle()
	var count := _get_props().size()
	_check(count == expected, "there are %d props instead of %d (%s)" % [count, expected, what])


func _count_generated_props() -> int:
	await _settle()
	return _get_props().size()


func _reload_props(expected: int, what: String) -> void:
	await _unload()
	await _check_prop_count(0, "unloaded, " + what)
	await _load()
	await _check_prop_count(expected, what)


## Returns true if it ran to the end (a script error stops it)
func _test_instances(with_lods: bool) -> bool:
	await _remove_databases()
	var library := VoxelInstanceLibrary.new()
	library.add_item(1, _create_prop_item(PROP_GROUP))
	var instancer := VoxelInstancer.new()
	instancer.library = library

	# Every save fails because there is no database to write to
	var stream := VoxelStreamSQLite.new()
	_create_terrain(stream, with_lods)
	_terrain.add_child(instancer)
	root.add_child(_terrain)
	root.add_child(_viewer)
	var generated_count := await _count_generated_props()
	var count := generated_count
	_check(count > 8, "enough props to remove some")

	await _remove_prop()
	count -= 1
	await _unload()
	await _wait_for_io()
	await _load()
	await _check_prop_count(count, "failed save when unloading")
	_check(await _save(), "a save with nothing new reports the instances that are still not saved")

	await _remove_prop()
	count -= 1
	_check(await _save(), "the tracker reports instances that were not saved")
	await _reload_props(count, "failed save before unloading")

	# The save of the first change is pending when the block has another change to save
	await _remove_prop()
	_terrain.save_modified_blocks()
	_get_first_prop().free()
	count -= 2
	await _unload()
	await _wait_for_io()
	await _load()
	await _check_prop_count(count, "two failed saves")

	# Copies of what could not be saved don't go to another stream
	stream = VoxelStreamSQLite.new()
	_terrain.stream = stream
	await _check_prop_count(generated_count, "other stream")
	count = generated_count

	stream.database_path = DATABASE_PATH
	await _remove_prop()
	count -= 1
	_check(not await _save(), "the tracker reports success")
	_check(stream.try_flush(), "the flush reports success")
	await _reload_props(count, "saved")

	# The terrain is told in the same frame that an older save worked, and that a newer one failed
	await _remove_prop()
	count -= 1
	_check(not _save_in_this_frame(), "the older save works")
	var saved_count := count
	stream.database_path = ""
	_get_first_prop().free()
	count -= 1
	_check(_save_in_this_frame(), "the newer save fails")
	await _reload_props(count, "older save done, newer one failed")

	# From the database only
	_terrain.stream = _create_database_stream(DATABASE_PATH)
	await _check_prop_count(saved_count, "read from the database")

	# Changes that nobody asked to save don't go to another stream either
	await _remove_prop()
	_terrain.stream = _create_database_stream(OTHER_DATABASE_PATH)
	await _check_prop_count(generated_count, "other database")
	await _wait_for_io()
	_check(not await _save(), "nothing failed with the other database")
	stream = _create_database_stream(OTHER_DATABASE_PATH)
	_terrain.stream = stream
	await _check_prop_count(generated_count, "nothing was written to the other database")

	# The terrain restarts before it is told that instances are saved. It must not keep its copy of them forever: they
	# would still be there after the path changes.
	await _remove_prop()
	count = generated_count - 1
	_check(not _save_in_this_frame(), "the save before the restart works")
	_terrain.generator = _create_generator()
	await _check_prop_count(count, "restarted")
	await _wait_for_io()
	stream.database_path = ""
	await _reload_props(generated_count, "no copy is left after the restart")

	await _free_terrain()
	return true


## Instances that could not be saved are saved by the next call, without another change
func _test_instances_saved_again(with_lods: bool) -> bool:
	await _remove_databases()
	var library := VoxelInstanceLibrary.new()
	library.add_item(1, _create_prop_item(PROP_GROUP))
	var instancer := VoxelInstancer.new()
	instancer.library = library
	# Saves fail as long as there is no database
	var stream := VoxelStreamSQLite.new()
	_create_terrain(stream, with_lods)
	_terrain.add_child(instancer)
	root.add_child(_terrain)
	root.add_child(_viewer)
	var generated_count := await _count_generated_props()
	var count := generated_count
	_check(count > 8, "enough props to remove some")

	for unload: bool in [false, true]:
		for change_again: bool in [false, true]:
			var what := "saved again, unloaded: %s, changed again: %s" % [unload, change_again]
			await _remove_prop()
			count -= 1
			if unload:
				await _unload()
				await _wait_for_io()
			_check(await _save(), "the first save fails, " + what)
			if change_again:
				await _load()
				await _check_prop_count(count, "copy, " + what)
				await _remove_prop()
				count -= 1

			stream.database_path = DATABASE_PATH
			var tracker := _terrain.save_modified_blocks()
			# The other one is the flush
			_check(tracker.get_total_tasks() == 2, "the block is saved once, " + what)
			await _wait_until(tracker.is_complete, "blocks are saved")
			_check(not tracker.has_failed(), "the second save works, " + what)
			_check(not await _save(), "no failure is left, " + what)
			await _wait_for_io()

			# If there was still a copy, it would be used instead of generating instances
			stream.database_path = ""
			await _reload_props(generated_count, "no copy is left, " + what)
			stream.database_path = DATABASE_PATH
			await _reload_props(count, "read from the database, " + what)
			stream.database_path = ""

	await _free_terrain()
	return true


## A block could not be saved, and is saved again while one of its items is still loading. What was not saved of that item
## must be in the new save.
func _test_item_loading_after_failed_save(with_lods: bool) -> bool:
	await _remove_databases()
	const OTHER_ITEM_ID := 2
	var library := VoxelInstanceLibrary.new()
	library.add_item(1, _create_prop_item(PROP_GROUP))
	library.add_item(OTHER_ITEM_ID, _create_prop_item(OTHER_PROP_GROUP))
	var instancer := VoxelInstancer.new()
	instancer.library = library
	# Saves fail as long as there is no database
	var stream := VoxelStreamSQLite.new()
	_create_terrain(stream, with_lods)
	_terrain.add_child(instancer)
	root.add_child(_terrain)
	root.add_child(_viewer)
	var count := await _count_generated_props()
	var other_count: int = instancer.debug_get_instance_counts()[OTHER_ITEM_ID]
	_check(count > 8 and other_count > 8, "enough props of both items")

	for prop in get_nodes_in_group(OTHER_PROP_GROUP):
		if AABB(Vector3.ONE, Vector3.ONE * 14).has_point(prop.global_position):
			prop.queue_free()
			other_count -= 1
			break
	await _settle()
	_check(instancer.debug_get_instance_counts()[OTHER_ITEM_ID] == other_count, "a prop of the other item is removed")
	await _unload()
	await _settle()

	instancer.set_process_internal(false)
	await _load()
	await _settle()
	instancer._debug_hold_loading_results(OTHER_ITEM_ID)
	instancer.set_process_internal(true)
	await _check_prop_count(count, "the other item is loading")
	_check(instancer.debug_get_instance_counts().get(OTHER_ITEM_ID, 0) == 0, "the other item is still loading")
	await _remove_prop()
	count -= 1
	stream.database_path = DATABASE_PATH
	_check(not await _save(), "saving works with a database")
	_check(stream.try_flush(), "the flush works")

	# Like quitting: only what is in the database is left
	_terrain.stream = _create_database_stream(DATABASE_PATH)
	await _check_prop_count(count, "read from the database")
	var loaded_count: int = instancer.debug_get_instance_counts().get(OTHER_ITEM_ID, 0)
	_check(loaded_count == other_count, "%d props of the other item instead of %d" % [loaded_count, other_count])

	await _free_terrain()
	return true


## Calling `save_modified_blocks` again saves blocks that failed
func _test_voxels(with_lods: bool) -> bool:
	await _remove_databases()
	var stream := VoxelStreamSQLite.new()
	_create_terrain(stream, with_lods)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _load()
	var edited_position := Vector3i(1, 2, 3)
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	_check(not await _save(), "there is nothing to save")

	tool.set_voxel(edited_position, AIR)
	_check(await _save(), "the tracker reports voxels that were not saved")
	_check(await _save(), "a second save reports them too")
	stream.database_path = DATABASE_PATH
	_check(not await _save(), "they are saved when saving works again")
	_check(not await _save(), "no failure is left")

	_terrain.stream = _create_database_stream(DATABASE_PATH)
	await _load()
	_check(tool.get_voxel(edited_position) == AIR, "voxels are read from the database")

	# Saves done when unloading are not tracked
	_terrain.stream.database_path = ""
	tool.set_voxel(edited_position, STONE)
	await _unload()
	await _wait_for_io()
	_check(await _save(), "a save reports voxels that failed to save when unloading")

	# The terrain is told in the same frame that an older save worked, and that a newer one failed
	await _load()
	var newer_edited_position := Vector3i(4, 5, 6)
	_terrain.stream.database_path = DATABASE_PATH
	tool.set_voxel(edited_position, AIR)
	_check(not _save_in_this_frame(), "the older save of voxels works")
	_terrain.stream.database_path = ""
	tool.set_voxel(newer_edited_position, AIR)
	_check(_save_in_this_frame(), "the newer save of voxels fails")
	await _unload()
	await _wait_for_io()
	await _load()
	_check(tool.get_voxel(edited_position) == AIR, "the older edit is still there")
	_check(tool.get_voxel(newer_edited_position) == AIR, "the edit that failed to save is still there")
	await _free_terrain()
	return true


func _test_script_stream() -> bool:
	var stream := ScriptStream.new()
	_create_terrain(stream)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _load()
	var edited_position := Vector3i(1, 2, 3)
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.set_voxel(edited_position, AIR)
	_check(not await _save(), "a script stream saves without failure")
	_check(stream.blocks.has(Vector3i()), "the script stream got the block")
	_check(stream.try_flush(), "a script stream has nothing to flush")
	stream.flush()
	await _unload()
	await _wait_for_io()
	await _load()
	_check(tool.get_voxel(edited_position) == AIR, "the script stream gave the block back")
	await _free_terrain()
	return true


func _test_no_stream() -> bool:
	_create_terrain(null)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _load()
	_check(await _save(), "nothing can be saved without a stream")
	await _free_terrain()
	return true
