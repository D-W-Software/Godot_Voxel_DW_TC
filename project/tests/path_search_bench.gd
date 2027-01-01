extends SceneTree
## Measures requests of VoxelPathfinder (fork addition, see FORK.md): 50 requests in one frame while the terrain is idle,
## how long loading a fixed area takes with and without 50 requests per second, and how long freeing the last terrain
## takes with a full queue. The terrain is that of terrain_bench.gd. Checks no times. Exits with 1 if a request gets no
## answer.
##   godot --headless --path project -s res://tests/path_search_bench.gd [-- --rounds=N] [--threads=N] [--only=idle,load,free]

const TIME_LIMIT_MSEC := 280000
const REQUEST_COUNT := 50
const REQUESTS_PER_SECOND := 50
## A path can go that far from its start, so all of them stay in 48 x 24 x 48 voxels and one more on each side
const MAX_DISTANCE := 24
const MAX_VERTICAL_DISTANCE := 12
const BOUNDS_MIN_Y := -128
const BOUNDS_MAX_Y := 192
## Loaded before the measurements, for the searches
const SMALL_VIEW := 48
const LARGE_VIEW := 320
## More than the pathfinder uses
const MAX_SEARCH_THREADS := 16


## Calls a function when it is processed, right before or after the pathfinder
class Probe extends Node:
	var function: Callable

	func _init(p_function: Callable, priority: int) -> void:
		function = p_function
		process_priority = priority

	func _process(_delta: float) -> void:
		function.call()


var _round_count := 5
var _only := PackedStringArray(["idle", "load", "free"])
var _rng := RandomNumberGenerator.new()
var _agent := VoxelPathAgent.new()
var _terrain: VoxelTerrain
var _pathfinder: VoxelPathfinder
var _viewer: VoxelViewer
var _ground := Vector3()
var _start_msec := Time.get_ticks_msec()

var _pending := {}
## Time of the main thread in the current frame, without the handler
var _frame_usec := 0
var _max_frame_usec := 0
var _last_answer_usec := 0
var _signal_count := 0
var _cell_count := 0
var _status_counts := {}


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--rounds="):
			_round_count = int(arg.get_slice("=", 1))
		elif arg.begins_with("--threads="):
			VoxelEngine.set_thread_count(int(arg.get_slice("=", 1)))
		elif arg.begins_with("--only="):
			_only = arg.get_slice("=", 1).split(",")
	_run.call_deferred()


func _create_terrain() -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library

	var noise := FastNoiseLite.new()
	noise.seed = 31
	noise.frequency = 1.0 / 128.0
	noise.fractal_octaves = 4
	var generator := VoxelGeneratorNoise.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.noise = noise
	generator.height_start = -96
	generator.height_range = 224

	_terrain = VoxelTerrain.new()
	_terrain.mesher = mesher
	_terrain.generator = generator
	_terrain.max_view_distance = LARGE_VIEW
	_terrain.generate_collisions = false
	_terrain.bounds = AABB(
		Vector3(-LARGE_VIEW, BOUNDS_MIN_Y, -LARGE_VIEW),
		Vector3(2 * LARGE_VIEW, BOUNDS_MAX_Y - BOUNDS_MIN_Y, 2 * LARGE_VIEW))
	root.add_child(_terrain)
	_viewer.view_distance = SMALL_VIEW
	_pathfinder.terrain = _terrain


func _get_task_count() -> int:
	return VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"]


## Returns false if it takes too long
func _wait_until_idle() -> bool:
	var idle_frames := 0
	# The terrain can need some frames to ask for more
	while idle_frames < 10:
		await process_frame
		idle_frames = idle_frames + 1 if _get_task_count() == 0 and _pending.is_empty() else 0
		if Time.get_ticks_msec() - _start_msec > TIME_LIMIT_MSEC:
			printerr("FAIL: waited too long")
			return false
	return true


## The highest place to stand in a column of the area, or the given one if it has none
func _find_ground(from: Vector3, max_distance: int) -> Vector3:
	var vt := _terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	for i in range(max_distance, -max_distance, -1):
		var pos := from + Vector3(0, i, 0)
		if vt.get_voxel(Vector3i(pos.floor())) == 0 and vt.get_voxel(Vector3i(pos.floor()) + Vector3i.DOWN) != 0:
			return pos
	return from


func _get_random_position(max_distance: int) -> Vector3:
	var offset := Vector3(_rng.randi_range(-max_distance, max_distance), 0, _rng.randi_range(-max_distance, max_distance))
	return _find_ground(_ground + offset, MAX_VERTICAL_DISTANCE - 1)


func _get_random_request() -> PackedVector3Array:
	return [_get_random_position(2), _get_random_position(MAX_DISTANCE - 2)]


func _request(positions: PackedVector3Array) -> void:
	_pending[_pathfinder.request_path(positions[0], positions[1], _agent)] = true


func _before_pathfinder() -> void:
	_frame_usec -= Time.get_ticks_usec()


func _after_pathfinder() -> void:
	_frame_usec += Time.get_ticks_usec()
	_max_frame_usec = maxi(_max_frame_usec, _frame_usec)
	_frame_usec = 0


func _on_path_completed(id: int, result: VoxelPathResult) -> void:
	_last_answer_usec = Time.get_ticks_usec()
	_pending.erase(id)
	_signal_count += 1
	_cell_count += result.get_visited_cell_count()
	_status_counts[result.get_status()] = _status_counts.get(result.get_status(), 0) + 1
	_frame_usec -= Time.get_ticks_usec() - _last_answer_usec


func _reset_counts() -> void:
	_signal_count = 0
	_cell_count = 0
	_status_counts = {}


