extends SceneTree
## Measures how long setting one voxel of a VoxelVolume takes on the main thread (fork addition, see FORK.md), in
## volumes of several sizes and shapes. Checks no times. Exits with 1 if an edit did not do what it should measure.
##   godot --headless --path project -s res://tests/voxel_volume_bench.gd [-- --edits=N]

const STONE := 1
const WOOD := 2
const AIR := 0
const BLOCK_SIZE := 16


var _edit_count := 2000
var _failed := false
var _signal_count := 0
var _volume: VoxelVolume
var _tool: VoxelTool


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--edits="):
			_edit_count = maxi(1, int(arg.get_slice("=", 1)))
	_run.call_deferred()


func _run() -> void:
	# The first edits are slower, because memory is not reserved yet
	_measure_volume("", _get_solid_positions(500), false)
	print("Microseconds for one voxel: mean, 99th percentile, slowest of ", _edit_count)
	for count: int in [500, 5000]:
		_measure_volume("%d voxels, solid" % count, _get_solid_positions(count), true)
		_measure_volume("%d voxels, each in its own block" % count, _get_scattered_positions(count), true)
	if _failed:
		print("Voxel volume benchmark FAILED")
	quit(1 if _failed else 0)


## The voxels nearest to the origin
func _get_solid_positions(count: int) -> Array[Vector3i]:
	var positions: Array[Vector3i] = []
	var r := 12
	for z in range(-r, r + 1):
		for x in range(-r, r + 1):
			for y in range(-r, r + 1):
				positions.append(Vector3i(x, y, z))
	positions.sort_custom(func(a: Vector3i, b: Vector3i) -> bool: return a.length_squared() < b.length_squared())
	return positions.slice(0, count)


## The worst case for finding the used box again, which looks at all blocks
func _get_scattered_positions(count: int) -> Array[Vector3i]:
	var positions: Array[Vector3i] = []
	var side := ceili(pow(count, 1.0 / 3.0))
	for i in count:
		@warning_ignore("integer_division")
		var block := Vector3i(i % side, i / side % side, i / (side * side)) - Vector3i.ONE * (side / 2)
		positions.append(block * BLOCK_SIZE + Vector3i(8, 8, 8))
	return positions


func _measure_volume(title: String, positions: Array[Vector3i], with_output: bool) -> void:
	_volume = VoxelVolume.new()
	_volume.max_size = 1024
	_tool = _volume.get_voxel_tool()
	_tool.channel = VoxelBuffer.CHANNEL_TYPE
	for pos in positions:
		_tool.set_voxel(pos, STONE)
	_check(_volume.get_voxel_count() == positions.size(), "wrong number of voxels")
	process_frame.emit()

	var box := _volume.get_used_box()
	# Not at the border, so that removing it leaves the box as it is
	var inside := positions[0]
	for pos in positions:
		if box.grow(-1).encloses(AABB(pos, Vector3.ONE)):
			inside = pos
			break
	# The next voxel in the same block, and one in a block that doesn't exist yet
	var outside := Vector3i(box.end.x as int, inside.y, inside.z)
	var far_outside := outside + Vector3i(BLOCK_SIZE, 0, 0)

	if with_output:
		print(title, ", ", "used box ", box.size)
	for signals: bool in [false, true]:
		if signals:
			_volume.changed.connect(func(_box: AABB) -> void: _signal_count += 1)
		var suffix := ", and the signal" if signals else ""
		var results := {
			"replace": _measure(inside, STONE, WOOD, signals),
			"remove": _measure(inside, STONE, AIR, signals),
			"place": _measure(inside, AIR, STONE, signals),
			"place, box grows": _measure(outside, AIR, STONE, signals),
			"remove, box shrinks": _measure(outside, STONE, AIR, signals),
			"place, new block": _measure(far_outside, AIR, STONE, signals),
			"remove, block goes": _measure(far_outside, STONE, AIR, signals),
		}
		# The last measurements leave what was there before each edit
		_tool.set_voxel(inside, STONE)
		_tool.set_voxel(outside, AIR)
		_tool.set_voxel(far_outside, AIR)
		process_frame.emit()
		_check(_volume.get_used_box() == box, "wrong box after the edits")
		_check(_volume.get_voxel_count() == positions.size(), "wrong number of voxels after the edits")
		if with_output:
			for name: String in results:
				print("  %-40s %s" % [name + suffix, results[name]])
	_volume.free()


## Each edit turns one voxel from a value into another, and is undone without measuring that
func _measure(pos: Vector3i, from: int, to: int, with_signal: bool) -> String:
	var times := PackedInt64Array()
	_tool.set_voxel(pos, from)
	process_frame.emit()
	_signal_count = 0
	for i in _edit_count:
		var start := Time.get_ticks_usec()
		_tool.set_voxel(pos, to)
		if with_signal:
			# This is what the engine does once per frame
			process_frame.emit()
		times.append(Time.get_ticks_usec() - start)
		if i == 0:
			_check(_tool.get_voxel(pos) == to, "the voxel was not set")
		_tool.set_voxel(pos, from)
		process_frame.emit()
	if with_signal:
		_check(_signal_count == 2 * _edit_count, "wrong number of signals")
	times.sort()
	var sum := 0
	for time in times:
		sum += time
	@warning_ignore("integer_division")
	return "%7.2f %5d %5d" % [float(sum) / times.size(), times[times.size() * 99 / 100], times[-1]]


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", what)
