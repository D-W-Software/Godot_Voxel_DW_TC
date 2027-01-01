extends SceneTree
## Test of what save_modified_blocks() guarantees (fork addition, see FORK.md): once its tracker is complete, edits survive
## a killed process. The test starts another Godot that edits blocks, unloads some of them, saves, waits for the tracker,
## writes a file to tell that it did, then kills itself. The edits must then be in the files. Tested with
## VoxelStreamSQLite and VoxelStreamRegionFiles, and with VoxelTerrain and VoxelLodTerrain. Exits with 1 if anything is
## wrong.
##   godot --headless --path project -s res://tests/save_then_kill.gd

const TEST_DIRECTORY := "user://save_then_kill_test"
const MARKER_PATH := TEST_DIRECTORY + "/saved.txt"
const SURVIVOR_PATH := TEST_DIRECTORY + "/survivor.txt"
## The marker has this if the tracker reported no failure
const SAVED := "saved"
const STONE := 1
const BLOCK_SIZE := 16
const BLOCK_COUNT := 8
const EDIT_POSITION := Vector3i(1, 2, 3)
const NEARBY := Vector3(16, 16, 16)
const FAR_AWAY := Vector3(10000, 0, 0)
const TIMEOUT_FRAMES := 1500
const CHILD_TIMEOUT_MSEC := 120000
## Windows can keep files of a killed process open for a moment
const REMOVAL_TIMEOUT_MSEC := 10000

var _failed := false
var _terrain: VoxelNode
var _viewer: VoxelViewer


func _initialize() -> void:
	var args := OS.get_cmdline_user_args()
	if args.size() == 4 and args[0] == "child":
		_edit_save_and_die.call_deferred(args[1], args[2] == "lods", args[3] == "unloaded")
	else:
		_run.call_deferred()


