extends SceneTree
## Benchmark of a blocky VoxelTerrain at a long view distance (fork addition, see FORK.md "Terrain benchmark").
## Needs a renderer (not --headless) for draw calls. Runs with upstream builds too (fork-only properties are set only
## if they exist).
##   godot --path project --rendering-method forward_plus -s res://tests/terrain_bench.gd -- [options]
## Options: --view N (320), --culling, --fly-seconds S (10), --dump <file prefix> (writes the shown mesh blocks of
## each static point, one name per line, for diffing two builds), --gen-delay-us N (0: each generated block takes N
## more microseconds, like a script generator), --sqlite <file> (a VoxelStreamSQLite, deleted first),
## --decor (a light library: some blocks get a lamp (emission 14) or a blob of leaves (light opacity 2)),
## --light (VoxelTerrain and VoxelMesherBlocky light_enabled; implies --decor), --check-light N (with --light: after
## each static point, checks at N random voxels around the camera that the light equals what its neighbors give it)
##
## Prints one line per phase: surface and cave (static, after loading settles) and a flight over the surface.

const BOUNDS_MIN_Y := -128
const BOUNDS_MAX_Y := 192
const MEASURE_FRAMES := 120
const SETTLE_FRAMES := 30
const FLY_SPEED := 40.0

var _view := 320
var _culling := false
var _fly_seconds := 10.0
var _dump_prefix := ""
var _gen_delay_us := 0
var _sqlite_path := ""
var _decor := false
var _light := false
var _probe := true
var _check_light := 0
var _probe_tool: VoxelTool
var _probe_rng := RandomNumberGenerator.new()
var _read_max := 0
var _read_sum := 0.0
var _read_frames := 0
const LIGHT_OPACITY := [0, 15, 15, 2]
const LIGHT_EMISSION := [0, 0, 14, 0]

var _terrain: VoxelTerrain
var _camera: Camera3D
var _before: ProcessProbe
var _after: ProcessProbe


## Records the time at which nodes of a process priority run, to measure what runs between two of them.
## Another generator, made slower (standing in for a generator written in script) and/or decorated with light
## emitters (type 2) and partly opaque blobs (type 3) in some non-uniform blocks.
class SlowGenerator extends VoxelGeneratorScript:
	var inner: VoxelGenerator
	var delay_us := 0
	var decor := false

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		inner.generate_block(out_buffer, origin, lod)
		if decor and not out_buffer.is_uniform(VoxelBuffer.CHANNEL_TYPE):
			var h := hash(origin)
			if h % 4 == 0:
				out_buffer.set_voxel(2, (h >> 4) & 15, (h >> 8) & 15, (h >> 12) & 15, VoxelBuffer.CHANNEL_TYPE)
			elif h % 4 == 1:
				var p := Vector3i((h >> 4) & 7, (h >> 8) & 7, (h >> 12) & 7)
				out_buffer.fill_area(3, p, p + Vector3i(6, 5, 6), VoxelBuffer.CHANNEL_TYPE)
		if delay_us > 0:
			OS.delay_usec(delay_us)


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
			"--culling":
				_culling = true
			"--fly-seconds":
				_fly_seconds = float(args[i + 1])
			"--dump":
				_dump_prefix = args[i + 1]
			"--gen-delay-us":
				_gen_delay_us = int(args[i + 1])
			"--sqlite":
				_sqlite_path = args[i + 1]
			"--no-probe":
				_probe = false
			"--decor":
				_decor = true
			"--light":
				_light = true
				_decor = true
			"--check-light":
				_check_light = int(args[i + 1])
	_run.call_deferred()


