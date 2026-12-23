extends SceneTree
## Test of saves that fail (fork addition, see FORK.md): instances that could not be saved are still there when their
## block loads again, VoxelSaveCompletionTracker.has_failed reports it, and script streams still work. Errors about
## blocks that can't be saved are expected. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/failed_saves.gd

const AIR := 0
const STONE := 1
const GROUND_HEIGHT := 8
const PROP_GROUP := "test_props"
const DATABASE_PATH := "user://failed_saves_test.sqlite"
const NEARBY := Vector3(8, 8, 8)
const FAR_AWAY := Vector3(10000, 0, 0)
const TIMEOUT_FRAMES := 1500
const TOTAL_TIMEOUT_FRAMES := 20000

var _failed := false
var _frames := 0
var _terrain: VoxelTerrain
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
	for test: Callable in [_test_instances, _test_script_stream, _test_no_stream]:
		if await test.call():
			finished += 1
	_check(finished == 3, "all tests ran to their end")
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


## A terrain of a single block of flat ground
func _create_terrain(stream: VoxelStream) -> void:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = STONE
	generator.height = GROUND_HEIGHT
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	_terrain = VoxelTerrain.new()
	_terrain.mesher = mesher
	_terrain.generator = generator
	_terrain.stream = stream
	_terrain.max_view_distance = 32
	_terrain.generate_collisions = false
	_terrain.bounds = AABB(Vector3(), Vector3(16, 16, 16))
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 32
	_viewer.position = NEARBY


func _free_terrain() -> void:
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


func _unload() -> void:
	_viewer.position = FAR_AWAY
	await _wait_until(func() -> bool: return not _terrain.has_data_block(Vector3i()), "the block is unloaded")


func _load() -> void:
	_viewer.position = NEARBY
	await _wait_until(func() -> bool: return _terrain.has_data_block(Vector3i()), "the block is loaded")


func _wait_for_io() -> void:
	await _wait_until(func() -> bool: return VoxelEngine.get_stats().tasks.streaming == 0, "I/O tasks are done")


## Returns true if a block could not be written
func _save() -> bool:
	var tracker := _terrain.save_modified_blocks()
	await _wait_until(tracker.is_complete, "blocks are saved")
	return tracker.has_failed()


func _get_props() -> Array[Node]:
	return get_nodes_in_group(PROP_GROUP).filter(func(n: Node) -> bool: return not n.is_queued_for_deletion())


func _remove_prop() -> void:
	_get_props()[0].queue_free()
	await process_frame


func _check_prop_count(expected: int, what: String) -> void:
	await _wait_until(func() -> bool: return _get_props().size() == expected, "there are %d props (%s)" % [expected, what])


func _reload_props(expected: int, what: String) -> void:
	await _unload()
	await _check_prop_count(0, "unloaded, " + what)
	await _load()
	await _check_prop_count(expected, what)


## Returns true if it ran to the end (a script error stops it)
func _test_instances() -> bool:
	var prop := Node3D.new()
	prop.add_to_group(PROP_GROUP, true)
	var scene := PackedScene.new()
	scene.pack(prop)
	prop.free()
	var prop_generator := VoxelInstanceGenerator.new()
	prop_generator.density = 0.2
	var item := VoxelInstanceLibrarySceneItem.new()
	item.scene = scene
	item.generator = prop_generator
	item.persistent = true
	var library := VoxelInstanceLibrary.new()
	library.add_item(1, item)
	var instancer := VoxelInstancer.new()
	instancer.library = library

	# Every save fails because there is no database to write to
	var stream := VoxelStreamSQLite.new()
	_create_terrain(stream)
	_terrain.add_child(instancer)
	root.add_child(_terrain)
	root.add_child(_viewer)
	if not await _wait_until(func() -> bool: return _get_props().size() > 0, "props are generated"):
		return false
	var generated_count := _get_props().size()
	var count := generated_count
	_check(count > 8, "enough props to remove some")

	await _remove_prop()
	count -= 1
	await _unload()
	await _wait_for_io()
	await _load()
	await _check_prop_count(count, "failed save when unloading")

	await _remove_prop()
	count -= 1
	_check(await _save(), "the tracker reports instances that were not saved")
	await _reload_props(count, "failed save before unloading")

	# The save of the first change is pending when the block has another change to save
	await _remove_prop()
	_terrain.save_modified_blocks()
	_get_props()[0].free()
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

	if FileAccess.file_exists(DATABASE_PATH):
		DirAccess.remove_absolute(DATABASE_PATH)
	stream.database_path = DATABASE_PATH
	await _remove_prop()
	count -= 1
	_check(not await _save(), "the tracker reports success")
	_check(stream.try_flush(), "the flush reports success")
	await _reload_props(count, "saved")

	# From the database only
	var stream2 := VoxelStreamSQLite.new()
	stream2.database_path = DATABASE_PATH
	_terrain.stream = stream2
	await _check_prop_count(count, "read from the database")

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
