extends SceneTree
## Tests requests of VoxelPathfinder, which are searched in the threads of the engine (fork addition, see FORK.md):
## same results as find_path, order, limit per frame, cancelling, handlers that change things, everything that can happen
## to the terrain and the pathfinder meanwhile, several terrains, saving and loading during searches, and the example of
## the class reference. Needs no rendering and no camera. Exits with 1 if anything is wrong. It prints some errors on
## purpose, for requests that can't work.
##   godot --headless --path project -s res://tests/path_search.gd [-- --rounds=N] [--seed=N]

const TIME_LIMIT_MSEC := 270000
const DOC_PATH := "res://../doc/classes/VoxelPathfinder.xml"

const AIR := 0
const CUBE := 1
const HALF := 2
const CHANNEL := VoxelBuffer.CHANNEL_TYPE

## Loaded around the origin
const AREA := AABB(Vector3(-32, -16, -32), Vector3(64, 32, 64))
const OLDEST_FIRST_PERIOD := 8

const FOUND := VoxelPathResult.STATUS_FOUND
const PARTIAL := VoxelPathResult.STATUS_PARTIAL
const LIMIT := VoxelPathResult.STATUS_LIMIT
const NO_START := VoxelPathResult.STATUS_NO_START
const CANCELLED := VoxelPathResult.STATUS_CANCELLED


## Keeps a thread of the engine until it is told to go on
class HoldingGenerator extends VoxelGeneratorScript:
	var mutex := Mutex.new()
	var semaphore := Semaphore.new()
	var is_holding := false
	var _was_used := false

	func is_thread_held() -> bool:
		mutex.lock()
		var result := is_holding
		mutex.unlock()
		return result

	func _generate_block(_buffer: VoxelBuffer, _origin: Vector3i, _lod: int) -> void:
		mutex.lock()
		var is_first := not _was_used
		_was_used = true
		is_holding = is_first
		mutex.unlock()
		if is_first:
			semaphore.wait()


## Requests paths, and checks that there is exactly one signal for each, in the main thread and not too many at once
class Requester:
	var test: SceneTree
	var pathfinder: VoxelPathfinder
	## In the order of the signals
	var ids: Array[int] = []
	var results := {}
	var pending := {}
	## Called with ID and result after they were checked
	var handler := Callable()
	var max_count_in_frame := 0
	var _count_in_frame := 0
	var _frame := -1

	func _init(p_test: SceneTree, p_pathfinder: VoxelPathfinder) -> void:
		test = p_test
		pathfinder = p_pathfinder
		pathfinder.path_completed.connect(_on_path_completed)

	func request(from: Vector3, to: Vector3, agent: VoxelPathAgent, priority := 0) -> int:
		var id := pathfinder.request_path(from, to, agent, priority)
		test.check(id != 0, "a request was refused")
		test.check(not results.has(id) and not pending.has(id), "an ID was used twice")
		pending[id] = true
		return id

	func cancel(id: int) -> void:
		test.check(pathfinder.cancel_request(id) == pending.erase(id), "wrong result of cancel_request")
		test.check(not pathfinder.cancel_request(id), "a request was cancelled twice")

	func cancel_all() -> void:
		pathfinder.cancel_all_requests()
		pending.clear()
		test.check(pathfinder.get_pending_request_count() == 0, "there are requests after cancelling all")

	func is_done() -> bool:
		return pending.is_empty()

	func _on_path_completed(id: int, result: VoxelPathResult) -> void:
		test.check(OS.get_thread_caller_id() == OS.get_main_thread_id(), "a signal was not sent by the main thread")
		test.check(pending.erase(id), "a signal for a request that was cancelled, or a second one")
		test.check(result != null, "no result")
		test.check(pathfinder.get_pending_request_count() == pending.size(), "wrong number of pending requests")
		if _frame != Engine.get_process_frames():
			_frame = Engine.get_process_frames()
			_count_in_frame = 0
		_count_in_frame += 1
		max_count_in_frame = maxi(max_count_in_frame, _count_in_frame)
		var limit := pathfinder.max_results_per_frame
		test.check(limit == 0 or _count_in_frame <= limit, "too many signals in a frame")
		ids.append(id)
		results[id] = result
		if handler.is_valid():
			handler.call(id, result)


