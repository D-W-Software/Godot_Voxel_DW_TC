extends SceneTree
## Benchmark of VoxelBoxMover on a blocky VoxelTerrain that is loading (fork addition, see FORK.md "Box mover
## benchmark"). 200 boxes walk over new ground while a viewer flies in a straight line, with light on. Without
## `--move-boxes` it only uses `get_motion`, so it also runs with older builds. Works with --headless.
##   godot --headless --path project -s res://tests/box_mover_bench.gd -- [options]
## Options: --view N (160), --fly-seconds S (20), --boxes N (200), --no-light, --move-boxes (moves all boxes with one
## call of `move_boxes`)
##
## Prints the longest frame and what took time in it, and the longest and average time of the moves of all boxes in a
## frame.

const BOUNDS_MIN_Y := -128
const BOUNDS_MAX_Y := 192
const SETTLE_FRAMES := 30
const FLY_SPEED := 40.0
const WALK_SPEED := 5.0
const GRAVITY := 20.0
const BOX := AABB(Vector3(-0.3, -0.9, -0.3), Vector3(0.6, 1.8, 0.6))
## Boxes further than this behind the viewer are placed ahead of it again
const MAX_DISTANCE_BEHIND := 48.0
## Placing a box searches the ground from the top of the terrain, so only a few are placed in each frame
const MAX_PLACED_PER_FRAME := 4

var _view := 160
var _fly_seconds := 20.0
var _box_count := 200
var _light := true
var _use_move_boxes := false

var _terrain: VoxelTerrain
var _viewer: VoxelViewer
var _tool: VoxelTool
var _before: ProcessProbe
var _after: ProcessProbe
var _mover := VoxelBoxMover.new()
var _positions := PackedVector3Array()
var _velocities := PackedVector3Array()
## 0 if the box has to be placed
var _placed := PackedByteArray()
var _random_generators: Array[RandomNumberGenerator] = []
## `VoxelBoxMoveBatch`, which older builds don't have
var _batch: Variant
var _motions := PackedVector3Array()
var _size_of_boxes := PackedVector3Array([BOX.position, BOX.size])
## Time of the calls of `move_boxes`, without the script around them
var _calls_usec := 0


## Adds light emitters (type 2) and partly transparent blobs (type 3) to some blocks of another generator.
class DecoratedGenerator extends VoxelGeneratorScript:
	var inner: VoxelGenerator

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		inner.generate_block(out_buffer, origin, lod)
		if out_buffer.is_uniform(VoxelBuffer.CHANNEL_TYPE):
			return
		var h := hash(origin)
		if h % 4 == 0:
			out_buffer.set_voxel(2, (h >> 4) & 15, (h >> 8) & 15, (h >> 12) & 15, VoxelBuffer.CHANNEL_TYPE)
		elif h % 4 == 1:
			var p := Vector3i((h >> 4) & 7, (h >> 8) & 7, (h >> 12) & 7)
			out_buffer.fill_area(3, p, p + Vector3i(6, 5, 6), VoxelBuffer.CHANNEL_TYPE)


## Records the time at which nodes of a process priority run, to measure what runs between two of them.
class ProcessProbe extends Node:
	var last_usec := 0

	func _process(_delta: float) -> void:
		last_usec = Time.get_ticks_usec()


func _initialize() -> void:
	var args := OS.get_cmdline_user_args()
	for i in args.size():
		match args[i]:
			"--view":
				_view = int(args[i + 1])
			"--fly-seconds":
				_fly_seconds = float(args[i + 1])
			"--boxes":
				_box_count = int(args[i + 1])
			"--no-light":
				_light = false
			"--move-boxes":
				_use_move_boxes = true
	_run.call_deferred()


func _run() -> void:
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0
	# Without a window, Godot sleeps in each frame
	OS.low_processor_usage_mode = false
	OS.low_processor_usage_mode_sleep_usec = 1
	_build_scene()
	print("BENCH view %d, boxes %d, light %s, flight %.0f s, %s" % [
		_view, _box_count, _light, _fly_seconds, "move_boxes" if _use_move_boxes else "get_motion"])
	if _use_move_boxes:
		_batch = ClassDB.instantiate("VoxelBoxMoveBatch")
		if _batch == null:
			push_error("This build has no move_boxes")
			quit(1)
			return

	if not await _wait_loaded(20000):
		push_error("The terrain did not finish loading in time")
		quit(1)
		return

	for i in _box_count:
		var rng := RandomNumberGenerator.new()
		rng.seed = 1000 + i
		_random_generators.append(rng)
	_positions.resize(_box_count)
	_velocities.resize(_box_count)
	_placed.resize(_box_count)
	_motions.resize(_box_count)
	for i in _box_count:
		for attempt in 20:
			if _place(i):
				break

	await _fly()
	quit(0)


