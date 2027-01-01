extends SceneTree
## Measures the longest frame when saving many modified blocks (fork addition, see FORK.md "Save benchmark"). One voxel
## is edited in each block of 256x128x256 voxels (2048 blocks), then save_modified_blocks() is called and the frames
## until its tracker completes are measured, several times. The first save is reported on its own, because it takes
## longer. Checks no times, but exits with 1 if saving fails.
##   godot --headless --path project -s res://tests/save_bench.gd -- [options]
## Options: --lods (VoxelLodTerrain with smooth voxels instead of VoxelTerrain with blocky ones), --light (light sources
## in all blocks, only without --lods), --region-files (instead of an SQLite database), --refused (measures the call that
## saves all blocks again after the database refused them, prints errors about it), --loading (another terrain loads
## blocks all the time, prints how long that pauses), --saves N (7)

const BLOCK_SIZE := 16
const SIZE := Vector3i(256, 128, 256)
const DIRECTORY := "user://save_bench"
const EDIT_POSITION := Vector3i(8, 8, 8)
const FRAME_USEC := 1000000 / 60
## Frames without any task, after which nothing is expected to happen anymore
const SETTLE_FRAMES := 60
const TIMEOUT_FRAMES := 20000
## With --loading, for the other terrain
const LOADING_DISTANCE := 320
const LOADS_BEFORE_SAVE := 2000
## Tasks are sorted every 200 ms, the first time when loading begins. After this time, the next sort comes while the saves
## are waiting. Without it, they are done before.
const LOADING_USEC_BEFORE_SAVE := 150000
## Shorter times between two loads don't count as a pause
const MIN_PAUSE_USEC := 1000


## Its blocks are empty. Remembers when each was loaded.
class LoadingStream extends VoxelStreamScript:
	var _mutex := Mutex.new()
	var _times: PackedInt64Array

	func _load_voxel_block(_buffer: VoxelBuffer, _position: Vector3i, _lod: int) -> int:
		_mutex.lock()
		_times.append(Time.get_ticks_usec())
		_mutex.unlock()
		return VoxelStream.RESULT_BLOCK_FOUND

	func _save_voxel_block(_buffer: VoxelBuffer, _position: Vector3i, _lod: int) -> void:
		pass

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func clear_times() -> void:
		_mutex.lock()
		_times.clear()
		_mutex.unlock()

	func get_times() -> PackedInt64Array:
		_mutex.lock()
		var times := _times.duplicate()
		_mutex.unlock()
		return times