func _run() -> void:
	for stream_type: String in ["sqlite", "region"]:
		for terrain_type: String in ["blocky", "lods"]:
			for edited_blocks: String in ["unloaded", "mixed"]:
				_test(stream_type, terrain_type, edited_blocks)
	_remove_directory(TEST_DIRECTORY)
	print("Save then kill test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _test(stream_type: String, terrain_type: String, edited_blocks: String) -> void:
	var test_name := "%s, %s, %s" % [stream_type, terrain_type, edited_blocks]
	_remove_directory(TEST_DIRECTORY)
	DirAccess.make_dir_recursive_absolute(TEST_DIRECTORY)

	var pid := OS.create_process(OS.get_executable_path(), [
		"--headless", "--path", ProjectSettings.globalize_path("res://"), "-s", "res://tests/save_then_kill.gd",
		"--", "child", stream_type, terrain_type, edited_blocks
	])
	_check(pid > 0, test_name + ": the other process starts")
	if pid <= 0:
		return
	var start_time := Time.get_ticks_msec()
	while OS.is_process_running(pid):
		if Time.get_ticks_msec() - start_time > CHILD_TIMEOUT_MSEC:
			_check(false, test_name + ": the other process ends")
			OS.kill(pid)
			return
		OS.delay_msec(10)

	_check(FileAccess.get_file_as_string(MARKER_PATH) == SAVED, test_name + ": the other process saved")
	_check(not FileAccess.file_exists(SURVIVOR_PATH), test_name + ": the other process was killed")

	var stream := _create_stream(stream_type)
	for i in BLOCK_COUNT:
		var buffer := VoxelBuffer.new()
		buffer.create(BLOCK_SIZE, BLOCK_SIZE, BLOCK_SIZE)
		var result := stream.load_voxel_block(buffer, _get_block_position(i), 0)
		var found := result == VoxelStream.RESULT_BLOCK_FOUND
		_check(found, "%s: block %d is in the files" % [test_name, i])
		if found:
			var value := buffer.get_voxel(EDIT_POSITION.x, EDIT_POSITION.y, EDIT_POSITION.z, VoxelBuffer.CHANNEL_TYPE)
			_check(value == _get_edit_value(i), "%s: block %d has its edit (%d)" % [test_name, i, value])


func _remove_directory(path: String) -> void:
	if not DirAccess.dir_exists_absolute(path):
		return
	for directory in DirAccess.get_directories_at(path):
		_remove_directory(path.path_join(directory))
	for file in DirAccess.get_files_at(path):
		var file_path := path.path_join(file)
		var start_time := Time.get_ticks_msec()
		while DirAccess.remove_absolute(file_path) != OK:
			if Time.get_ticks_msec() - start_time > REMOVAL_TIMEOUT_MSEC:
				_check(false, "%s of the previous test is removed" % file)
				break
			OS.delay_msec(10)
	DirAccess.remove_absolute(path)


func _create_stream(stream_type: String) -> VoxelStream:
	if stream_type == "sqlite":
		var stream := VoxelStreamSQLite.new()
		stream.database_path = TEST_DIRECTORY + "/world.sqlite"
		return stream
	var region_stream := VoxelStreamRegionFiles.new()
	region_stream.directory = TEST_DIRECTORY + "/regions"
	return region_stream


func _get_block_position(i: int) -> Vector3i:
	return Vector3i(i & 1, (i >> 1) & 1, i >> 2)


func _get_edit_value(i: int) -> int:
	return 2 + i


# The other process


func _edit_save_and_die(stream_type: String, with_lods: bool, only_unloaded_blocks: bool) -> void:
	Engine.max_fps = 60
	_create_terrain(_create_stream(stream_type), with_lods)
	await _wait_until(_are_blocks_loaded.bind(true))

	# Saved because they unload. The call must wait for these saves and flush them, even if nothing else is modified.
	_edit(0, BLOCK_COUNT if only_unloaded_blocks else BLOCK_COUNT / 2)
	_viewer.position = FAR_AWAY
	await _wait_until(_are_blocks_loaded.bind(false))
	if not only_unloaded_blocks:
		# Saved by the call
		_viewer.position = NEARBY
		await _wait_until(_are_blocks_loaded.bind(true))
		_edit(BLOCK_COUNT / 2, BLOCK_COUNT)

	var tracker := _terrain.save_modified_blocks()
	await _wait_until(tracker.is_complete)
	_write_file(MARKER_PATH, "failed" if tracker.has_failed() else SAVED)
	OS.kill(OS.get_process_id())
	_write_file(SURVIVOR_PATH, "")
	quit(1)


func _write_file(path: String, text: String) -> void:
	var file := FileAccess.open(path, FileAccess.WRITE)
	file.store_string(text)
	file.close()


## Quits without a marker on timeout
func _wait_until(condition: Callable) -> void:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return
		await process_frame
	printerr("FAIL: the other process timed out")
	quit(1)
	# Not returning, so the caller doesn't go on
	await create_timer(3600.0).timeout


func _create_terrain(stream: VoxelStream, with_lods: bool) -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = STONE
	generator.height = 8
	var bounds := AABB(Vector3(), Vector3(32, 32, 32))
	if with_lods:
		var terrain := VoxelLodTerrain.new()
		terrain.lod_count = 2
		terrain.view_distance = 64
		terrain.generate_collisions = false
		terrain.voxel_bounds = bounds
		_terrain = terrain
	else:
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 64
		terrain.generate_collisions = false
		terrain.bounds = bounds
		_terrain = terrain
	_terrain.mesher = mesher
	_terrain.generator = generator
	_terrain.stream = stream
	root.add_child(_terrain)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 64
	_viewer.position = NEARBY
	root.add_child(_viewer)


## Returns true if all blocks are loaded, or if none is
func _are_blocks_loaded(expected: bool) -> bool:
	for i in BLOCK_COUNT:
		var position := _get_block_position(i)
		var loaded: bool
		if _terrain is VoxelLodTerrain:
			# 0 is not loaded, 1 is loading
			loaded = _terrain.debug_get_data_block_info(position, 0).loading_state == 2
		else:
			loaded = _terrain.has_data_block(position)
		if loaded != expected:
			return false
	return true


func _edit(begin_index: int, end_index: int) -> void:
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	for i in range(begin_index, end_index):
		tool.set_voxel(_get_block_position(i) * BLOCK_SIZE + EDIT_POSITION, _get_edit_value(i))