var _failed := false
var _rng := RandomNumberGenerator.new()
var _seed := 1
var _round_count := 20
var _library: VoxelBlockyLibrary
var _agent := VoxelPathAgent.new()
var _wide_agent := VoxelPathAgent.new()
var _start_msec := Time.get_ticks_msec()


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--rounds="):
			_round_count = int(arg.get_slice("=", 1))
		elif arg.begins_with("--seed="):
			_seed = int(arg.get_slice("=", 1))
	_run.call_deferred()


func check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


## The limit is for the whole test, and only ends tests that would never end
func _wait(condition: Callable, what: String) -> bool:
	while not condition.call():
		if Time.get_ticks_msec() - _start_msec > TIME_LIMIT_MSEC:
			check(false, "waited too long: " + what)
			return false
		await process_frame
	return true


func _is_engine_idle() -> bool:
	return VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"] == 0


func _create_library() -> void:
	var half_block := VoxelBlockyModelEmpty.new()
	half_block.collision_aabbs = [AABB(Vector3.ZERO, Vector3(1.0, 0.5, 1.0))]
	_library = VoxelBlockyLibrary.new()
	_library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), half_block]
	_library.bake()
	_wide_agent.width = 1.5
	_wide_agent.max_step_up = 1.0


func _create_generator() -> VoxelGeneratorFlat:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = CHANNEL
	generator.voxel_type = CUBE
	generator.height = 0.0
	return generator


func _create_terrain() -> VoxelTerrain:
	var mesher := VoxelMesherBlocky.new()
	mesher.library = _library
	var terrain := VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = _create_generator()
	terrain.max_view_distance = 48
	terrain.bounds = AREA
	root.add_child(terrain)
	return terrain


func _create_pathfinder(terrain: VoxelTerrain) -> VoxelPathfinder:
	var pathfinder := VoxelPathfinder.new()
	pathfinder.terrain = terrain
	root.add_child(pathfinder)
	return pathfinder


func _wait_until_loaded(terrain: VoxelTerrain, area := AREA) -> bool:
	var vt := terrain.get_voxel_tool()
	return await _wait(func() -> bool: return vt.is_area_editable(area), "loading")


## Walls and steps
func _build_obstacles(terrain: VoxelTerrain, count := 150) -> void:
	var vt := terrain.get_voxel_tool()
	vt.channel = CHANNEL
	for i in count:
		var pos := Vector3i(_rng.randi_range(-31, 31), 0, _rng.randi_range(-31, 31))
		var along := Vector3i.RIGHT if _rng.randf() < 0.5 else Vector3i.BACK
		var height := _rng.randi_range(1, 3)
		var id := HALF if _rng.randf() < 0.3 else CUBE
		for j in _rng.randi_range(1, 10):
			var foot := pos + along * j
			if AREA.has_point(foot):
				vt.set_voxel(foot, id)
				if id == CUBE:
					for y in range(1, height):
						vt.set_voxel(foot + Vector3i.UP * y, id)


func _get_random_position() -> Vector3:
	return Vector3(_rng.randf_range(-31, 31), _rng.randi_range(0, 2), _rng.randf_range(-31, 31))


## A search that visits everything, because the target can't be reached
func _request_long(requester: Requester, priority := 0) -> int:
	return requester.request(Vector3(0.5, 3.0, 0.5), Vector3(0.5, 12.0, 0.5), _agent, priority)


func _is_same(a: VoxelPathResult, b: VoxelPathResult) -> bool:
	return (a.get_status() == b.get_status() and a.get_points() == b.get_points()
			and a.get_actions() == b.get_actions() and a.get_cost() == b.get_cost()
			and a.get_visited_cell_count() == b.get_visited_cell_count()
			and a.get_searched_box() == b.get_searched_box() and a.get_path_box() == b.get_path_box())