func _run() -> void:
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0
	_build_scene()
	var fork := "occlusion_culling_enabled" in _terrain
	print("BENCH view %d, culling %s, fork build %s, generator delay %d us, sqlite %s, decor %s, light %s" % [
		_view, _culling, fork, _gen_delay_us, not _sqlite_path.is_empty(), _decor, _light])

	# Load around the origin first, then find the surface and a cave below it in the column
	_camera.position = Vector3(8, 40, 8)
	await _wait_loaded(30000)
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	var surface_y := _find_surface(tool, 8, 8)
	var cave := _find_cave(tool)
	print("surface y %d, cave %s" % [surface_y, cave])

	_camera.position = Vector3(8.5, surface_y + 2.5, 8.5)
	_camera.rotation = Vector3(-0.2, 0.6, 0)
	await _wait_loaded(30000)
	await _measure("surface")
	_dump("surface")
	await _check_light_at("surface")

	_camera.position = cave
	await _wait_loaded(30000)
	await _measure("cave")
	_dump("cave")
	await _check_light_at("cave")

	# Flight over the surface, in a straight line
	_camera.position = Vector3(8.5, surface_y + 30.5, 8.5)
	_camera.rotation = Vector3(-0.15, -PI * 0.5, 0)
	await _wait_loaded(30000)
	await _measure("flight", _fly_seconds)
	quit(0)


func _build_scene() -> void:
	var library := VoxelBlockyLibrary.new()
	var stone := VoxelBlockyModelCube.new()
	var mat := StandardMaterial3D.new()
	mat.albedo_color = Color(0.5, 0.5, 0.5)
	stone.set_material_override(0, mat)
	var models: Array[VoxelBlockyModel] = [VoxelBlockyModelEmpty.new(), stone]
	if _decor:
		var lamp := VoxelBlockyModelCube.new()
		var lamp_mat := StandardMaterial3D.new()
		lamp_mat.albedo_color = Color(1.0, 0.9, 0.5)
		lamp.set_material_override(0, lamp_mat)
		var leaves := VoxelBlockyModelCube.new()
		var leaves_mat := StandardMaterial3D.new()
		leaves_mat.albedo_color = Color(0.2, 0.6, 0.2)
		leaves.set_material_override(0, leaves_mat)
		if "light_emission" in lamp:
			lamp.set("light_emission", 14)
			lamp.set("light_opacity", 15)
			leaves.set("light_opacity", 2)
			stone.set("light_opacity", 15)
		models.append(lamp)
		models.append(leaves)
	library.models = models
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.occlusion_enabled = true
	if _light:
		mesher.set("light_enabled", true)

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
	if _gen_delay_us > 0 or _decor:
		var slow := SlowGenerator.new()
		slow.inner = generator
		slow.delay_us = _gen_delay_us
		slow.decor = _decor
		_terrain.generator = slow
	else:
		_terrain.generator = generator
	if not _sqlite_path.is_empty():
		DirAccess.remove_absolute(_sqlite_path)
		var stream := VoxelStreamSQLite.new()
		stream.database_path = _sqlite_path
		_terrain.stream = stream
	_terrain.max_view_distance = _view
	_terrain.generate_collisions = false
	_terrain.bounds = AABB(Vector3(-1.0e8, BOUNDS_MIN_Y, -1.0e8), Vector3(2.0e8, BOUNDS_MAX_Y - BOUNDS_MIN_Y, 2.0e8))
	if "occlusion_culling_enabled" in _terrain:
		_terrain.set("occlusion_culling_enabled", _culling)
	if _light:
		_terrain.set("light_enabled", true)

	_before = ProcessProbe.new()
	_before.process_priority = -1000
	_after = ProcessProbe.new()
	_after.process_priority = 1000
	root.add_child(_before)
	root.add_child(_terrain)
	root.add_child(_after)

	var sun := DirectionalLight3D.new()
	sun.shadow_enabled = true
	sun.rotation = Vector3(-0.9, 0.5, 0)
	root.add_child(sun)

	_camera = Camera3D.new()
	_camera.far = _view * 1.5
	root.add_child(_camera)
	_camera.current = true
	var viewer := VoxelViewer.new()
	viewer.view_distance = _view
	viewer.requires_collisions = false
	_camera.add_child(viewer)


func _pending_tasks() -> int:
	var tasks: Dictionary = VoxelEngine.get_stats().tasks
	var n := 0
	for k in tasks:
		n += int(tasks[k])
	return n