var _with_lods := false
var _with_light := false
var _with_region_files := false
var _with_refused_blocks := false
var _with_loading := false
var _loading_terrain: VoxelTerrain
var _loading_stream: LoadingStream
var _save_count := 7
var _terrain: VoxelNode
var _frame_start_usec := 0


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var args := OS.get_cmdline_user_args()
	var i := 0
	while i < args.size():
		match args[i]:
			"--lods":
				_with_lods = true
			"--light":
				_with_light = true
			"--region-files":
				_with_region_files = true
			"--refused":
				_with_refused_blocks = true
			"--loading":
				_with_loading = true
			"--saves":
				i += 1
				_save_count = int(args[i])
			_:
				_fail("unknown option " + args[i])
				return
		i += 1

	if _with_refused_blocks and _with_region_files:
		_fail("--refused needs a database")
		return

	Engine.max_fps = 0
	_remove_directory(DIRECTORY)
	DirAccess.make_dir_recursive_absolute(DIRECTORY)
	_create_terrain()
	if not await _wait_until_settled() or not _are_blocks_loaded():
		_fail("the terrain did not load")
		return
	print("BENCH %s, light %s, %s" % [
		"VoxelLodTerrain" if _with_lods else "VoxelTerrain", "on" if _with_light else "off",
		"region files" if _with_region_files else "SQLite"])

	var calls: Array[float] = []
	var frames: Array[float] = []
	var idle_frames: Array[float] = []
	var totals: Array[float] = []
	var pauses: Array[float] = []
	var longest_pauses: Array[float] = []
	var first_frame := 0.0
	# The first save takes longer, probably because the memory for so many blocks was never used before
	for n in _save_count + 1:
		_edit(n)
		if not await _wait_until_settled():
			_fail("the terrain did not settle after edits")
			return
		if _with_refused_blocks and not await _let_saves_fail():
			_fail("blocks were not refused")
			return
		var longest_idle := 0
		for f in SETTLE_FRAMES:
			longest_idle = maxi(longest_idle, await _next_frame())
		if _with_loading:
			_loading_stream.clear_times()
			_loading_terrain.stream = null
			_loading_terrain.stream = _loading_stream
			var loading_start := Time.get_ticks_usec()
			for f in TIMEOUT_FRAMES:
				await _next_frame()
				if (_loading_stream.get_times().size() >= LOADS_BEFORE_SAVE
						and Time.get_ticks_usec() - loading_start >= LOADING_USEC_BEFORE_SAVE):
					break

		var start := Time.get_ticks_usec()
		var tracker := _terrain.save_modified_blocks()
		var call_time := Time.get_ticks_usec() - start
		# This frame includes the call
		var longest := await _next_frame()
		var call_frame := longest
		var longest_other := 0
		while not tracker.is_complete():
			longest_other = maxi(longest_other, await _next_frame())
		var total := Time.get_ticks_usec() - start
		# The terrain gets the results of the last saves
		for f in 3:
			longest_other = maxi(longest_other, await _next_frame())
		longest = maxi(longest, longest_other)
		if tracker.has_failed():
			_fail("saving failed")
			return
		if _with_loading:
			if not await _wait_until_settled():
				_fail("loading did not end")
				return
			var pause := _get_pauses(start, start + total)
			print("loading: %d blocks before the call, %d while saving, %d after, paused for %.1f ms in total, at most %.1f ms at once, %.1f ms before the call" % [
				pause.before, pause.during, pause.after, pause.total / 1000.0, pause.longest / 1000.0,
				pause.longest_before / 1000.0])
			if pause.after == 0:
				_fail("loading ended before saving did")
				return
			if n > 0:
				pauses.append(pause.total / 1000.0)
				longest_pauses.append(pause.longest / 1000.0)
		print("%s %d: %d tasks, call %.2f ms, its frame %.2f ms, longest other frame %.2f ms, complete after %.0f ms, longest frame before %.2f ms" % [
			"first save" if n == 0 else "save", n, tracker.get_total_tasks(), call_time / 1000.0, call_frame / 1000.0,
			longest_other / 1000.0, total / 1000.0, longest_idle / 1000.0])
		if n == 0:
			first_frame = longest / 1000.0
		else:
			calls.append(call_time / 1000.0)
			frames.append(longest / 1000.0)
			idle_frames.append(longest_idle / 1000.0)
			totals.append(total / 1000.0)

	print("RESULT first save: longest frame %.2f; others: call %s, longest frame %s, complete after %s, longest frame before %s (ms, median and range)" % [
		first_frame, _summary(calls), _summary(frames), _summary(totals), _summary(idle_frames)])
	if _with_loading:
		print("RESULT loading paused in total: %s, at most at once: %s (ms, median and range)" % [
			_summary(pauses), _summary(longest_pauses)])
		_loading_terrain.free()
	_terrain.free()
	_remove_directory(DIRECTORY)
	print("Save benchmark finished")
	quit(0)


## Saves all modified blocks while there is no database. Returns false if that worked.
func _let_saves_fail() -> bool:
	var stream: VoxelStreamSQLite = _terrain.stream
	var path := stream.database_path
	stream.database_path = ""
	var tracker := _terrain.save_modified_blocks()
	if not await _wait_until_settled():
		return false
	stream.database_path = path
	return tracker.is_complete() and tracker.has_failed()


## Returns for how long no block loaded, in total and at once, in pauses that overlap with the given time, and how many
## blocks loaded before, during and after it.
func _get_pauses(begin: int, end: int) -> Dictionary:
	var result := {before = 0, during = 0, after = 0, total = 0, longest = 0, longest_before = 0}
	var previous := -1
	for time in _loading_stream.get_times():
		if previous != -1:
			if time <= begin:
				result.longest_before = maxi(result.longest_before, time - previous)
			elif previous < end:
				result.longest = maxi(result.longest, time - previous)
				if time - previous >= MIN_PAUSE_USEC:
					result.total += time - previous
		result["before" if time <= begin else ("during" if time < end else "after")] += 1
		previous = time
	return result


func _fail(what: String) -> void:
	printerr("FAIL: ", what)
	quit(1)


func _summary(values: Array[float]) -> String:
	values.sort()
	return "%.2f (%.2f-%.2f)" % [values[values.size() / 2], values[0], values[-1]]


