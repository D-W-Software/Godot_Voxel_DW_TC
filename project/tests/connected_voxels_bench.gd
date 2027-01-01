extends SceneTree
## Measures VoxelToolTerrain.find_connected_voxels (fork addition, see FORK.md) with 10,000 connected voxels in different
## shapes, with and without a callback, and reading the result. Prints the smallest, median and largest time on the main
## thread. Checks the number of voxels, but no times. Exits with 1 if a result is wrong.
##   godot --headless --path project -s res://tests/connected_voxels_bench.gd [-- --samples=N] [--8bit] [--largest]
## --largest: only the largest search that is possible, which needs about 1 GB of memory

const TIMEOUT_FRAMES := 20000
const NO_SIZE := Vector3i(-1, -1, -1)
const COUNT := 10000
const BLOCK := 16
const WOOD := 1
const STONE := 2
const ORE := 3

var _failed := false
var _sample_count := 31
var _8_bit := false
var _terrain: VoxelTerrain
var _tool: VoxelToolTerrain
var _viewer: VoxelViewer
var _call_count := 0


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


## Starts with a new terrain that is loaded from 0 to `size`, filled with one value
func _create_world(size: Vector3i, value: int) -> bool:
	if _terrain != null:
		_terrain.free()
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = value
	generator.height = 100000.0 if value != 0 else -100000.0
	_terrain = VoxelTerrain.new()
	if _8_bit:
		var format := VoxelFormat.new()
		format.set_channel_depth(VoxelBuffer.CHANNEL_TYPE, VoxelBuffer.DEPTH_8_BIT)
		_terrain.format = format
	_terrain.generator = generator
	_terrain.bounds = AABB(Vector3(), size)
	_terrain.max_view_distance = 512
	_viewer.position = size / 2
	root.add_child(_terrain)
	_tool = _terrain.get_voxel_tool()
	_tool.channel = VoxelBuffer.CHANNEL_TYPE
	for i in TIMEOUT_FRAMES:
		if _tool.is_area_editable(AABB(Vector3(), size)):
			return true
		await process_frame
	_check(false, "the terrain did not load")
	return false


func _fill(from: Vector3i, to: Vector3i, value: int) -> void:
	_tool.value = value
	_tool.do_box(from, to)


## Puts a voxel that doesn't belong into each block, so no block has the same value everywhere
func _clutter(size: Vector3i) -> void:
	_tool.value = ORE
	for z in range(7, size.z, BLOCK):
		for x in range(7, size.x, BLOCK):
			for y in range(7, size.y, BLOCK):
				_tool.do_point(Vector3i(x, y, z))


func _print_times(what: String, times: PackedInt64Array) -> void:
	times.sort()
	print("  %-44s %8.3f ms (%.3f to %.3f)" % [what, times[times.size() / 2] / 1000.0, times[0] / 1000.0,
		times[times.size() - 1] / 1000.0])


func _measure(what: String, start: Vector3i, rules: VoxelConnectionRules, limit: int, status: int, count: int,
		callback := Callable()) -> VoxelConnectionResult:
	var times := PackedInt64Array()
	var result: VoxelConnectionResult
	for i in _sample_count:
		_call_count = 0
		var time := Time.get_ticks_usec()
		result = _tool.find_connected_voxels(start, rules, limit, NO_SIZE, -1, callback)
		times.append(Time.get_ticks_usec() - time)
	_print_times(what, times)
	_check(result.get_status() == status, "%s: status %d" % [what, result.get_status()])
	_check(result.get_voxel_count() == count, "%s: %d voxels" % [what, result.get_voxel_count()])
	if callback.is_valid():
		print("    %d calls, %.3f microseconds each" % [_call_count, float(times[times.size() / 2]) / _call_count])
	return result