func _wait_loaded(max_frames: int) -> void:
	var idle := 0
	var frames := 0
	var t0 := Time.get_ticks_msec()
	var next_report := t0 + 1000
	while idle < SETTLE_FRAMES and frames < max_frames:
		await process_frame
		frames += 1
		idle = idle + 1 if _pending_tasks() == 0 else 0
		_probe_reads()
		if Time.get_ticks_msec() >= next_report:
			next_report += 1000
			print("    %5d ms: %s" % [Time.get_ticks_msec() - t0, _load_state()])
	if idle < SETTLE_FRAMES:
		print("  (still loading after %d frames)" % frames)
	else:
		print("  loaded in %d ms: %s" % [Time.get_ticks_msec() - t0, _load_state()])
	print("  main-thread voxel reads while loading: %s" % _take_read_stats())


## Main-thread reads as a game would do (collision, light queries): 16 voxels and their light around the camera. Times them,
## as reads wait for tasks writing the blocks they are in.
func _probe_reads() -> void:
	if not _probe:
		return
	if _probe_tool == null:
		_probe_tool = _terrain.get_voxel_tool()
		_probe_tool.channel = VoxelBuffer.CHANNEL_TYPE
	var c := Vector3i(_camera.position.floor())
	var t0 := Time.get_ticks_usec()
	for i in 16:
		var p := c + Vector3i(_probe_rng.randi_range(-96, 96), _probe_rng.randi_range(-48, 48),
				_probe_rng.randi_range(-96, 96))
		_probe_tool.get_voxel(p)
		if _light:
			_probe_tool.get_voxel_light(p)
	var dt := Time.get_ticks_usec() - t0
	_read_max = maxi(_read_max, dt)
	_read_sum += dt
	_read_frames += 1


func _take_read_stats() -> String:
	var s := "avg %.3f ms, max %.2f ms a frame" % [_read_sum / maxi(_read_frames, 1) / 1000.0, _read_max / 1000.0]
	_read_max = 0
	_read_sum = 0.0
	_read_frames = 0
	return s


## Meshed blocks, pending tasks and lighting backlog (fork statistics, if present).
func _load_state() -> String:
	var st := _terrain.get_statistics()
	var s := "meshed %d, tasks %d" % [int(st.get("meshed_blocks", -1)), _pending_tasks()]
	if _light:
		s += ", light unlit %d queued %d, light tasks %d (%.0f ms total, max %.1f ms), lit %d" % [
			int(st.get("light_unlit_blocks", 0)), int(st.get("light_queued_blocks", 0)),
			int(st.get("light_tasks", 0)), int(st.get("light_task_usec_total", 0)) / 1000.0,
			int(st.get("light_task_usec_max", 0)) / 1000.0, int(st.get("light_blocks_lit", 0))]
	return s


func _find_surface(tool: VoxelTool, x: int, z: int) -> int:
	for y in range(BOUNDS_MAX_Y - 1, BOUNDS_MIN_Y, -1):
		if tool.get_voxel(Vector3i(x, y, z)) != 0:
			return y
	return 0


## An air voxel with solid ground below and at least 12 solid voxels above it, searched in columns around the origin.
func _find_cave(tool: VoxelTool) -> Vector3:
	for r in range(0, 160, 8):
		for dx in range(-r, r + 1, 8):
			for dz in range(-r, r + 1, 8):
				if maxi(absi(dx), absi(dz)) != r:
					continue
				var solid_run := 0
				for y in range(BOUNDS_MAX_Y - 1, BOUNDS_MIN_Y + 1, -1):
					var p := Vector3i(8 + dx, y, 8 + dz)
					if tool.get_voxel(p) != 0:
						solid_run += 1
					else:
						if solid_run >= 12 and tool.get_voxel(p + Vector3i(0, -1, 0)) != 0:
							return Vector3(p) + Vector3(0.5, 0.5, 0.5)
						solid_run = 0
	push_error("no cave found")
	return Vector3(8.5, BOUNDS_MIN_Y + 20, 8.5)


