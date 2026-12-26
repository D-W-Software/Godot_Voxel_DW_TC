extends SceneTree
## Tests VoxelLodTerrain when a property that drops its voxels is set right after an edit (fork addition, see FORK.md):
## it does not crash, and edits done afterwards appear and are saved. Also tests that full load mode shows everything
## when loading takes many updates.
## Prints "LOD RESET AFTER EDIT OK" and exits with 0, or exits with 1. `-- N` only runs case N.
##   godot --headless --path project -s res://tests/lod_reset_after_edit.gd

const HOME := Vector3(8, 24, 8)
const GROUND_HEIGHT := 8
# Aligned to 2 voxels, so that LOD 1 has the edit too. Each is inside one block, above the ground.
const FIRST_EDIT := Vector3i(20, 18, 20)
const SECOND_EDIT := Vector3i(4, 18, 4)
const EDIT_SIZE := 4
const BLOCK := 16
const TIMEOUT_MSEC := 60000
const FRAMES_WHILE_LOADING := 30


## Keeps the thread that loads blocks busy until `open` is called.
class GateStream extends VoxelStreamScript:
	var _entered := Semaphore.new()
	var _opened := Semaphore.new()

	func _load_voxel_block(_buffer: VoxelBuffer, _position_in_blocks: Vector3i, _lod: int) -> int:
		_entered.post()
		_opened.wait()
		_opened.post() # For the next blocks
		return RESULT_BLOCK_NOT_FOUND

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func is_entered() -> bool:
		return _entered.try_wait()

	func open() -> void:
		_opened.post()


## Counts errors, which can come from any thread. Script errors would otherwise only stop the running function.
class ErrorCounter extends Logger:
	var _mutex := Mutex.new()
	var _count := 0

	func _log_error(_function: String, _file: String, _line: int, _code: String, _rationale: String, _editor: bool,
			type: int, _backtraces: Array[ScriptBacktrace]) -> void:
		if type != ERROR_TYPE_WARNING:
			_mutex.lock()
			_count += 1
			_mutex.unlock()

	func get_count() -> int:
		_mutex.lock()
		var count := _count
		_mutex.unlock()
		return count


var _errors := ErrorCounter.new()
var _failed := false
var _case := 0
var _terrain: VoxelLodTerrain
var _viewer: VoxelViewer


func _initialize() -> void:
	OS.add_logger(_errors)
	_run.call_deferred()


func _process(_delta: float) -> bool:
	if _errors.get_count() > 0:
		printerr("FAILED: there were errors")
		quit(1)
		return true
	return false


func _run() -> void:
	for system: int in [VoxelLodTerrain.STREAMING_SYSTEM_LEGACY_OCTREE, VoxelLodTerrain.STREAMING_SYSTEM_CLIPBOX]:
		var octree := system == VoxelLodTerrain.STREAMING_SYSTEM_LEGACY_OCTREE
		var name := "octree" if octree else "clipbox"
		await _test(system, name + ", generator", func() -> void: _terrain.generator = _create_generator())
		await _test(system, name + ", no generator", func() -> void:
			_terrain.generator = null
			_terrain.generator = _create_generator())
		await _test(system, name + ", stream", func() -> void: _terrain.stream = VoxelStreamMemory.new())
		await _test(system, name + ", format", func() -> void:
			var format := VoxelFormat.new()
			format.color_depth = VoxelBuffer.DEPTH_16_BIT
			_terrain.format = format)
		await _test(system, name + ", other streaming system", func() -> void:
			_terrain.streaming_system = VoxelLodTerrain.STREAMING_SYSTEM_CLIPBOX if octree \
					else VoxelLodTerrain.STREAMING_SYSTEM_LEGACY_OCTREE)
		await _test(system, name + ", full load mode", func() -> void: _terrain.full_load_mode_enabled = true)
		await _test(system, name + ", more LODs", func() -> void: _terrain.lod_count = 3)
		# These keep the voxels, so they must keep the edit too
		await _test(system, name + ", mesh block size", func() -> void: _terrain.mesh_block_size = 32, true)
		await _test(system, name + ", bounds", func() -> void:
			_terrain.voxel_bounds = AABB(Vector3(), Vector3(64, 128, 64)), true)
		await _test_slow_full_load(system, name + ", slow full load")
	print("LOD RESET AFTER EDIT ", "FAILED" if _failed else "OK")
	quit(1 if _failed else 0)


func _test(system: int, what: String, change: Callable, keeps_edit := false) -> void:
	if not _begin_case(what):
		return
	await _create_terrain(system, what)

	# In the same frame, so the terrain did not process the edit yet
	_edit(FIRST_EDIT)
	change.call()

	await _wait_until(_is_ready, what + ": loads after the change")
	if keeps_edit:
		await _check_edit(FIRST_EDIT, what + ", edit before the change")
	_edit(SECOND_EDIT)
	await _check_edit(SECOND_EDIT, what + ", edit after the change")

	await _free_terrain()