## Requests fixed searches, and returns what `find_path` finds, by ID
func _request_random(requester: Requester, count: int) -> Dictionary:
	var expected := {}
	for i in count:
		var from := _get_random_position()
		var to := _get_random_position()
		var agent := _wide_agent if _rng.randi() % 4 == 0 else _agent
		var result := requester.pathfinder.find_path(from, to, agent)
		expected[requester.request(from, to, agent, _rng.randi_range(-2, 2))] = result
	return expected


func _check_results(requester: Requester, expected: Dictionary) -> void:
	var statuses := {}
	for id: int in expected:
		check(requester.results.has(id) and _is_same(requester.results[id], expected[id]),
			"a request gave another result than find_path")
		statuses[expected[id].get_status()] = true
	check(statuses.has(FOUND) and statuses.size() >= 2, "the searches are too similar to test anything")


## Prints errors
func _test_missing(terrain: VoxelTerrain) -> void:
	var pathfinder := VoxelPathfinder.new()
	check(pathfinder.max_results_per_frame == 8 and pathfinder.max_threads == 0, "wrong defaults")
	for property: String in ["max_results_per_frame", "max_threads"]:
		pathfinder.set(property, 5)
		check(pathfinder.get(property) == 5, property + " was not set")
		pathfinder.set(property, -5)
		check(pathfinder.get(property) == 0, "wrong lowest value of " + property)
	check(not pathfinder.cancel_request(0) and not pathfinder.cancel_request(1), "cancelled what is not there")
	pathfinder.cancel_all_requests()

	pathfinder.path_completed.connect(func(_id: int, _result: VoxelPathResult) -> void:
		check(false, "a signal for a request that was refused"))
	pathfinder.terrain = terrain
	check(pathfinder.request_path(Vector3.ZERO, Vector3.ONE, _agent) == 0, "requested outside of the tree")
	root.add_child(pathfinder)
	check(pathfinder.request_path(Vector3.ZERO, Vector3.ONE, null) == 0, "requested without an agent")
	check(pathfinder.request_path(Vector3(NAN, 0, 0), Vector3.ONE, _agent) == 0, "requested with NaN")
	var mesher := terrain.mesher
	terrain.mesher = null
	check(pathfinder.request_path(Vector3.ZERO, Vector3.ONE, _agent) == 0, "requested without a mesher")
	terrain.mesher = VoxelMesherTransvoxel.new()
	check(pathfinder.request_path(Vector3.ZERO, Vector3.ONE, _agent) == 0, "requested with a wrong mesher")
	terrain.mesher = mesher
	pathfinder.terrain = null
	check(pathfinder.request_path(Vector3.ZERO, Vector3.ONE, _agent) == 0, "requested without a terrain")
	check(pathfinder.get_pending_request_count() == 0, "a refused request is pending")
	await process_frame
	pathfinder.free()


func _test_same_results(terrain: VoxelTerrain, count: int) -> void:
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var expected := {}
	# Some at once, and some while others are searched
	while expected.size() < count:
		expected.merge(_request_random(requester, 50))
		await process_frame
	await _wait(requester.is_done, "results")
	_check_results(requester, expected)
	check(requester.ids.size() == expected.size(), "wrong number of signals")
	check(not requester.pathfinder.is_processing_internal(), "the pathfinder is processed without requests")
	requester.pathfinder.free()


## Leaves one thread, which is busy until `semaphore.post()` of the generator of the returned terrain
func _hold_threads() -> VoxelTerrain:
	await _wait(_is_engine_idle, "no tasks")
	VoxelEngine.set_thread_count(1)
	var holding_generator := HoldingGenerator.new()
	var holding_terrain := VoxelTerrain.new()
	holding_terrain.generator = holding_generator
	root.add_child(holding_terrain)
	await _wait(holding_generator.is_thread_held, "a thread that is busy")
	return holding_terrain


