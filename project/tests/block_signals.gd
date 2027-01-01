extends SceneTree
## Block signals test (fork addition, see FORK.md): a VoxelTerrain that loads nothing by itself and gets its blocks from
## try_set_block_data, like a multiplayer client. Blocks are unloaded by moving the viewer away, then set again while
## their block_unloaded signal is still waiting. Checks that block_loaded and block_unloaded alternate for each block.
## Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/block_signals.gd

const VIEW_DISTANCE := 32
const FAR_AWAY := Vector3(10000, 0, 0)
## Blocks set by the test: -EXTENT to EXTENT - 1 on each axis, all in view from the origin.
const EXTENT := 2
const TIMEOUT_FRAMES := 1000

var _terrain: VoxelTerrain
var _viewer: VoxelViewer
## Data block position -> Array of "loaded" and "unloaded", in the order the signals came
var _events := {}
var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _on_event(bpos: Vector3i, event: String) -> void:
	if not _events.has(bpos):
		_events[bpos] = []
	_events[bpos].append(event)


func _set_block(bpos: Vector3i) -> bool:
	var buffer := VoxelBuffer.new()
	var size := _terrain.get_data_block_size()
	buffer.create(size, size, size)
	return _terrain.try_set_block_data(bpos, buffer)


func _check_events(bpos: Vector3i, expected: Array, what: String) -> void:
	var events: Array = _events.get(bpos, [])
	_check(events == expected, "%s: signals of block %s are %s, expected %s" % [what, bpos, events, expected])


## Waits until `condition` returns true. Returns false on timeout.
func _wait_until(condition: Callable, what: String) -> bool:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return true
		await process_frame
	_check(false, "timed out waiting until " + what)
	return false


func _test() -> void:
	var blocks: Array[Vector3i] = []
	for z in range(-EXTENT, EXTENT):
		for y in range(-EXTENT, EXTENT):
			for x in range(-EXTENT, EXTENT):
				blocks.append(Vector3i(x, y, z))
	var first := blocks[0]

	# New blocks
	if not await _wait_until(func() -> bool: return _set_block(first), "the viewer is in range"):
		return
	for bpos in blocks.slice(1):
		_check(_set_block(bpos), "block %s is in range" % bpos)
	for bpos in blocks:
		_check_events(bpos, ["loaded"], "new block")

	# Replacing the voxels of a loaded block is not a load
	_check(_set_block(first), "replaced block is in range")
	_check_events(first, ["loaded"], "replaced block")

	# Unload everything. Only one waiting block_unloaded is sent per frame (see _run), so most are still waiting when
	# the viewer is back.
	_viewer.position = FAR_AWAY
	if not await _wait_until(func() -> bool: return not _terrain.has_data_block(first), "blocks are unloaded"):
		return
	_viewer.position = Vector3()
	var last: Vector3i = blocks[-1]
	if not await _wait_until(func() -> bool: return _set_block(last), "the viewer is back in range"):
		return
	var waiting: Array[Vector3i] = []
	for bpos in blocks:
		if bpos != last and not _events.get(bpos, []).has("unloaded"):
			waiting.append(bpos)
	_check(not waiting.is_empty(), "some block_unloaded signals are still waiting")
	for bpos in blocks:
		if bpos != last:
			_check(not _terrain.has_data_block(bpos), "block %s is unloaded" % bpos)
			_check(_set_block(bpos), "block %s is in range again" % bpos)
	for bpos in blocks:
		_check_events(bpos, ["loaded", "unloaded", "loaded"], "block set again")

	# Nothing may come later for the blocks that were set again: more frames than there were signals waiting
	for i in blocks.size() * 2:
		await process_frame
	for bpos in blocks:
		_check(_terrain.has_data_block(bpos), "block %s is still loaded" % bpos)
		_check_events(bpos, ["loaded", "unloaded", "loaded"], "some frames later")


func _run() -> void:
	# Without time budget, exactly one waiting block_unloaded signal is sent per frame, whatever the machine's speed
	VoxelEngine.set_main_thread_time_budget_usec(0)

	_terrain = VoxelTerrain.new()
	_terrain.automatic_loading_enabled = false
	_terrain.max_view_distance = VIEW_DISTANCE
	_terrain.block_loaded.connect(_on_event.bind("loaded"))
	_terrain.block_unloaded.connect(_on_event.bind("unloaded"))
	root.add_child(_terrain)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = VIEW_DISTANCE
	root.add_child(_viewer)

	await _test()

	print("BLOCK SIGNALS ", "FAILED" if _failed else "OK")
	quit(1 if _failed else 0)
