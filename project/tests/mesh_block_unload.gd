extends SceneTree
## Tests how VoxelTerrain unloads mesh blocks when viewers leave (fork addition, see FORK.md): blocks stop counting as
## loaded at once, even though they are freed over several frames, and all of them are freed in the end.
## Prints "MESH BLOCK UNLOAD OK" and exits with 0, or exits with 1.
##   godot --headless --path project -s res://tests/mesh_block_unload.gd

const BLOCK := 16 # Mesh and data block size (VoxelTerrain's defaults)
const EXTENT := 64 # The terrain is a box of this half size, so nothing loads where the viewer goes when it leaves
const HOME := Vector3(8, 8, 8)
const AWAY := Vector3(10000, 8, 8)
const TIMEOUT_FRAMES := 5000
const PHYSICS_TOLERANCE := 3 # Physics frames until a ray finds a collider that was just enabled

var _terrain: VoxelTerrain
var _instancer: VoxelInstancer
var _viewer: VoxelViewer
var _entered := {} # Mesh block position -> number of mesh_block_entered since the last reset
var _exited := {} # Same with mesh_block_exited
var _unloaded_signals := 0
var _handler_delay_usec := 0
var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	_create_scene()
	await _settle()
	_check(_entered.size() > 0, "mesh blocks entered")
	_check(_is_ground_meshed(), "the ground is meshed at the start")
	_check(await _is_ground_solid(), "the ground is solid at the start")

	var default_budget := VoxelEngine.get_main_thread_time_budget_usec()
	await _test_leave_and_return("default budget")
	await _test_collision_viewer_returns()
	VoxelEngine.set_main_thread_time_budget_usec(0)
	await _test_leave_and_return("no budget")
	await _test_queue_drains("no budget")
	_handler_delay_usec = 2000
	await _test_queue_drains("no budget, slow handler")
	VoxelEngine.set_main_thread_time_budget_usec(default_budget)
	await _test_queue_drains("default budget, slow handler")

	print("MESH BLOCK UNLOAD ", "FAILED" if _failed else "OK")
	quit(1 if _failed else 0)