## No thread is free, so everything is done by the main thread
func _test_busy_threads() -> void:
	var thread_count := VoxelEngine.get_thread_count()
	var holding_terrain := await _hold_threads()
	var terrain := _create_terrain()
	# It does not load anything, so only requests can hold its generators
	terrain.process_mode = Node.PROCESS_MODE_DISABLED

	var requester := Requester.new(self, _create_pathfinder(terrain))
	for i in 10:
		_request_long(requester)
	terrain.generator = _create_generator()
	await _wait(requester.is_done, "requests of a replaced generator while threads are busy")
	for result: VoxelPathResult in requester.results.values():
		check(result.get_status() == CANCELLED, "wrong status while threads are busy")

	for action: String in ["leave", "free"]:
		terrain.generator = _create_generator()
		var generator: WeakRef = weakref(terrain.generator)
		for i in 5:
			_request_long(requester)
		requester.pending.clear()
		if action == "leave":
			root.remove_child(requester.pathfinder)
			root.add_child(requester.pathfinder)
		else:
			requester.pathfinder.free()
		terrain.generator = null
		check(generator.get_ref() == null, "requests were not dropped at once: " + action)

	terrain.free()
	holding_terrain.generator.semaphore.post()
	holding_terrain.free()
	await _wait(_is_engine_idle, "no tasks")
	VoxelEngine.set_thread_count(thread_count)


## The only thread is busy until everything was requested, so the order is known
func _test_order(terrain: VoxelTerrain) -> void:
	var thread_count := VoxelEngine.get_thread_count()
	var holding_terrain := await _hold_threads()
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var waiting: Array[Array] = []
	for i in 30:
		var priority := _rng.randi_range(-3, 3)
		waiting.append([requester.request(Vector3(0.5, 3, 0.5), _get_random_position(), _agent, priority), priority])
	# Cancelled before they begin
	for i in 5:
		var index := _rng.randi_range(0, waiting.size() - 1)
		requester.cancel(waiting[index][0])
		waiting.remove_at(index)
	var expected: Array[int] = []
	while not waiting.is_empty():
		var best := 0
		if (expected.size() + 1) % OLDEST_FIRST_PERIOD != 0:
			for i in waiting.size():
				if waiting[i][1] > waiting[best][1]:
					best = i
		expected.append(waiting[best][0])
		waiting.remove_at(best)
	holding_terrain.generator.semaphore.post()
	await _wait(requester.is_done, "requests with priorities")
	check(requester.ids == expected, "wrong order: %s instead of %s" % [requester.ids, expected])
	requester.pathfinder.free()
	holding_terrain.free()
	await _wait(_is_engine_idle, "no tasks")
	VoxelEngine.set_thread_count(thread_count)


## There are always more important requests than can be done
func _test_low_priorities(terrain: VoxelTerrain) -> void:
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var pathfinder := requester.pathfinder
	pathfinder.max_threads = 1
	var from := Vector3(0.5, 3, 0.5)
	var low_ids: Array[int] = []
	var high_ids := {}
	requester.handler = func(_id: int, _result: VoxelPathResult) -> void:
		if low_ids.any(func(id: int) -> bool: return requester.pending.has(id)):
			high_ids[requester.request(from, _get_random_position(), _agent, 10)] = true
	for i in 20:
		high_ids[requester.request(from, _get_random_position(), _agent, 10)] = true
	for i in 5:
		low_ids.append(requester.request(from, _get_random_position(), _agent, -10))
	await _wait(requester.is_done, "low priorities")
	# The 20 that were first are older
	var last := requester.ids.find(low_ids[-1])
	check(last <= (20 + 5 + 1) * OLDEST_FIRST_PERIOD, "low priorities had to wait for %d others" % last)
	check(last > OLDEST_FIRST_PERIOD, "low priorities did not have to wait")
	requester.handler = Callable()
	pathfinder.free()