func _build_scene() -> void:
	var models: Array[VoxelBlockyModel] = [VoxelBlockyModelEmpty.new()]
	# Stone, lamps and leaves
	for opacity: int in [15, 15, 2]:
		var cube := VoxelBlockyModelCube.new()
		cube.collision_aabbs = [AABB(Vector3.ZERO, Vector3.ONE)]
		cube.set("light_opacity", opacity)
		models.append(cube)
	models[2].set("light_emission", 14)
	var library := VoxelBlockyLibrary.new()
	library.models = models
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.occlusion_enabled = true
	mesher.set("light_enabled", _light)

	var noise := FastNoiseLite.new()
	noise.seed = 31
	noise.frequency = 1.0 / 128.0
	noise.fractal_octaves = 4
	var inner := VoxelGeneratorNoise.new()
	inner.channel = VoxelBuffer.CHANNEL_TYPE
	inner.noise = noise
	inner.height_start = -96
	inner.height_range = 224
	var generator := DecoratedGenerator.new()
	generator.inner = inner

	_terrain = VoxelTerrain.new()
	_terrain.mesher = mesher
	_terrain.generator = generator
	_terrain.max_view_distance = _view
	_terrain.generate_collisions = false
	_terrain.bounds = AABB(Vector3(-1.0e8, BOUNDS_MIN_Y, -1.0e8), Vector3(2.0e8, BOUNDS_MAX_Y - BOUNDS_MIN_Y, 2.0e8))
	_terrain.set("light_enabled", _light)

	_before = ProcessProbe.new()
	_before.process_priority = -1000
	_after = ProcessProbe.new()
	_after.process_priority = 1000
	root.add_child(_before)
	root.add_child(_terrain)
	root.add_child(_after)

	_viewer = VoxelViewer.new()
	_viewer.view_distance = _view
	_viewer.requires_collisions = false
	_viewer.position = Vector3(8.5, 32.5, 8.5)
	root.add_child(_viewer)

	_tool = _terrain.get_voxel_tool()


func _pending_tasks() -> int:
	var tasks: Dictionary = VoxelEngine.get_stats().tasks
	var n := 0
	for k: String in tasks:
		n += int(tasks[k])
	return n


func _wait_loaded(max_msec: int) -> bool:
	var idle := 0
	var t0 := Time.get_ticks_msec()
	while idle < SETTLE_FRAMES:
		if Time.get_ticks_msec() - t0 > max_msec:
			return false
		await process_frame
		idle = idle + 1 if _pending_tasks() == 0 else 0
	print("loaded in %d ms" % (Time.get_ticks_msec() - t0))
	return true


## Puts a box on loaded ground ahead of the viewer. Returns false if there is none at the chosen place.
func _place(i: int) -> bool:
	var rng := _random_generators[i]
	var ahead := rng.randf_range(0.1, 0.75) * _view
	var side := rng.randf_range(-0.5, 0.5) * _view
	var angle := rng.randf_range(-PI, PI)
	var top := minf(BOUNDS_MAX_Y - 2.0, _viewer.position.y + _view * 0.6)
	var bottom := maxf(BOUNDS_MIN_Y, _viewer.position.y - _view * 0.6)
	var pos := Vector3(_viewer.position.x - ahead, top, _viewer.position.z + side)
	_placed[i] = 0
	if not _tool.is_area_editable(AABB(Vector3(pos.x - 1.0, bottom, pos.z - 1.0), Vector3(2.0, top - bottom, 2.0))):
		return false
	pos += _mover.get_motion(pos, Vector3(0.0, bottom - top, 0.0), BOX, _terrain)
	if pos.y < bottom + 1.0:
		return false
	_positions[i] = pos
	_velocities[i] = Vector3(cos(angle) * WALK_SPEED, 0.0, sin(angle) * WALK_SPEED)
	_placed[i] = 1
	return true