func _create_scene() -> void:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library

	# Hills, so that many blocks have a mesh
	var noise := FastNoiseLite.new()
	noise.frequency = 0.05
	var generator := VoxelGeneratorNoise2D.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.noise = noise
	generator.height_start = -48
	generator.height_range = 48

	_terrain = VoxelTerrain.new()
	_terrain.generator = generator
	_terrain.mesher = mesher
	_terrain.generate_collisions = true
	_terrain.max_view_distance = 512
	# After the node that applies finished tasks, so meshes requested in a frame are never applied in the same frame
	_terrain.process_priority = 1
	_terrain.bounds = AABB(Vector3.ONE * -EXTENT, Vector3.ONE * EXTENT * 2)
	_terrain.mesh_block_entered.connect(func(p: Vector3i) -> void: _entered[p] = _entered.get(p, 0) + 1)
	_terrain.mesh_block_exited.connect(func(p: Vector3i) -> void: _exited[p] = _exited.get(p, 0) + 1)
	_terrain.block_unloaded.connect(_on_block_unloaded)
	root.add_child(_terrain)

	var instance_generator := VoxelInstanceGenerator.new()
	instance_generator.density = 0.1
	var item := VoxelInstanceLibraryMultiMeshItem.new()
	item.set_mesh(BoxMesh.new(), 0)
	item.generator = instance_generator
	var instance_library := VoxelInstanceLibrary.new()
	instance_library.add_item(0, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = instance_library
	_terrain.add_child(_instancer)

	_viewer = VoxelViewer.new()
	_viewer.view_distance = 128
	_viewer.requires_collisions = true
	_viewer.position = HOME
	root.add_child(_viewer)


func _on_block_unloaded(_position: Vector3i) -> void:
	_unloaded_signals += 1
	if _handler_delay_usec > 0:
		OS.delay_usec(_handler_delay_usec)


## The viewer leaves and comes back. Without a budget, the blocks are still waiting to be freed by then.
func _test_leave_and_return(what: String) -> void:
	var loaded := _entered.keys()
	var instance_blocks := _instancer.debug_get_block_count()
	var instances := _count_instances()
	var meshes := _count_meshes()
	_check(instances > 0, "%s: there are instances" % what)
	_entered.clear()
	_exited.clear()

	_viewer.position = AWAY
	await _wait_frames(2)
	if VoxelEngine.get_main_thread_time_budget_usec() == 0:
		# With a budget, a fast machine may have freed them all already
		_check(_count_meshes() > 0, "%s: mesh blocks are not freed all at once" % what)
	_check_each_once(_exited, loaded, "%s: mesh_block_exited after leaving" % what)
	_check(not _is_ground_meshed(), "%s: the ground is not meshed after leaving" % what)
	_check(_instancer.debug_get_block_count() == 0, "%s: instances disappear with their block" % what)

	_viewer.position = HOME
	await _wait_frames(2)
	var frames := 0
	while not _is_ground_meshed() and frames < TIMEOUT_FRAMES:
		await process_frame
		frames += 1
	_check(_is_ground_meshed(), "%s: the ground is meshed after returning" % what)
	_check(_entered.has(_get_ground_block()), "%s: the ground is meshed only after mesh_block_entered" % what)
	_check(await _is_ground_solid(), "%s: the ground is solid once it is meshed again" % what)

	await _settle()
	_check_each_once(_entered, loaded, "%s: mesh_block_entered after returning" % what)
	_check_each_once(_exited, loaded, "%s: mesh_block_exited after returning" % what)
	_check(_count_meshes() == meshes, "%s: all meshes are back" % what)
	_check(_instancer.debug_get_block_count() == instance_blocks, "%s: instance blocks are back" % what)
	_check(_count_instances() == instances, "%s: instances are back (%d of %d)" % [what, _count_instances(), instances])


## Only the need for collisions goes away and comes back.
func _test_collision_viewer_returns() -> void:
	_exited.clear()
	_viewer.requires_collisions = false
	await _wait_frames(2)
	_check(_is_ground_meshed(), "the ground stays meshed without collision viewers")
	_check(_exited.is_empty(), "mesh blocks do not exit while they have mesh viewers")

	_viewer.requires_collisions = true
	# The terrain sees the change during this frame, and cannot get a new mesh before the next one (see `process_priority`)
	await process_frame
	_check(not _is_ground_meshed(), "the ground is not meshed while its collision is disabled")
	var frames := 0
	while not _is_ground_meshed() and frames < TIMEOUT_FRAMES:
		await process_frame
		frames += 1
	_check(_is_ground_meshed(), "the ground is meshed when the collision is back")
	_check(await _is_ground_solid(), "the ground is solid when the collision is back")
	await _settle()


## The viewer leaves for good: all blocks are freed, a few at a time.
func _test_queue_drains(what: String) -> void:
	var meshes := _count_meshes()
	_check(meshes > 0, "%s: there are meshes" % what)
	_unloaded_signals = 0
	_viewer.position = AWAY

	var frames := 0
	var frames_with_less := 0
	var signals_when_first_freed := -1
	var previous := meshes
	while previous > 0 and frames < TIMEOUT_FRAMES:
		await process_frame
		frames += 1
		var current := _count_meshes()
		if current < previous:
			frames_with_less += 1
			if signals_when_first_freed == -1:
				signals_when_first_freed = _unloaded_signals
		previous = current
	_check(previous == 0, "%s: all mesh blocks are freed (%d of %d left)" % [what, previous, meshes])
	_check(frames_with_less > 1, "%s: freeing is spread over several frames" % what)
	print("%s: %d meshes freed in %d frames" % [what, meshes - previous, frames])

	await _settle()
	if _handler_delay_usec > 0:
		_check(signals_when_first_freed < _unloaded_signals,
				"%s: mesh blocks do not wait for all block_unloaded signals" % what)

	_viewer.position = HOME
	await _settle()
	_check(_count_meshes() == meshes, "%s: all meshes are back" % what)


func _get_ground_block() -> Vector3i:
	return Vector3i((_get_ground_position() / BLOCK).floor())


## A voxel at the surface, below the viewer.
func _get_ground_position() -> Vector3:
	var generator: VoxelGeneratorNoise2D = _terrain.generator
	var height := generator.height_start + generator.height_range * \
			(0.5 + 0.5 * generator.noise.get_noise_2d(HOME.x, HOME.z))
	return Vector3(HOME.x, floorf(height) - 0.5, HOME.z)


func _is_ground_meshed() -> bool:
	return _terrain.is_area_meshed(AABB(Vector3(_get_ground_block() * BLOCK), Vector3.ONE * BLOCK))


func _is_ground_solid() -> bool:
	var ground := _get_ground_position()
	var query := PhysicsRayQueryParameters3D.create(
			ground + Vector3(0.3, 4.0, 0.2), ground + Vector3(0.3, -4.0, 0.2))
	for i in PHYSICS_TOLERANCE:
		await physics_frame
		if not root.world_3d.direct_space_state.intersect_ray(query).is_empty():
			return true
	return false


## Mesh blocks that have a mesh, including those waiting to be freed.
func _count_meshes() -> int:
	return _terrain.get_statistics()["meshed_blocks"]


func _count_instances() -> int:
	var total := 0
	var counts := _instancer.debug_get_instance_counts()
	for layer_id: int in counts:
		total += counts[layer_id]
	return total


func _wait_frames(count: int) -> void:
	# One more, because the signal is emitted before nodes are processed
	for i in count + 1:
		await process_frame


## Waits until nothing loads, meshes or unloads for a while.
func _settle() -> void:
	var quiet_frames := 0
	var previous := []
	var begin := Time.get_ticks_msec()
	while quiet_frames < 60:
		await create_timer(0.005).timeout
		var state := [_entered.hash(), _exited.hash(), _unloaded_signals, _count_meshes(), _count_instances()]
		quiet_frames = quiet_frames + 1 if state == previous else 0
		previous = state
		if Time.get_ticks_msec() - begin > 60000:
			_check(false, "the terrain settles")
			return


func _check_each_once(counts: Dictionary, expected: Array, what: String) -> void:
	var missing := 0
	var repeated := 0
	for p: Vector3i in expected:
		if not counts.has(p):
			missing += 1
	for p: Vector3i in counts:
		if counts[p] != 1:
			repeated += 1
	_check(missing == 0 and repeated == 0 and counts.size() == expected.size(),
			"%s: once per block (%d of %d blocks, %d missing, %d repeated)" %
			[what, counts.size(), expected.size(), missing, repeated])


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAILED: ", what)