## Tasks end when the limit gets lower, and the requests they leave must still be searched
func _test_max_threads(terrain: VoxelTerrain) -> void:
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var pathfinder := requester.pathfinder
	var thread_count := VoxelEngine.get_thread_count()
	for limit: int in [0, 1, 2]:
		await _wait(_is_engine_idle, "no tasks")
		pathfinder.max_threads = limit
		for i in 12:
			_request_long(requester)
		var task_count: int = VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"]
		check(task_count <= (maxi(thread_count / 2, 1) if limit == 0 else limit),
			"%d threads search with max_threads = %d" % [task_count, limit])
		await _wait(requester.is_done, "requests with max_threads")
	for i in _round_count:
		pathfinder.max_threads = 4
		for j in 12:
			_request_long(requester)
		for j in _rng.randi_range(0, 2):
			await process_frame
		if i % 2 == 0:
			# It stays at 1
			pathfinder.max_threads = 1
			await _wait(requester.is_done, "requests with fewer threads")
		else:
			await _wait(func() -> bool:
				pathfinder.max_threads = _rng.randi_range(1, 4)
				return requester.is_done(), "requests with changing threads")
	pathfinder.free()


## Everything has finished before the first signal, so the limit decides how many are sent
func _test_results_per_frame(terrain: VoxelTerrain) -> void:
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var pathfinder := requester.pathfinder
	for limit: int in [8, 1, 0, 100]:
		pathfinder.max_results_per_frame = limit
		pathfinder.process_mode = Node.PROCESS_MODE_DISABLED
		requester.max_count_in_frame = 0
		var count := 20
		for i in count:
			requester.request(Vector3(0.5, 3, 0.5), Vector3(i, 0, 5), _agent)
		await _wait(_is_engine_idle, "searches")
		check(requester.pending.size() == count, "a signal was sent while the node was not processed")
		# Cancelled after they were finished
		requester.cancel(requester.pending.keys()[3])
		pathfinder.process_mode = Node.PROCESS_MODE_INHERIT
		await _wait(requester.is_done, "signals")
		var expected := count - 1 if limit == 0 else mini(limit, count - 1)
		check(requester.max_count_in_frame == expected,
			"%d signals in a frame with limit %d" % [requester.max_count_in_frame, limit])
	pathfinder.free()


func _test_cancelling(terrain: VoxelTerrain) -> void:
	var requester := Requester.new(self, _create_pathfinder(terrain))
	for i in _round_count:
		for j in 8:
			if j % 2 == 0:
				_request_long(requester)
			else:
				requester.request(_get_random_position(), _get_random_position(), _agent, _rng.randi_range(0, 1))
		for j in _rng.randi_range(0, 3):
			await process_frame
		for id: int in requester.pending.keys():
			if _rng.randf() < 0.6:
				requester.cancel(id)
		if i % 5 == 0:
			requester.cancel_all()
	await _wait(requester.is_done, "the requests that were not cancelled")
	for id in requester.ids:
		check(not requester.pathfinder.cancel_request(id), "cancelled a request after its signal")
		check(requester.results[id].get_status() != CANCELLED, "wrong status without a reason")
	# They would have sent signals until then
	requester.cancel_all()
	await _wait(_is_engine_idle, "no tasks")
	await process_frame
	requester.pathfinder.free()


