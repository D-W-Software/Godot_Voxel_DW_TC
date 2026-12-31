extends SceneTree
## Test of save_modified_blocks() with instances of a block that unloaded before the call (fork addition, see FORK.md):
## the save of the block still waits when the call is made. Once the tracker is complete, another connection to the
## database must find what changed. Tested with VoxelTerrain and VoxelLodTerrain. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/save_unloaded_instances.gd

const STONE := 1
const GROUND_HEIGHT := 8
const PROP_GROUP := "test_props"
const DATABASE_PATH := "user://save_unloaded_instances_test.sqlite"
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
var _blocking_stream: BlockingStream


## Loads and saves of all streams run one after another, so none can run while this one waits
class BlockingStream extends VoxelStreamScript:
	var is_waiting := false
	var _mutex := Mutex.new()
	var _semaphore := Semaphore.new()
	var _is_released := false

	func _load_voxel_block(_out_buffer: VoxelBuffer, _position: Vector3i, _lod: int) -> int:
		_mutex.lock()
		var must_wait := not _is_released
		is_waiting = must_wait
		_mutex.unlock()
		if must_wait:
			_semaphore.wait()
		return RESULT_BLOCK_NOT_FOUND

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func release() -> void:
		_mutex.lock()
		_is_released = true
		_mutex.unlock()
		_semaphore.post()


func _initialize() -> void:
	_run.call_deferred()


## A script error stops the test before it can quit
func _process(_delta: float) -> bool:
	_frames += 1
	if _frames > TOTAL_TIMEOUT_FRAMES:
		printerr("FAIL: the test did not finish")
		if _blocking_stream != null:
			_blocking_stream.release()
		quit(1)
	return false


func _run() -> void:
	Engine.max_fps = 60
	var finished := 0
	for with_lods: bool in [false, true]:
		if await _test(with_lods):
			finished += 1
	_check(finished == 2, "all tests ran to their end")
	print("Save unloaded instances test ", "FAILED" if _failed else "passed")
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


## Flat ground, of a single block or the smallest terrain that has two LODs
func _create_terrain(stream: VoxelStream, with_lods: bool) -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = STONE
	generator.height = GROUND_HEIGHT
	var bounds := AABB(Vector3(), Vector3(16, 16, 16))
	if with_lods:
		var terrain := VoxelLodTerrain.new()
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
	_terrain.generator = generator
	_terrain.stream = stream


func _create_instancer() -> VoxelInstancer:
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
	return instancer


func _is_loaded() -> bool:
	if _terrain is VoxelLodTerrain:
		# 0 is not loaded, 1 is loading
		return _terrain.debug_get_data_block_info(Vector3i(), 0).loading_state == 2
	return _terrain.has_data_block(Vector3i())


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


func _get_props() -> Array[Node]:
	return get_nodes_in_group(PROP_GROUP).filter(func(n: Node) -> bool: return not n.is_queued_for_deletion())


func _create_database_stream() -> VoxelStreamSQLite:
	var stream := VoxelStreamSQLite.new()
	stream.database_path = DATABASE_PATH
	return stream


## Returns true if it ran to the end (a script error stops it)
func _test(with_lods: bool) -> bool:
	var terrain_name := "VoxelLodTerrain" if with_lods else "VoxelTerrain"
	# It can still be open for a moment after the previous test
	await _wait_until(
		func() -> bool:
			return not FileAccess.file_exists(DATABASE_PATH) or DirAccess.remove_absolute(DATABASE_PATH) == OK,
		"the previous database is removed"
	)
	var stream := _create_database_stream()
	_create_terrain(stream, with_lods)
	_terrain.add_child(_create_instancer())
	root.add_child(_terrain)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 32
	_viewer.position = NEARBY
	root.add_child(_viewer)
	await _settle()
	var generated_count := _get_props().size()
	_check(generated_count > 1, "%s: enough props to remove one (%d)" % [terrain_name, generated_count])

	_blocking_stream = BlockingStream.new()
	var blocking_terrain := VoxelTerrain.new()
	blocking_terrain.bounds = AABB(Vector3(), Vector3(16, 16, 16))
	blocking_terrain.stream = _blocking_stream
	root.add_child(blocking_terrain)
	await _wait_until(func() -> bool: return _blocking_stream.is_waiting, "the I/O queue is held")

	for prop: Node3D in _get_props():
		if AABB(Vector3.ONE, Vector3.ONE * 14).has_point(prop.global_position):
			prop.queue_free()
			break
	await process_frame
	_check(_get_props().size() == generated_count - 1, terrain_name + ": a prop is removed")
	_viewer.position = FAR_AWAY
	await _wait_until(
		func() -> bool: return not _is_loaded() and _get_props().is_empty(), "the block and its props are unloaded"
	)

	var tracker := _terrain.save_modified_blocks()
	_check(tracker.get_total_tasks() >= 2, terrain_name + ": the tracker waits for the save of the block and a flush")
	await process_frame
	_check(not tracker.is_complete(), terrain_name + ": the tracker is not complete while the save waits")
	_blocking_stream.release()
	await _wait_until(tracker.is_complete, "blocks are saved")
	_check(not tracker.has_failed(), terrain_name + ": the save works")

	# The first stream still exists, so it can't be what wrote its cache when it was freed
	_terrain.stream = _create_database_stream()
	_viewer.position = NEARBY
	await _wait_until(_is_loaded, "the block is loaded")
	await _settle()
	var count := _get_props().size()
	_check(
		count == generated_count - 1,
		"%s: %d props in the database instead of %d" % [terrain_name, count, generated_count - 1]
	)
	_check(stream.try_flush(), terrain_name + ": nothing is left to write")

	_blocking_stream = null
	blocking_terrain.queue_free()
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame
	return true