func _measure(phase: String, fly_seconds := 0.0) -> void:
	var draw_sum := 0.0
	var draw_max := 0
	var tri_sum := 0.0
	var obj_sum := 0.0
	var proc_sum := 0.0
	var proc_max := 0
	var cull_sum := 0.0
	var cull_max := 0
	var frame_sum := 0.0
	var frame_max := 0
	var stalls_25 := 0
	var stalls_50 := 0
	var detect_max := 0
	var light_sum := 0.0
	var light_max := 0
	var meshed_sum := 0.0
	var meshed_samples := 0
	var frames := 0
	var t_start := Time.get_ticks_usec()
	var t_prev := t_start
	var start_pos := _camera.position
	while true:
		await process_frame
		var now := Time.get_ticks_usec()
		var dt := now - t_prev
		frame_sum += dt
		t_prev = now
		if frames > 0:
			frame_max = maxi(frame_max, dt)
			if dt > 25000:
				stalls_25 += 1
			if dt > 50000:
				stalls_50 += 1
		if fly_seconds > 0.0:
			var t := (now - t_start) / 1000000.0
			if t > fly_seconds:
				break
			_camera.position = start_pos + Vector3(-FLY_SPEED * t, 0, 0)
		elif frames >= MEASURE_FRAMES:
			break
		frames += 1
		_probe_reads()
		var draws := RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_TOTAL_DRAW_CALLS_IN_FRAME)
		draw_sum += draws
		draw_max = maxi(draw_max, draws)
		tri_sum += RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_TOTAL_PRIMITIVES_IN_FRAME)
		obj_sum += RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_TOTAL_OBJECTS_IN_FRAME)
		var proc := _after.last_usec - _before.last_usec
		proc_sum += proc
		proc_max = maxi(proc_max, proc)
		var stats := _terrain.get_statistics()
		var c := int(stats.get("time_occlusion_culling", 0))
		cull_sum += c
		cull_max = maxi(cull_max, c)
		detect_max = maxi(detect_max, int(stats.get("time_detect_required_blocks", 0)))
		var l := int(stats.get("time_process_light", 0))
		light_sum += l
		light_max = maxi(light_max, l)
		if frames % 30 == 0:
			meshed_sum += int(stats.get("meshed_blocks", 0))
			meshed_samples += 1
	frames = maxi(frames, 1)

	var shown := _count_blocks(0)
	var all := _count_blocks(VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
	var tstats := _terrain.get_statistics()
	print("  dropped block loads %d, dropped block meshes %d" % [
		tstats.get("dropped_block_loads", 0), tstats.get("dropped_block_meshs", 0)])
	print(("%s: frames %d, frame %.2f ms, draw calls %.0f (max %d), objects %.0f, triangles %.2f M, " +
			"terrain process %.3f ms (max %.2f), culling %.3f ms (max %.2f), culled %d, " +
			"mesh blocks shown %d (surfaces %d, empty %d) of %d") % [
		phase, frames, frame_sum / frames / 1000.0, draw_sum / frames, draw_max, obj_sum / frames,
		tri_sum / frames / 1.0e6, proc_sum / frames / 1000.0, proc_max / 1000.0, cull_sum / frames / 1000.0,
		cull_max / 1000.0, int(_terrain.get_statistics().get("occlusion_culled_blocks", 0)),
		shown.blocks, shown.surfaces, shown.empty, all.blocks])
	print("  %s: main-thread voxel reads %s" % [phase, _take_read_stats()])
	print(("  %s: worst frame %.1f ms, frames over 25 ms %d, over 50 ms %d, worst viewer box change %.2f ms, " +
			"process_light %.3f ms (max %.2f), meshed blocks avg %.0f, end %s") % [
		phase, frame_max / 1000.0, stalls_25, stalls_50, detect_max / 1000.0, light_sum / frames / 1000.0,
		light_max / 1000.0, meshed_sum / maxi(meshed_samples, 1), _load_state()])


## Light a voxel of the given opacity gets from a neighbor of level `from` (as in storage/voxel_light.cpp).
static func _propagate(from: int, opacity: int, sky_down: bool) -> int:
	if opacity >= 15:
		return 0
	if sky_down and from == 15 and opacity == 0:
		return 15
	return maxi(from - maxi(opacity, 1), 0)


## Checks that light is settled at random voxels around the camera: each one has the highest level its own source
## and its six neighbors give it (light has a single such solution, so this is the light from scratch).
func _check_light_at(phase: String) -> void:
	if _check_light <= 0 or not _light:
		return
	# Wait for lighting and meshing to finish
	var frames := 0
	while frames < 6000:
		await process_frame
		frames += 1
		var st := _terrain.get_statistics()
		if _pending_tasks() == 0 and int(st.get("light_unlit_blocks", 0)) == 0 and \
				int(st.get("light_queued_blocks", 0)) == 0 and int(st.get("light_tasks_running", 0)) == 0:
			break
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	var rng := RandomNumberGenerator.new()
	rng.seed = 7
	var c := Vector3i(_camera.position.floor())
	var checked := 0
	var wrong := 0
	var lit := 0
	var dirs := [Vector3i(1, 0, 0), Vector3i(-1, 0, 0), Vector3i(0, 1, 0), Vector3i(0, -1, 0), Vector3i(0, 0, 1),
			Vector3i(0, 0, -1)]
	for i in _check_light:
		var p := Vector3i(c.x + rng.randi_range(-150, 150), rng.randi_range(BOUNDS_MIN_Y + 1, BOUNDS_MAX_Y - 1),
				c.z + rng.randi_range(-150, 150))
		if not tool.is_area_editable(AABB(Vector3(p) - Vector3(1, 1, 1), Vector3(3, 3, 3)).intersection(
				AABB(Vector3(-1.0e7, BOUNDS_MIN_Y, -1.0e7), Vector3(2.0e7, BOUNDS_MAX_Y - BOUNDS_MIN_Y, 2.0e7)))):
			continue
		var t := tool.get_voxel(p)
		var op: int = LIGHT_OPACITY[t]
		var sky_support := 0
		var block_support: int = LIGHT_EMISSION[t]
		if p.y == BOUNDS_MAX_Y - 1:
			sky_support = _propagate(15, op, true)
		for d: Vector3i in dirs:
			var n := p + d
			if n.y < BOUNDS_MIN_Y or n.y >= BOUNDS_MAX_Y:
				continue
			var nl := tool.get_voxel_light(n)
			sky_support = maxi(sky_support, _propagate(nl.x, op, d.y == 1))
			block_support = maxi(block_support, _propagate(nl.y, op, false))
		var l := tool.get_voxel_light(p)
		checked += 1
		if l.x > 0 or l.y > 0:
			lit += 1
		if l.x != sky_support or l.y != block_support:
			wrong += 1
			if wrong <= 5:
				print("    light at %s (type %d) is %s, neighbors give %s" % [p, t, l, Vector2i(sky_support, block_support)])
	print("  %s: light checked at %d voxels (%d lit), %d wrong" % [phase, checked, lit, wrong])
	if wrong > 0:
		push_error("LIGHT CHECK FAILED")


func _count_blocks(flags: int) -> Dictionary:
	var res := { "blocks": 0, "surfaces": 0, "empty": 0, "names": PackedStringArray() }
	var node := _terrain.convert_to_nodes(flags)
	for child in node.get_children():
		var mi := child as MeshInstance3D
		if mi == null:
			continue
		res.blocks += 1
		var n := 0 if mi.mesh == null else mi.mesh.get_surface_count()
		res.surfaces += n
		if n == 0:
			res.empty += 1
		res.names.append(String(mi.name))
	node.free()
	return res


func _dump(phase: String) -> void:
	if _dump_prefix.is_empty():
		return
	var names: PackedStringArray = _count_blocks(0).names
	names.sort()
	var f := FileAccess.open("%s_%s.txt" % [_dump_prefix, phase], FileAccess.WRITE)
	f.store_string("\n".join(names) + "\n")