## Returns the time everything took since the last call, then waits like a game that runs at 60 frames per second
func _next_frame() -> int:
	await process_frame
	var now := Time.get_ticks_usec()
	var elapsed := now - _frame_start_usec
	if elapsed < FRAME_USEC:
		OS.delay_usec(FRAME_USEC - elapsed)
	_frame_start_usec = Time.get_ticks_usec()
	return elapsed


## Returns false on timeout
func _wait_until_settled() -> bool:
	var settled_frames := 0
	for f in TIMEOUT_FRAMES:
		await _next_frame()
		var tasks: Dictionary = VoxelEngine.get_stats()["tasks"]
		var count := 0
		for key: String in tasks:
			count += int(tasks[key])
		settled_frames = settled_frames + 1 if count == 0 else 0
		if settled_frames == SETTLE_FRAMES:
			return true
	return false


func _get_first_block() -> Vector3i:
	return -SIZE / 2 / BLOCK_SIZE


func _are_blocks_loaded() -> bool:
	var size_in_blocks := SIZE / BLOCK_SIZE
	for z in size_in_blocks.z:
		for y in size_in_blocks.y:
			for x in size_in_blocks.x:
				var position := _get_first_block() + Vector3i(x, y, z)
				if _with_lods:
					# 0 is not loaded, 1 is loading
					if _terrain.debug_get_data_block_info(position, 0).loading_state != 2:
						return false
				elif not _terrain.has_data_block(position):
					return false
	return true


func _edit(n: int) -> void:
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_SDF if _with_lods else VoxelBuffer.CHANNEL_TYPE
	var size_in_blocks := SIZE / BLOCK_SIZE
	for z in size_in_blocks.z:
		for y in size_in_blocks.y:
			for x in size_in_blocks.x:
				# Another voxel each time, so each save has something new
				var position := (_get_first_block() + Vector3i(x, y, z)) * BLOCK_SIZE + EDIT_POSITION
				position.x += n % 7 - 3
				if _with_lods:
					tool.set_voxel_f(position, 0.1 * (n % 3 - 1))
				else:
					tool.set_voxel(position, 2)


func _create_terrain() -> void:
	var stream: VoxelStream
	if _with_region_files:
		stream = VoxelStreamRegionFiles.new()
		stream.directory = DIRECTORY + "/regions"
	else:
		stream = VoxelStreamSQLite.new()
		stream.database_path = DIRECTORY + "/database.sqlite"
	var generator := VoxelGeneratorWaves.new()
	generator.height_start = -20.0
	generator.height_range = 30.0
	var bounds := AABB(-SIZE / 2, SIZE)

	if _with_lods:
		generator.channel = VoxelBuffer.CHANNEL_SDF
		var terrain := VoxelLodTerrain.new()
		terrain.lod_count = 4
		# So all blocks can be edited: this system loads boxes, and this distance includes the corners
		terrain.streaming_system = VoxelLodTerrain.STREAMING_SYSTEM_CLIPBOX
		terrain.lod_distance = 128
		terrain.view_distance = 512
		terrain.generate_collisions = false
		terrain.voxel_bounds = bounds
		terrain.mesher = VoxelMesherTransvoxel.new()
		_terrain = terrain
	else:
		generator.channel = VoxelBuffer.CHANNEL_TYPE
		var lamp := VoxelBlockyModelCube.new()
		lamp.set("light_emission", 14)
		var library := VoxelBlockyLibrary.new()
		library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), lamp]
		library.bake()
		var mesher := VoxelMesherBlocky.new()
		mesher.library = library
		mesher.set("light_enabled", _with_light)
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 256
		terrain.generate_collisions = false
		terrain.bounds = bounds
		terrain.set("light_enabled", _with_light)
		terrain.mesher = mesher
		_terrain = terrain
	_terrain.generator = generator
	_terrain.stream = stream
	root.add_child(_terrain)
	var viewer := VoxelViewer.new()
	viewer.view_distance = LOADING_DISTANCE if _with_loading else 256
	root.add_child(viewer)
	if _with_loading:
		_loading_stream = LoadingStream.new()
		_loading_terrain = VoxelTerrain.new()
		_loading_terrain.max_view_distance = LOADING_DISTANCE
		_loading_terrain.stream = _loading_stream
		root.add_child(_loading_terrain)


func _remove_directory(path: String) -> void:
	if not DirAccess.dir_exists_absolute(path):
		return
	for directory in DirAccess.get_directories_at(path):
		_remove_directory(path.path_join(directory))
	for file in DirAccess.get_files_at(path):
		DirAccess.remove_absolute(path.path_join(file))
	DirAccess.remove_absolute(path)
