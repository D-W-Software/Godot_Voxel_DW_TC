extends SceneTree
## Measures how long the main thread needs to find, lift, check and place 10,000 voxels (fork addition, see FORK.md):
## as a compact box, as a line that is scattered over many blocks, and as thin diagonal stairs, whose box is almost as
## large as possible. The terrain has meshes, and light if asked for. Prints the median, smallest and largest time.
## Checks that the voxels come back, but no times. Exits with 1 if a result is wrong.
##   godot --headless --path project -s res://tests/lift_voxels_bench.gd [-- --samples=N] [--light] [--shape=NAME]

const TIMEOUT_FRAMES := 100000
const COUNT := 10000
const WOOD := 1
## One of that many voxels has metadata
const METADATA_STEP := 100

var _failed := false
var _sample_count := 21
var _light := false
var _terrain: VoxelTerrain
var _tool: VoxelToolTerrain
var _viewer: VoxelViewer


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> bool:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)
	return condition


func _is_idle() -> bool:
	for count: int in VoxelEngine.get_stats().tasks.values():
		if count > 0:
			return false
	var s := _terrain.get_statistics()
	return (_terrain.is_area_meshed(_terrain.bounds) and s.light_unlit_blocks == 0 and s.light_queued_blocks == 0
		and s.light_tasks_running == 0)


## Waits until meshes and light are up to date. Returns the longest time between two frames, and how long all took, in
## microseconds.
func _settle() -> Vector2i:
	var begin := Time.get_ticks_usec()
	var last_busy := begin
	var longest := 0
	var quiet := 0
	for i in TIMEOUT_FRAMES:
		var time := Time.get_ticks_usec()
		await process_frame
		longest = maxi(longest, Time.get_ticks_usec() - time)
		if _is_idle():
			quiet += 1
		else:
			quiet = 0
			last_busy = Time.get_ticks_usec()
		if quiet == 4:
			return Vector2i(longest, last_busy - begin)
	_check(false, "the terrain did not get ready")
	return Vector2i(longest, last_busy - begin)


## Starts with a new, empty terrain that is loaded from 0 to `size`
func _create_world(size: Vector3i) -> void:
	if _terrain != null:
		_terrain.free()
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = WOOD
	generator.height = -100000.0
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = _light
	_terrain = VoxelTerrain.new()
	_terrain.mesher = mesher
	_terrain.light_enabled = _light
	_terrain.generate_collisions = false
	_terrain.generator = generator
	_terrain.bounds = AABB(Vector3(), size)
	_terrain.max_view_distance = 512
	_viewer.position = size / 2
	root.add_child(_terrain)
	_tool = _terrain.get_voxel_tool()
	_tool.channel = VoxelBuffer.CHANNEL_TYPE
	await _settle()


func _get_box() -> Array[Vector3i]:
	var positions: Array[Vector3i] = []
	for z in 20:
		for x in 25:
			for y in 20:
				positions.append(Vector3i(20 + x, 20 + y, 20 + z))
	return positions


## Goes back and forth in rows that are 32 voxels apart
func _get_line(size: Vector3i) -> Array[Vector3i]:
	var positions: Array[Vector3i] = []
	var position := Vector3i(0, 16, 16)
	var direction := Vector3i(1, 0, 0)
	var column_direction := 1
	while positions.size() < COUNT:
		positions.append(position)
		var next := position + direction
		if next.x >= 0 and next.x < size.x:
			position = next
			continue
		var step := Vector3i(0, 0, column_direction)
		if position.z + 32 * column_direction >= size.z or position.z + 32 * column_direction < 0:
			step = Vector3i(0, 1, 0)
			column_direction = -column_direction
		for i in 32:
			position += step
			if i < 31 and positions.size() < COUNT:
				positions.append(position)
		direction = -direction
	return positions


## Stairs along all three axes, which are reflected near the sides of the world
func _get_stairs(size: Vector3i) -> Array[Vector3i]:
	var positions: Array[Vector3i] = []
	var known := {}
	var position := Vector3i(0, 40, 90)
	var direction := Vector3i(1, 1, 1)
	# Different for each axis, or the stairs would soon come back to where they began
	var last := size - Vector3i(1, 4, 9)
	var axis := 0
	while positions.size() < COUNT:
		if not known.has(position):
			known[position] = true
			positions.append(position)
		if position[axis] + direction[axis] < 0 or position[axis] + direction[axis] > last[axis]:
			direction[axis] = -direction[axis]
		position[axis] += direction[axis]
		axis = (axis + 1) % 3
	return positions


