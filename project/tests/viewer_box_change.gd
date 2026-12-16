extends SceneTree
## Bench and check for VoxelTerrain's viewer box changes (fork addition, see FORK.md).
##
## Moves a VoxelViewer across mesh block lines over a generated, meshed terrain with collisions, and prints the worst
## per-frame `time_detect_required_blocks` (the cost of applying viewer box changes: unviewing and viewing data and
## mesh blocks, including the queued unloads processed that frame). Then checks that no block is left loaded or
## missing: after moving back and forth (slowly, and one line per frame so loads get cancelled) the loaded data blocks
## and meshed blocks must be exactly those of the first visit, at the start and at the far end.
## Prints "VIEWER BOX OK" and exits with 0, or exits with 1.
##   godot --headless --path project -s res://tests/viewer_box_change.gd

const VIEW_DISTANCE := 128
const VERTICAL_RATIO := 0.5
const BLOCK := 16 # Mesh and data block size (VoxelTerrain's defaults)
const FAR_STEPS := 6 # Mesh blocks between the start and the far end
const SLOW_STEP_FRAMES := 8 # Frames between steps in the slow phase
const SETTLE_QUIET_FRAMES := 60 # A position is settled when no block loaded, unloaded, entered or exited this long
const SETTLE_MAX_FRAMES := 3000

var terrain: VoxelTerrain
var viewer: VoxelViewer
var loaded := {} # Data block position -> true, from block_loaded / block_unloaded
var meshed := {} # Mesh block position -> true, from mesh_block_entered / mesh_block_exited
var frame := 0
var last_event_frame := 0
var frame_usec := {} # Phase -> every frame's time_detect_required_blocks
var crossings := 0
var failed := false


func _initialize() -> void:
	_run()


func _run() -> void:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library

	var noise := FastNoiseLite.new()
	noise.frequency = 0.01
	var generator := VoxelGeneratorNoise2D.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.noise = noise
	generator.height_start = -16
	generator.height_range = 48

	terrain = VoxelTerrain.new()
	terrain.generator = generator
	terrain.mesher = mesher
	terrain.generate_collisions = true
	terrain.max_view_distance = 512
	terrain.block_loaded.connect(func(p: Vector3i) -> void: _event(loaded, p, true))
	terrain.block_unloaded.connect(func(p: Vector3i) -> void: _event(loaded, p, false))
	terrain.mesh_block_entered.connect(func(p: Vector3i) -> void: _event(meshed, p, true))
	terrain.mesh_block_exited.connect(func(p: Vector3i) -> void: _event(meshed, p, false))
	root.add_child(terrain)

	viewer = VoxelViewer.new()
	viewer.view_distance = VIEW_DISTANCE
	viewer.view_distance_vertical_ratio = VERTICAL_RATIO
	viewer.position = Vector3(BLOCK * 0.5, 8, BLOCK * 0.5)
	root.add_child(viewer)

	await _settle()
	var start_loaded := loaded.duplicate()
	var start_meshed := meshed.duplicate()
	print("start: %d data blocks, %d mesh blocks" % [start_loaded.size(), start_meshed.size()])
	_expect(start_meshed.size() > 0, "meshes arrived at the start")

	# Slow: one line every few frames, out to the far end and back, twice.
	for i in 2:
		await _walk(Vector3(BLOCK, 0, 0), FAR_STEPS, SLOW_STEP_FRAMES, "slow")
		await _walk(Vector3(-BLOCK, 0, 0), FAR_STEPS, SLOW_STEP_FRAMES, "slow")
	# Diagonal: crossing an x and a z line at once.
	await _walk(Vector3(BLOCK, 0, BLOCK), 3, SLOW_STEP_FRAMES, "slow")
	await _walk(Vector3(-BLOCK, 0, -BLOCK), 3, SLOW_STEP_FRAMES, "slow")
	# Fast: one line per frame, back and forth, so blocks are cancelled while loading.
	for i in 6:
		await _walk(Vector3(BLOCK, 0, 0), FAR_STEPS, 1, "fast")
		await _walk(Vector3(-BLOCK, 0, 0), FAR_STEPS - 2, 1, "fast")
	await _walk(Vector3(-BLOCK, 0, 0), 12 - FAR_STEPS, 1, "fast") # Back at the far end
	await _settle()
	_compare("far end", loaded, _shifted(start_loaded, FAR_STEPS), meshed, _shifted(start_meshed, FAR_STEPS))

	await _walk(Vector3(-BLOCK, 0, 0), FAR_STEPS, 1, "fast")
	await _settle()
	_compare("start", loaded, start_loaded, meshed, start_meshed)

	for p: Vector3i in loaded:
		if not terrain.has_data_block(p):
			_expect(false, "has_data_block(%s) for a loaded block" % p)
			break

	for phase: String in frame_usec:
		var times: Array = frame_usec[phase]
		times.sort()
		times.reverse()
		print("time_detect_required_blocks (%s): worst %d usec, next worst %s, 95th percentile %d usec" %
				[phase, times[0], times.slice(1, 5), times[times.size() / 20]])
	print("line crossings: %d" % crossings)

	if failed:
		quit(1)
	else:
		print("VIEWER BOX OK")
		quit(0)


func _event(set: Dictionary, p: Vector3i, present: bool) -> void:
	last_event_frame = frame
	if present:
		_expect(not set.has(p), "%s entered twice" % p)
		set[p] = true
	else:
		_expect(set.has(p), "%s left without entering" % p)
		set.erase(p)


func _next_frame(phase: String) -> void:
	await process_frame
	frame += 1
	if phase != "":
		var t: int = terrain.get_statistics()["time_detect_required_blocks"]
		if not frame_usec.has(phase):
			frame_usec[phase] = []
		frame_usec[phase].append(t)


func _walk(step: Vector3, count: int, frames_per_step: int, phase: String) -> void:
	for i in count:
		viewer.position += step
		crossings += 1
		for f in frames_per_step:
			await _next_frame(phase)


func _settle() -> void:
	var begin := frame
	last_event_frame = frame
	while frame - last_event_frame < SETTLE_QUIET_FRAMES:
		await _next_frame("")
		if frame - begin > SETTLE_MAX_FRAMES:
			_expect(false, "terrain settled within %d frames" % SETTLE_MAX_FRAMES)
			return


func _shifted(set: Dictionary, mesh_blocks: int) -> Dictionary:
	var out := {}
	for p: Vector3i in set:
		out[p + Vector3i(mesh_blocks, 0, 0)] = true
	return out


func _compare(where: String, got_data: Dictionary, want_data: Dictionary, got_mesh: Dictionary,
		want_mesh: Dictionary) -> void:
	for pair in [["data", got_data, want_data], ["mesh", got_mesh, want_mesh]]:
		var extra := 0
		var missing := 0
		for p: Vector3i in pair[1]:
			if not pair[2].has(p):
				extra += 1
		for p: Vector3i in pair[2]:
			if not pair[1].has(p):
				missing += 1
		_expect(extra == 0 and missing == 0,
				"%s: %d %s blocks left loaded, %d missing (of %d)" % [where, extra, pair[0], missing, pair[2].size()])


func _expect(ok: bool, what: String) -> void:
	if not ok:
		failed = true
		printerr("FAILED: ", what)