## Handlers can do everything, except to free the pathfinder at once, which Godot does not allow in signals
func _test_handlers(terrain: VoxelTerrain, other_terrain: VoxelTerrain) -> void:
	var from := Vector3(0.5, 3, 0.5)
	for limit: int in [0, 8]:
		for action: String in ["request", "cancel", "cancel all", "terrain", "leave", "queue_free"]:
			var pathfinder := _create_pathfinder(terrain)
			pathfinder.max_results_per_frame = limit
			var requester := Requester.new(self, pathfinder)
			var state := { count = 0 }
			requester.handler = func(_id: int, _result: VoxelPathResult) -> void:
				state.count += 1
				match action:
					"request":
						if state.count < 50:
							requester.request(from, _get_random_position(), _agent)
							# It is done now, but its signal has to wait for the next frame
							while not _is_engine_idle():
								OS.delay_usec(100)
					"cancel":
						if not requester.pending.is_empty():
							requester.cancel(requester.pending.keys().pick_random())
					"cancel all":
						requester.cancel_all()
					"terrain":
						if state.count == 1:
							pathfinder.terrain = other_terrain
							requester.request(from, _get_random_position(), _agent)
					"leave":
						if state.count == 1:
							requester.pending.clear()
							root.remove_child(pathfinder)
							check(pathfinder.get_pending_request_count() == 0, "requests outside of the tree")
							root.add_child(pathfinder)
							requester.request(from, _get_random_position(), _agent)
					"queue_free":
						pathfinder.queue_free()
						# It may still send signals until the end of the frame
						requester.pending.clear()
						pathfinder.path_completed.disconnect(requester._on_path_completed)
			# Several have finished when the first signal is sent
			pathfinder.process_mode = Node.PROCESS_MODE_DISABLED
			for i in 15:
				requester.request(from, _get_random_position(), _agent)
			await _wait(_is_engine_idle, "searches")
			pathfinder.process_mode = Node.PROCESS_MODE_INHERIT
			await _wait(func() -> bool: return state.count > 0 and requester.is_done(), "handlers: " + action)
			await process_frame
			var expected_count: int = {
				"request": 15 + 49, "cancel": 8, "terrain": 16, "leave": 2 }.get(action, 1)
			check(state.count == expected_count, "%d signals: %s" % [state.count, action])
			if action == "request":
				check(requester.max_count_in_frame == (15 if limit == 0 else limit),
					"%d signals in a frame while handlers request" % requester.max_count_in_frame)
			if action == "terrain":
				var cancelled_count := requester.results.values().filter(
					func(result: VoxelPathResult) -> bool: return result.get_status() == CANCELLED).size()
				check(cancelled_count == 14, "%d requests were cancelled by a new terrain" % cancelled_count)
			if is_instance_valid(pathfinder):
				check(action != "queue_free", "the pathfinder was not freed")
				pathfinder.free()
			# It holds the requester
			requester.handler = Callable()


## Changes everything a search uses while it runs. All requests get their signal, unless the pathfinder is gone.
func _test_changes(viewer: VoxelViewer) -> void:
	var actions: Array[String] = [
		"edit", "unload", "stream", "generator", "bake", "mesher", "terrain", "free terrain",
		"free pathfinder", "leave", "threads"]
	var terrain := _create_terrain()
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var cancelled_count := 0
	for i in _round_count * 2:
		if not is_instance_valid(terrain):
			terrain = _create_terrain()
		if not is_instance_valid(requester.pathfinder):
			requester = Requester.new(self, _create_pathfinder(terrain))
		requester.pathfinder.terrain = terrain
		if not await _wait_until_loaded(terrain):
			break
		_build_obstacles(terrain, 10)
		var action := actions[i % actions.size()]
		for j in 12:
			if j % 2 == 0:
				_request_long(requester)
			else:
				requester.request(_get_random_position(), _get_random_position(), _agent, j % 3)
		requester.pathfinder.max_threads = _rng.randi_range(0, 4)
		for j in _rng.randi_range(0, 3):
			await process_frame
		var ids := requester.pending.keys()
		var is_replaced := false
		match action:
			"edit":
				for j in 5:
					_build_obstacles(terrain, 5)
					await process_frame
			"unload":
				viewer.position = Vector3(1000, 0, 0)
				await process_frame
				await process_frame
				viewer.position = Vector3.ZERO
			"stream":
				terrain.stream = VoxelStreamMemory.new()
				is_replaced = true
			"generator":
				terrain.generator = _create_generator()
				is_replaced = true
			"bake":
				for j in 3:
					_library.bake()
			"mesher":
				var mesher := VoxelMesherBlocky.new()
				mesher.library = _library
				terrain.mesher = mesher
			"terrain":
				requester.pathfinder.terrain = null
				is_replaced = true
			"free terrain":
				# The last one. This waits for all tasks.
				terrain.free()
				is_replaced = true
			"free pathfinder":
				requester.pathfinder.free()
				requester.pending.clear()
			"leave":
				root.remove_child(requester.pathfinder)
				requester.pending.clear()
				root.add_child(requester.pathfinder)
			"threads":
				VoxelEngine.set_thread_count(VoxelEngine.get_thread_count())
		if not await _wait(requester.is_done, "requests after: " + action):
			break
		for id: int in ids:
			if requester.results.has(id):
				var is_cancelled: bool = requester.results[id].get_status() == CANCELLED
				check(is_cancelled == is_replaced, "wrong status after: " + action)
				cancelled_count += int(is_cancelled)
	check(cancelled_count > 0, "no request was cancelled by a change of the terrain")
	if is_instance_valid(terrain):
		terrain.free()
	if is_instance_valid(requester.pathfinder):
		requester.pathfinder.free()