func _print_times(what: String, times: PackedInt64Array) -> void:
	times.sort()
	print("  %-30s %8.3f ms (%.3f to %.3f)" % [what, times[times.size() / 2] / 1000.0, times[0] / 1000.0,
		times[times.size() - 1] / 1000.0])


func _measure(what: String, size: Vector3i, positions: Array[Vector3i]) -> void:
	await _create_world(size)
	_tool.value = WOOD
	for i in positions.size():
		_tool.do_point(positions[i])
		if i % METADATA_STEP == 0:
			_tool.set_voxel_metadata(positions[i], i)
	await _settle()

	var rules := VoxelConnectionRules.new()
	rules.set_voxel(WOOD)
	var find_times := PackedInt64Array()
	var lift_times := PackedInt64Array()
	var lift_frames := PackedInt64Array()
	var lift_updates := PackedInt64Array()
	var check_times := PackedInt64Array()
	var place_times := PackedInt64Array()
	var place_frames := PackedInt64Array()
	var place_updates := PackedInt64Array()
	var box_size := Vector3i()
	for sample in _sample_count:
		var time := Time.get_ticks_usec()
		var found := _tool.find_connected_voxels(positions[0], rules, COUNT)
		find_times.append(Time.get_ticks_usec() - time)
		_check(found.is_finished() and found.get_voxel_count() == COUNT, "%s: %d voxels found, status %d" % [
			what, found.get_voxel_count(), found.get_status()])
		box_size = found.get_box_size()

		time = Time.get_ticks_usec()
		var lifted := _tool.lift_connected_voxels(found)
		lift_times.append(Time.get_ticks_usec() - time)
		if not _check(lifted.is_ok(), "%s: lifting, status %d" % [what, lifted.get_status()]):
			return
		_check(_tool.get_voxel(positions[COUNT / 2]) == 0, "%s: a voxel was not lifted" % what)
		var update := await _settle()
		lift_frames.append(update.x)
		lift_updates.append(update.y)

		time = Time.get_ticks_usec()
		var checked := _tool.check_place_voxels(lifted.get_box_position(), lifted.get_buffer())
		check_times.append(Time.get_ticks_usec() - time)
		_check(checked.is_ok(), "%s: checking, status %d" % [what, checked.get_status()])

		time = Time.get_ticks_usec()
		var placed := _tool.place_voxels(lifted.get_box_position(), lifted.get_buffer())
		place_times.append(Time.get_ticks_usec() - time)
		_check(placed.is_ok(), "%s: placing, status %d" % [what, placed.get_status()])
		update = await _settle()
		place_frames.append(update.x)
		place_updates.append(update.y)
	for i in range(0, COUNT, METADATA_STEP):
		_check(_tool.get_voxel_metadata(positions[i]) == i, "%s: metadata was lost" % what)

	var blocks := {}
	for position in positions:
		blocks[position / 16] = true
	print("%s: %d blocks, box %s" % [what, blocks.size(), box_size])
	_print_times("find_connected_voxels", find_times)
	_print_times("lift_connected_voxels", lift_times)
	_print_times("longest frame after it", lift_frames)
	_print_times("until all is updated", lift_updates)
	_print_times("check_place_voxels", check_times)
	_print_times("place_voxels", place_times)
	_print_times("longest frame after it", place_frames)
	_print_times("until all is updated", place_updates)


func _run() -> void:
	var shape := ""
	for argument in OS.get_cmdline_user_args():
		if argument.begins_with("--samples="):
			_sample_count = maxi(argument.get_slice("=", 1).to_int(), 1)
		elif argument.begins_with("--shape="):
			shape = argument.get_slice("=", 1)
		elif argument == "--light":
			_light = true
		else:
			_check(false, "unknown argument " + argument)
	_check(shape in ["", "box", "line", "stairs"], "unknown shape " + shape)
	# Without this, frames without a window take 6.9 ms at least
	OS.low_processor_usage_mode_sleep_usec = 0
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 512
	root.add_child(_viewer)

	print("%d voxels, light %s, median (smallest to largest) of %d" % [COUNT, "on" if _light else "off", _sample_count])
	if shape in ["", "box"]:
		await _measure("box", Vector3i(64, 64, 64), _get_box())
	if shape in ["", "line"]:
		var size := Vector3i(512, 160, 160)
		await _measure("line", size, _get_line(size))
	if shape in ["", "stairs"]:
		var size := Vector3i(400, 400, 400)
		await _measure("stairs", size, _get_stairs(size))
	quit(1 if _failed else 0)