## Full load mode loads all blocks with one task. The terrain updates many times before that task is done, and must still
## show everything afterwards, including blocks that were saved.
func _test_slow_full_load(system: int, what: String) -> void:
	if not _begin_case(what):
		return
	await _create_terrain(system, what)
	_edit(FIRST_EDIT)
	await _check_edit(FIRST_EDIT, what + ", edit before the change")

	# All terrains share the thread that loads blocks, so another one can keep it busy
	var gate := GateStream.new()
	var other_terrain := VoxelTerrain.new()
	other_terrain.stream = gate
	root.add_child(other_terrain)
	await _wait_until(gate.is_entered, what + ": the loading thread is busy")

	# Updates run in each frame, whatever the other threads do
	_terrain.threaded_update_enabled = false
	_terrain.full_load_mode_enabled = true
	for i in FRAMES_WHILE_LOADING:
		await process_frame
	_check(not _get_tool().is_area_editable(AABB(Vector3(), Vector3.ONE)), what + ": it is still loading")
	gate.open()

	await _wait_until(_is_ready, what + ": loads after the change")
	await _check_edit(FIRST_EDIT, what + ", saved edit")
	_edit(SECOND_EDIT)
	await _check_edit(SECOND_EDIT, what + ", edit after the change")

	other_terrain.queue_free()
	await _free_terrain()


## Tells if the case must run.
func _begin_case(what: String) -> bool:
	_case += 1
	var only := OS.get_cmdline_user_args()
	if not only.is_empty() and only[0] != str(_case):
		return false
	print("Case ", _case, ": ", what)
	return true


func _create_terrain(system: int, what: String) -> void:
	_terrain = VoxelLodTerrain.new()
	_terrain.streaming_system = system
	_terrain.lod_count = 2
	_terrain.view_distance = 128
	_terrain.voxel_bounds = AABB(Vector3(), Vector3(64, 64, 64))
	_terrain.mesher = _create_mesher()
	_terrain.generator = _create_generator()
	_terrain.stream = VoxelStreamMemory.new()
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 128
	_viewer.requires_collisions = true
	_viewer.position = HOME
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _wait_until(_is_ready, what + ": loads at the start")


func _free_terrain() -> void:
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


## Checks that an edit is in the voxels, in the collision mesh and, once saved, in the stream for each LOD.
func _check_edit(origin: Vector3i, what: String) -> void:
	_check(_get_tool().get_voxel(origin) == 1, what + ": it is in the voxels")
	await _wait_until(_is_solid.bind(origin), what + ": it is meshed")

	var tracker := _terrain.save_modified_blocks()
	await _wait_until(tracker.is_complete, what + ": it is saved")
	for lod_index in 2:
		var position := origin / (1 << lod_index)
		var buffer := VoxelBuffer.new()
		buffer.create(BLOCK, BLOCK, BLOCK)
		var result := _terrain.stream.load_voxel_block(buffer, position / BLOCK, lod_index)
		_check(result == VoxelStream.RESULT_BLOCK_FOUND, "%s: LOD %d is in the stream" % [what, lod_index])
		var local := position % BLOCK
		_check(buffer.get_voxel(local.x, local.y, local.z, VoxelBuffer.CHANNEL_TYPE) == 1,
				"%s: LOD %d has it in the stream" % [what, lod_index])


func _get_tool() -> VoxelTool:
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	return tool


func _edit(origin: Vector3i) -> void:
	var tool := _get_tool()
	tool.value = 1
	tool.do_box(origin, origin + Vector3i.ONE * (EDIT_SIZE - 1))


func _is_ready() -> bool:
	var area := AABB(Vector3(), Vector3.ONE * 32)
	return _get_tool().is_area_editable(area) and _terrain.is_area_meshed(area, 0) \
			and _is_solid(Vector3i(10, GROUND_HEIGHT - EDIT_SIZE, 10))


## Tells if a ray going down finds the top of a cube of `EDIT_SIZE` voxels.
func _is_solid(origin: Vector3i) -> bool:
	var top := Vector3(origin) + Vector3(1.3, EDIT_SIZE, 1.4)
	var query := PhysicsRayQueryParameters3D.create(top + Vector3(0, 2, 0), top - Vector3(0, 1, 0))
	var hit := root.world_3d.direct_space_state.intersect_ray(query)
	return not hit.is_empty() and absf(hit.position.y - top.y) < 0.1


func _create_generator() -> VoxelGenerator:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = GROUND_HEIGHT
	return generator


func _create_mesher() -> VoxelMesher:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


func _wait_until(condition: Callable, what: String) -> void:
	var begin := Time.get_ticks_msec()
	while Time.get_ticks_msec() - begin < TIMEOUT_MSEC:
		await physics_frame
		if condition.call():
			return
	_check(false, what)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAILED: ", what)