func _describe_searches() -> String:
	return "%d requests, %d cells per search, statuses %s" % [
		_signal_count, _cell_count / maxi(_signal_count, 1), _status_counts]


## Median, lowest and highest
func _describe(values: Array) -> String:
	values.sort()
	return "%.3f (%.3f-%.3f)" % [values[values.size() / 2], values[0], values[-1]]


## At 60 frames per second, like a project. All requests are made in one frame.
func _measure_idle(is_everything_visited: bool) -> bool:
	Engine.max_fps = 60
	var request_msec := []
	var frame_msec := []
	var all_msec := []
	_reset_counts()
	for i in _round_count * 4:
		var positions: Array[PackedVector3Array] = []
		for j in REQUEST_COUNT:
			positions.append(_get_random_request())
			if is_everything_visited:
				# In the air
				positions[-1][1] = _ground + Vector3(0, MAX_VERTICAL_DISTANCE - 2, 0)
		if not await _wait_until_idle():
			return false
		var ids := PackedInt64Array()
		ids.resize(REQUEST_COUNT)
		_max_frame_usec = 0
		var start := Time.get_ticks_usec()
		for j in REQUEST_COUNT:
			ids[j] = _pathfinder.request_path(positions[j][0], positions[j][1], _agent)
		_frame_usec = Time.get_ticks_usec() - start
		request_msec.append(_frame_usec / 1000.0)
		for id in ids:
			_pending[id] = true
		if not await _wait_until_idle():
			return false
		all_msec.append((_last_answer_usec - start) / 1000.0)
		frame_msec.append(_max_frame_usec / 1000.0)
	Engine.max_fps = 0
	print("bench: idle, %s: main thread %s ms for all requests, %s ms in the slowest frame, all answered after %s ms, %s"
		% ["everything visited" if is_everything_visited else "targets on the ground", _describe(request_msec),
		_describe(frame_msec), _describe(all_msec), _describe_searches()])
	return true


## Time in ms until everything around is loaded and has a mesh, or -1 if it takes too long
func _measure_loading(with_requests: bool) -> float:
	_terrain.free()
	_create_terrain()
	# The searches need something that is loaded
	if not await _wait_until_idle():
		return -1.0
	var view := Vector3.ONE * (LARGE_VIEW - 32)
	var area := AABB(_ground - view, 2.0 * view).intersection(_terrain.bounds.grow(-16.0))
	if _terrain.is_area_meshed(area):
		printerr("FAIL: nothing to load")
		return -1.0
	var start := Time.get_ticks_usec()
	_viewer.view_distance = LARGE_VIEW
	var request_count := 0
	# Asking for the area takes time, so not while there is much to do
	while _get_task_count() > MAX_SEARCH_THREADS or not _terrain.is_area_meshed(area):
		while with_requests and request_count < (Time.get_ticks_usec() - start) * REQUESTS_PER_SECOND / 1000000:
			_request(_get_random_request())
			request_count += 1
		await process_frame
		if Time.get_ticks_msec() - _start_msec > TIME_LIMIT_MSEC:
			printerr("FAIL: loading took too long")
			return -1.0
	var msec := (Time.get_ticks_usec() - start) / 1000.0
	if not await _wait_until_idle():
		return -1.0
	return msec


## In turn, and the first one is not always the same
func _measure_all_loading() -> bool:
	var times := [[], []]
	_reset_counts()
	for i in _round_count * 2:
		var with_requests := (i + i / 2) % 2 == 1
		var msec := await _measure_loading(with_requests)
		if msec < 0.0:
			return false
		times[int(with_requests)].append(msec)
	print("bench: loading, without requests %s ms, with %d per second %s ms, %s" % [
		_describe(times[0]), REQUESTS_PER_SECOND, _describe(times[1]), _describe_searches()])
	return true


func _measure_free() -> bool:
	var times := {}
	for count: int in [0, 1000]:
		times[count] = []
		for i in _round_count:
			if not await _wait_until_idle():
				return false
			for j in count:
				var positions := _get_random_request()
				positions[1] = _ground + Vector3(0, MAX_VERTICAL_DISTANCE - 2, 0)
				_request(positions)
			var start := Time.get_ticks_usec()
			_terrain.free()
			times[count].append((Time.get_ticks_usec() - start) / 1000.0)
			_create_terrain()
			if not await _wait_until_idle():
				return false
		print("bench: freeing the last terrain, %d requests in the queue: %s ms" % [count, _describe(times[count])])
	return true


func _run() -> void:
	_rng.seed = 1
	_agent.max_step_up = 1.0
	_agent.max_distance = MAX_DISTANCE
	_agent.max_vertical_distance = MAX_VERTICAL_DISTANCE
	_viewer = VoxelViewer.new()
	root.add_child(_viewer)
	_pathfinder = VoxelPathfinder.new()
	_pathfinder.path_completed.connect(_on_path_completed)
	# After everything else, between the probes
	_pathfinder.process_priority = 1001
	root.add_child(_pathfinder)
	root.add_child(Probe.new(_before_pathfinder, 1000))
	root.add_child(Probe.new(_after_pathfinder, 1002))
	_create_terrain()
	print("bench: %s, %d hardware threads, %d voxel threads" % [
		OS.get_processor_name(), OS.get_processor_count(), VoxelEngine.get_thread_count()])

	var is_done := await _wait_until_idle()
	_ground = _find_ground(Vector3(0.5, 0, 0.5), SMALL_VIEW - 2)
	_viewer.position = _ground
	if is_done and "idle" in _only:
		is_done = await _measure_idle(false) and await _measure_idle(true)
	if is_done and "load" in _only:
		is_done = await _measure_all_loading()
	if is_done and "free" in _only:
		is_done = await _measure_free()
	quit(0 if is_done else 1)