## Each has its own requests
func _test_two_terrains(terrain: VoxelTerrain, other_terrain: VoxelTerrain) -> void:
	var requesters: Array[Requester] = [
		Requester.new(self, _create_pathfinder(terrain)), Requester.new(self, _create_pathfinder(other_terrain))]
	var expected: Array[Dictionary] = [{}, {}]
	for i in 5:
		for j in 2:
			expected[j].merge(_request_random(requesters[j], 20))
		await process_frame
	for requester in requesters:
		await _wait(requester.is_done, "two terrains")
	for j in 2:
		_check_results(requesters[j], expected[j])
		requesters[j].pathfinder.free()


## With one thread, and searches that never stop
func _test_streaming(viewer: VoxelViewer) -> void:
	var stream := VoxelStreamMemory.new()
	var terrain := _create_terrain()
	terrain.bounds = AABB(Vector3(-32, -16, -32), Vector3(512, 32, 64))
	terrain.stream = stream
	if not await _wait_until_loaded(terrain):
		return
	var requester := Requester.new(self, _create_pathfinder(terrain))
	var state := { stopped = false }
	requester.handler = func(_id: int, _result: VoxelPathResult) -> void:
		if not state.stopped:
			_request_long(requester)
	for i in 3:
		_request_long(requester)

	var vt := terrain.get_voxel_tool()
	vt.channel = CHANNEL
	var pos := Vector3i(3, 5, 3)
	vt.set_voxel(pos, HALF)
	var tracker := terrain.save_modified_blocks()
	await _wait(tracker.is_complete, "saving during searches")
	vt.set_voxel(pos, CUBE)
	# Saved when it is unloaded
	viewer.position = Vector3(300, 0, 0)
	await _wait(func() -> bool: return not terrain.has_data_block(Vector3i.ZERO), "unloading during searches")
	await _wait_until_loaded(terrain, AABB(Vector3(280, -16, -16), Vector3(32, 32, 32)))
	viewer.position = Vector3.ZERO
	await _wait_until_loaded(terrain)
	check(vt.get_voxel(pos) == CUBE, "a voxel was not saved during searches")
	check(requester.pending.size() == 3, "there were not enough searches")
	state.stopped = true
	await _wait(requester.is_done, "the last searches")
	requester.handler = Callable()
	requester.pathfinder.free()
	terrain.free()