func _find_with_script(start: Vector3i) -> int:
	var distances := {start: 0}
	var queue: Array[Vector3i] = [start]
	var sides: Array[Vector3i] = [Vector3i.LEFT, Vector3i.RIGHT, Vector3i.DOWN, Vector3i.UP, Vector3i.FORWARD,
		Vector3i.BACK]
	var i := 0
	while i < queue.size():
		var position := queue[i]
		i += 1
		for side in sides:
			var next := position + side
			if not distances.has(next) and _tool.get_voxel(next) == WOOD:
				distances[next] = distances[position] + 1
				queue.append(next)
	return queue.size()


func _measure_solid(rules: VoxelConnectionRules) -> void:
	if not await _create_world(Vector3i(64, 64, 64), 0):
		return
	_fill(Vector3i(20, 20, 20), Vector3i(44, 39, 39), WOOD)
	var start := Vector3i(32, 20, 30)
	var result := _measure("solid box", start, rules, COUNT, VoxelConnectionResult.STATUS_FINISHED, COUNT)

	var times := PackedInt64Array()
	for i in _sample_count:
		var time := Time.get_ticks_usec()
		var positions := result.get_positions()
		var distances := result.get_distances()
		var ids := result.get_ids()
		times.append(Time.get_ticks_usec() - time)
		_check(positions.size() == COUNT and distances.size() == COUNT and ids.size() == COUNT, "sizes of arrays")
	_print_times("get positions, distances and IDs as arrays", times)
	times.clear()
	for i in _sample_count:
		var time := Time.get_ticks_usec()
		for j in result.get_voxel_count():
			result.get_position(j)
		times.append(Time.get_ticks_usec() - time)
	_print_times("get_position for each voxel", times)
	times.clear()
	for i in 5:
		var time := Time.get_ticks_usec()
		_check(_find_with_script(start) == COUNT, "the script found a wrong number of voxels")
		times.append(Time.get_ticks_usec() - time)
	_print_times("the same search as a script", times)

	var accepts := func(_from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> bool:
		_call_count += 1
		return true
	_measure("with a callback that accepts all", start, rules, COUNT, VoxelConnectionResult.STATUS_FINISHED, COUNT,
		accepts)


## One long line that goes back and forth. It lies in a corner of the blocks it passes, so the search also needs the
## blocks beside them: about 5 blocks for 16 voxels.
func _measure_thin(rules: VoxelConnectionRules) -> void:
	var size := Vector3i(512, 160, 160)
	if not await _create_world(size, 0):
		return
	_clutter(size)
	var line_count := 20
	var previous := Vector3i()
	var left := COUNT
	for i in line_count:
		var row := i / 4
		var column := i % 4 if row % 2 == 0 else 3 - i % 4
		var line := Vector3i(0, 16 + row * 32, 16 + column * 32)
		if i > 0:
			var x := 511 if i % 2 == 1 else 0
			var from := Vector3i(x, previous.y, previous.z)
			var to := Vector3i(x, line.y, line.z)
			_fill(Vector3i(x, mini(from.y, to.y), mini(from.z, to.z)),
				Vector3i(x, maxi(from.y, to.y), maxi(from.z, to.z)), WOOD)
			left -= 31
		_fill(line, line + Vector3i(511, 0, 0), WOOD)
		left -= 512
		previous = line
	_measure("one long line, over many blocks", Vector3i(0, 16, 16), rules, COUNT,
		VoxelConnectionResult.STATUS_LIMIT_VOXEL_COUNT, COUNT)


## Thin beams in all directions, in solid stone. Most neighbors are refused.
func _measure_beams(rules: VoxelConnectionRules, callback_rules: VoxelConnectionRules) -> void:
	var size := Vector3i(128, 128, 128)
	if not await _create_world(size, STONE):
		return
	for a in range(4, 128, 16):
		for b in range(4, 128, 16):
			_fill(Vector3i(0, a, b), Vector3i(127, a, b), WOOD)
			_fill(Vector3i(a, 0, b), Vector3i(a, 127, b), WOOD)
			_fill(Vector3i(a, b, 0), Vector3i(a, b, 127), WOOD)
	_measure("beams, other group around them", Vector3i(68, 68, 68), rules, COUNT,
		VoxelConnectionResult.STATUS_LIMIT_VOXEL_COUNT, COUNT)
	var refuses := func(_from: Vector3i, _from_id: int, _to: Vector3i, to_id: int) -> bool:
		_call_count += 1
		return to_id == WOOD
	_measure("beams, a callback refuses what is around", Vector3i(68, 68, 68), callback_rules, COUNT,
		VoxelConnectionResult.STATUS_LIMIT_VOXEL_COUNT, COUNT, refuses)


## Hills with caves
func _measure_natural(rules: VoxelConnectionRules) -> void:
	var size := Vector3i(128, 64, 128)
	if not await _create_world(size, 0):
		return
	var hills := FastNoiseLite.new()
	hills.seed = 11
	hills.frequency = 1.0 / 96.0
	var caves := FastNoiseLite.new()
	caves.seed = 12
	caves.frequency = 1.0 / 24.0
	var more_caves: FastNoiseLite = caves.duplicate()
	more_caves.seed = 13
	var buffer := VoxelBuffer.new()
	buffer.set_channel_depth(VoxelBuffer.CHANNEL_TYPE, VoxelBuffer.DEPTH_8_BIT if _8_bit else VoxelBuffer.DEPTH_16_BIT)
	buffer.create(size.x, size.y, size.z)
	for z in size.z:
		for x in size.x:
			var height := int(32.0 + 24.0 * hills.get_noise_2d(x, z))
			for y in height:
				# Tunnels are where both are near 0
				if maxf(absf(caves.get_noise_3d(x, y, z)), absf(more_caves.get_noise_3d(x, y, z))) > 0.12:
					buffer.set_voxel(WOOD if y == height - 1 else STONE, x, y, z, VoxelBuffer.CHANNEL_TYPE)
	_tool.paste(Vector3i(), buffer, 1 << VoxelBuffer.CHANNEL_TYPE)
	var start := Vector3i(64, 0, 64)
	# Some parts are small
	while start.x < size.x - 1 and _tool.find_connected_voxels(start, rules, COUNT).is_finished():
		start.x += 1
	_measure("hills with caves", start, rules, COUNT, VoxelConnectionResult.STATUS_LIMIT_VOXEL_COUNT, COUNT)


func _measure_largest(rules: VoxelConnectionRules) -> void:
	if not await _create_world(Vector3i(256, 256, 256), WOOD):
		return
	var memory := OS.get_static_memory_usage()
	_sample_count = 3
	var count := 256 * 256 * 256
	var result := _measure("16,777,216 voxels", Vector3i(128, 128, 128), rules, count,
		VoxelConnectionResult.STATUS_FINISHED, count)
	print("  memory: result %.1f MB, peak %.1f MB" % [
		(OS.get_static_memory_usage() - memory) / 1048576.0, (OS.get_static_memory_peak_usage() - memory) / 1048576.0])
	_check(result.get_distance(count - 1) == 3 * 128, "wrong largest distance")


func _run() -> void:
	var largest := false
	for argument in OS.get_cmdline_user_args():
		if argument.begins_with("--samples="):
			_sample_count = maxi(argument.get_slice("=", 1).to_int(), 1)
		elif argument == "--8bit":
			_8_bit = true
		elif argument == "--largest":
			largest = true
		else:
			_check(false, "unknown argument " + argument)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 512
	root.add_child(_viewer)

	var wood := VoxelConnectionRules.new()
	wood.set_voxel(WOOD)
	var groups := VoxelConnectionRules.new()
	groups.set_voxel(WOOD)
	groups.set_voxel(STONE, VoxelConnectionRules.SIDE_ALL, 1)
	var both := VoxelConnectionRules.new()
	both.set_voxels([WOOD, STONE])

	if largest:
		await _measure_largest(wood)
	else:
		print("%d connected voxels, %s, median (smallest to largest) of %d" % [
			COUNT, "8 bit" if _8_bit else "16 bit", _sample_count])
		await _measure_solid(wood)
		await _measure_thin(wood)
		await _measure_beams(groups, both)
		await _measure_natural(both)
	quit(1 if _failed else 0)