func _move_boxes(delta: float) -> void:
	for i in _box_count:
		if _placed[i] == 0:
			continue
		var velocity := _velocities[i]
		velocity.y -= GRAVITY * delta
		var motion := _mover.get_motion(_positions[i], velocity * delta, BOX, _terrain)
		_positions[i] += motion
		if absf(motion.y - velocity.y * delta) > 0.0001:
			# On the ground
			velocity.y = 0.0
		_velocities[i] = velocity


## Does the same as `_move_boxes`, with one call
func _move_boxes_at_once(delta: float) -> void:
	for i in _box_count:
		if _placed[i] == 0:
			_motions[i] = Vector3.ZERO
			continue
		var velocity := _velocities[i]
		velocity.y -= GRAVITY * delta
		_velocities[i] = velocity
		_motions[i] = velocity * delta

	var t := Time.get_ticks_usec()
	# Not typed, so the script also compiles with older builds
	var mover: Variant = _mover
	mover.move_boxes(_positions, _motions, _size_of_boxes, _terrain, _batch)
	_calls_usec += Time.get_ticks_usec() - t

	var results: PackedVector3Array = _batch.get_motions()
	for i in _box_count:
		if _placed[i] == 0:
			continue
		var motion := results[i]
		_positions[i] += motion
		if absf(motion.y - _motions[i].y) > 0.0001:
			# On the ground
			_velocities[i].y = 0.0


func _fly() -> void:
	_mover.set_step_climbing_enabled(true)
	_mover.set_max_step_height(1.1)

	var start := _viewer.position
	var frame_times := PackedInt64Array()
	var moves_sum := 0
	var moves_max := 0
	var moved_sum := 0
	var replaced := 0
	var longest := 0
	var longest_text := ""
	var next_box := 0

	await process_frame
	var t_start := Time.get_ticks_usec()
	var t_prev := t_start
	var delta := 0.0
	while true:
		var now := Time.get_ticks_usec()
		var t := (now - t_start) / 1000000.0
		if t > _fly_seconds:
			break
		_viewer.position = start + Vector3(-FLY_SPEED * t, 0, 0)

		# Place boxes that are too far behind, or that fell out of the terrain
		var attempts := 0
		for j in _box_count:
			if attempts >= MAX_PLACED_PER_FRAME:
				break
			var i := next_box
			next_box = (next_box + 1) % _box_count
			var pos := _positions[i]
			if _placed[i] == 0 or pos.x > _viewer.position.x + MAX_DISTANCE_BEHIND or pos.y < BOUNDS_MIN_Y:
				attempts += 1
				if _place(i):
					replaced += 1
		var t_placed := Time.get_ticks_usec()
		if _use_move_boxes:
			_move_boxes_at_once(delta)
		else:
			_move_boxes(delta)
		var moves_time := Time.get_ticks_usec() - t_placed
		moves_sum += moves_time
		moves_max = maxi(moves_max, moves_time)
		moved_sum += _placed.count(1)

		await process_frame
		var t_end := Time.get_ticks_usec()
		var frame_time := t_end - t_prev
		t_prev = t_end
		delta = minf(frame_time / 1000000.0, 0.1)
		frame_times.append(frame_time)
		if frame_time > longest:
			longest = frame_time
			longest_text = "moves %.2f, placing boxes %.2f, terrain process %.2f" % [
				moves_time / 1000.0, (t_placed - now) / 1000.0, (_after.last_usec - _before.last_usec) / 1000.0]

	var frames := frame_times.size()
	frame_times.sort()
	print("frames %d, boxes moved a frame %.1f, boxes placed again %d" % [
		frames, float(moved_sum) / frames, replaced])
	print("longest frame %.2f ms (%s ms), 99.9%% of frames under %.2f ms, average %.3f ms" % [
		longest / 1000.0, longest_text, frame_times[int(frames * 0.999)] / 1000.0,
		(t_prev - t_start) / 1000.0 / frames])
	print("moves of all boxes in a frame: longest %.3f ms, average %.4f ms" % [
		moves_max / 1000.0, moves_sum / 1000.0 / frames])
	if _use_move_boxes:
		print("calls of move_boxes: average %.4f ms" % (_calls_usec / 1000.0 / frames))