## The second example of the class reference: agents that share a pathfinder, and drop paths after edits
func _test_example(terrain: VoxelTerrain) -> void:
	var page := FileAccess.get_file_as_string(ProjectSettings.globalize_path(DOC_PATH)).replace("\r\n", "\n")
	var script := GDScript.new()
	if page.get_slice_count("[codeblock]\n") > 2:
		script.source_code = page.get_slice("[codeblock]\n", 2).get_slice("[/codeblock]", 0).xml_unescape().dedent()
	if script.source_code.is_empty() or script.reload() != OK:
		check(false, "the example was not found or has errors")
		return
	var pathfinder := _create_pathfinder(terrain)
	var group := Node.new()
	group.set_script(script)
	group.set("pathfinder", pathfinder)
	root.add_child(group)
	var agents: Array[Node3D] = []
	for i in 20:
		agents.append(Node3D.new())
		agents[-1].position = Vector3(0.5, 3, 0.5)
		root.add_child(agents[-1])
	var paths: Dictionary = group.get("paths")
	var targets := {}
	for agent in agents:
		targets[agent] = _get_random_position()
		# Only the last request counts
		group.call("request", agent, _get_random_position())
		group.call("request", agent, targets[agent])
	check(pathfinder.get_pending_request_count() == agents.size(), "the example did not cancel old requests")
	await _wait(func() -> bool: return paths.size() == agents.size(), "the paths of the example")
	for agent in agents:
		var expected := pathfinder.find_path(agent.position, targets[agent], group.get("path_agent"))
		check(_is_same(paths[agent], expected), "the example has a wrong path")

	# An edit while requests are pending, and one in paths that are there already
	for agent: Node3D in agents.slice(0, 10):
		group.call("request", agent, targets[agent])
	var vt := terrain.get_voxel_tool()
	vt.channel = CHANNEL
	var box := AABB(Vector3(0, 0, 0), Vector3(2, 6, 2))
	vt.value = AIR if vt.get_voxel(Vector3i(0, 2, 0)) != AIR else CUBE
	vt.do_box(box.position, box.end - Vector3.ONE)
	group.call("on_edited", box)
	await _wait(func() -> bool:
		return pathfinder.get_pending_request_count() == 0 and paths.size() == agents.size(),
		"new paths of the example")
	for agent in agents:
		var expected := pathfinder.find_path(agent.position, targets[agent], group.get("path_agent"))
		if paths.has(agent) and paths[agent].get_path_box().intersects(box):
			check(_is_same(paths[agent], expected), "the example kept a path that was edited")
	for agent in agents:
		agent.free()
	group.free()
	pathfinder.free()


func _run() -> void:
	_rng.seed = _seed
	_create_library()
	var viewer := VoxelViewer.new()
	root.add_child(viewer)

	for thread_count: int in [1, 4]:
		await _wait(_is_engine_idle, "no tasks")
		VoxelEngine.set_thread_count(thread_count)
		var terrain := _create_terrain()
		var other_terrain := _create_terrain()
		if not (await _wait_until_loaded(terrain) and await _wait_until_loaded(other_terrain)):
			break
		for built_terrain: VoxelTerrain in [terrain, other_terrain]:
			_build_obstacles(built_terrain)
			# Above all others, so that it can always be a start
			var vt := built_terrain.get_voxel_tool()
			vt.channel = CHANNEL
			vt.value = AIR
			vt.do_box(Vector3i(-1, 0, -1), Vector3i(2, 12, 2))
			vt.value = CUBE
			vt.do_box(Vector3i(0, 0, 0), Vector3i(1, 2, 1))

		await _test_missing(terrain)
		await _test_same_results(terrain, 500)
		await _test_order(terrain)
		await _test_busy_threads()
		await _test_low_priorities(terrain)
		await _test_max_threads(terrain)
		await _test_results_per_frame(terrain)
		await _test_cancelling(terrain)
		await _test_handlers(terrain, other_terrain)
		await _test_two_terrains(terrain, other_terrain)
		await _test_example(terrain)
		terrain.free()
		other_terrain.free()
		await _test_changes(viewer)
		await _test_streaming(viewer)
		print("%d threads: done after %.1f s" % [thread_count, (Time.get_ticks_msec() - _start_msec) / 1000.0])

	viewer.free()
	await process_frame
	if _failed:
		quit(1)
		return
	print("Path search test passed")
	quit(0)
