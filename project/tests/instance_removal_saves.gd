extends SceneTree
## Test of saving removed instances of VoxelInstancer (fork addition, see FORK.md). Bodies and scenes of instances are
## removed, then the blocks unload and load again: the removed instances must stay away and the others must be back. Also
## checks the position given to removal callbacks. Exits with 1 if anything is wrong. `-- N` only runs case N.
##   godot --headless --path project -s res://tests/instance_removal_saves.gd

enum Kind { BODY, SCENE }
## Where instances are, in the block that spawns them
enum Place { INSIDE, ACROSS_MIDDLE, OUTSIDE }

const ITEM_ID := 1
const LOD_COUNT := 2
const DENSITY := 0.03
const HALF_SIDE := 64
const GROUND_HEIGHT := 8.5
## Moves instances across the middle or out of the block that spawns them, when the ground is right below
const OFFSET_ALONG_NORMAL := 2.0
## The instances nearest to these are removed. They are in different blocks, also when positions are not scaled by the LOD.
const TARGETS: Array[Vector2] = [Vector2(40, 8), Vector2(-40, -8), Vector2(8, -56), Vector2(-8, 40)]
## Saved positions are slightly rounded
const TOLERANCE := 0.02
const TIMEOUT_FRAMES := 3000
## More than the terrain needs to go through all its steps (loading, meshing, spawning...) when no task is slow
const SETTLE_FRAMES := 10


class CallbackItem extends VoxelInstanceLibraryMultiMeshItem:
	var positions: Array[Vector3] = []

	func _on_instance_removed(_instancer: VoxelInstancer, transform: Transform3D) -> void:
		positions.append(transform.origin)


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
var _case_number := 0
var _case := ""
## Own folder, so that tests which run at the same time do not share the file
var _directory: DirAccess
var _database_path := ""
var _terrain: VoxelNode
var _viewer: VoxelViewer
var _instancer: VoxelInstancer


func _initialize() -> void:
	OS.add_logger(_errors)
	_directory = DirAccess.create_temp("instance_removal_saves")
	_database_path = _directory.get_current_dir().path_join("instances.sqlite")
	_run.call_deferred()


func _process(_delta: float) -> bool:
	if _errors.get_count() > 0:
		printerr("FAILED: there were errors")
		quit(1)
		return true
	return false


func _run() -> void:
	for mesh_block_size: int in [16, 32]:
		for kind: Kind in [Kind.BODY, Kind.SCENE]:
			for place: Place in [Place.INSIDE, Place.ACROSS_MIDDLE, Place.OUTSIDE]:
				if place == Place.ACROSS_MIDDLE and mesh_block_size == 16:
					# Such a block is not saved in several parts
					continue
				await _test("fixed", mesh_block_size, 0, kind, place)
				for lod_index in LOD_COUNT:
					for terrain_type: String in ["octree", "clipbox"]:
						await _test(terrain_type, mesh_block_size, lod_index, kind, place)
	# Bodies are used again for other instances
	await _test("fixed", 32, 0, Kind.BODY, Place.INSIDE, true)
	print("Instance removal saves test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", _case, ": ", what)


func _test(
	terrain_type: String, mesh_block_size: int, lod_index: int, kind: Kind, place: Place, regenerate := false
) -> void:
	_case_number += 1
	var only := OS.get_cmdline_user_args()
	if not only.is_empty() and only[0] != str(_case_number):
		return
	_case = "case %d (%s, mesh blocks of %d, LOD %d, %s%s%s)" % [
		_case_number, terrain_type, mesh_block_size, lod_index, "bodies" if kind == Kind.BODY else "scenes",
		["", ", across the middle", ", out of their block"][place], ", regenerated" if regenerate else ""
	]
	print(_case)

	var block_size := mesh_block_size << lod_index
	var offset := 0.0 if place == Place.INSIDE else OFFSET_ALONG_NORMAL
	var ground_height := GROUND_HEIGHT
	if place == Place.ACROSS_MIDDLE:
		ground_height = block_size / 2.0 - 1.0
	elif place == Place.OUTSIDE:
		ground_height = block_size - 1.0
	var item := _create_item(kind)
	item.persistent = true
	item.lod_index = lod_index
	item.generator = VoxelInstanceGenerator.new()
	item.generator.density = DENSITY
	item.generator.offset_along_normal = offset
	# Not on the sides of the terrain
	item.generator.max_slope_degrees = 45.0
	_create_terrain(terrain_type, mesh_block_size, ground_height, item)
	await _settle()
	if regenerate:
		item.generator.density = DENSITY * 2.0
		await _settle()

	var before := _get_instances()
	_check(before.size() > 100, "there are enough instances (%d)" % before.size())
	var kept := _get_positions()
	var removed: Array[Vector3] = []
	for target in TARGETS:
		var instance := _find_nearest(target)
		var position := instance.position
		kept.erase(position)
		removed.append(position)
		instance.free()
		if kind == Kind.BODY:
			_check_callback((item as CallbackItem).positions, position, offset, block_size)
	_check(_get_instances().size() == before.size() - TARGETS.size(), "the instances are removed")

	_viewer.position.x = 100000.0
	await _settle()
	_check(_get_instances().is_empty(), "blocks unload")
	# Load from the file and not from a cache, which has the exact positions
	var stream: VoxelStreamSQLite = _terrain.stream
	stream.flush()
	stream.database_path = ""
	_terrain.stream = _create_stream()
	_viewer.position.x = 0.0
	await _settle()

	var after := _get_positions()
	for position in removed:
		_check(not _has_near(after, position), "the instance removed at %s is back" % position)
	# Without a renderer, Godot does not store the transforms of multimeshes, so they are saved at the origin of blocks
	if kind == Kind.SCENE or DisplayServer.get_name() != "headless":
		_check(after.size() == kept.size(), "%d instances instead of %d" % [after.size(), kept.size()])
		var lost := 0
		for position in kept:
			if not _has_near(after, position):
				lost += 1
		_check(lost == 0, "%d other instances are lost" % lost)
	elif mesh_block_size == 16:
		_check(after.size() == kept.size(), "%d instances instead of %d" % [after.size(), kept.size()])

	(_terrain.stream as VoxelStreamSQLite).database_path = ""
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame
	DirAccess.remove_absolute(_database_path)


func _create_item(kind: Kind) -> VoxelInstanceLibraryItem:
	if kind == Kind.SCENE:
		var node := Node3D.new()
		var scene := PackedScene.new()
		scene.pack(node)
		node.free()
		var scene_item := VoxelInstanceLibrarySceneItem.new()
		scene_item.scene = scene
		return scene_item
	var item := CallbackItem.new()
	item.removal_behavior = VoxelInstanceLibraryMultiMeshItem.REMOVAL_BEHAVIOR_CALLBACK
	item.mesh = BoxMesh.new()
	item.collision_shapes = [BoxShape3D.new(), Transform3D()]
	return item


## Instances go through the file format, which VoxelStreamMemory does not use
func _create_stream() -> VoxelStreamSQLite:
	var stream := VoxelStreamSQLite.new()
	stream.database_path = _database_path
	return stream


func _create_terrain(
	terrain_type: String, mesh_block_size: int, ground_height: float, item: VoxelInstanceLibraryItem
) -> void:
	DirAccess.remove_absolute(_database_path)
	var bounds := AABB(Vector3(-HALF_SIDE, -64, -HALF_SIDE), Vector3(HALF_SIDE * 2, 192, HALF_SIDE * 2))
	if terrain_type == "fixed":
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 256
		terrain.bounds = bounds
		terrain.mesh_block_size = mesh_block_size
		_terrain = terrain
	else:
		var terrain := VoxelLodTerrain.new()
		terrain.streaming_system = (
			VoxelLodTerrain.STREAMING_SYSTEM_LEGACY_OCTREE
			if terrain_type == "octree"
			else VoxelLodTerrain.STREAMING_SYSTEM_CLIPBOX
		)
		terrain.lod_count = LOD_COUNT
		# All of the terrain has LOD 0
		terrain.lod_distance = 128.0
		terrain.view_distance = 256
		terrain.voxel_bounds = bounds
		terrain.mesh_block_size = mesh_block_size
		_terrain = terrain
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_SDF
	generator.height = ground_height
	_terrain.generator = generator
	_terrain.stream = _create_stream()
	_terrain.mesher = VoxelMesherTransvoxel.new()
	_terrain.generate_collisions = false

	var library := VoxelInstanceLibrary.new()
	library.add_item(ITEM_ID, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = library
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	_viewer.position = Vector3(0, ground_height, 0)
	root.add_child(_terrain)
	root.add_child(_viewer)


## Waits until the terrain has nothing left to do, however slow the machine is
func _settle() -> void:
	var settled_frames := 0
	for i in TIMEOUT_FRAMES:
		await process_frame
		for j in 10000:
			if VoxelEngine.get_stats().thread_pools.general.tasks == 0:
				break
			OS.delay_msec(1)
		var stats := VoxelEngine.get_stats()
		var is_idle: bool = stats.thread_pools.general.tasks == 0 and stats.tasks.main_thread == 0
		settled_frames = settled_frames + 1 if is_idle else 0
		if settled_frames == SETTLE_FRAMES:
			return
	_check(false, "timed out waiting until the terrain has nothing left to do")


## Bodies or scenes of the instances
func _get_instances() -> Array[Node3D]:
	var instances: Array[Node3D] = []
	for child in _instancer.get_children():
		if child is Node3D and not child.is_queued_for_deletion():
			instances.append(child)
	return instances


func _get_positions() -> Array[Vector3]:
	var positions: Array[Vector3] = []
	for instance in _get_instances():
		positions.append(instance.position)
	return positions


func _find_nearest(target: Vector2) -> Node3D:
	var nearest: Node3D = null
	var nearest_distance := INF
	for instance in _get_instances():
		var distance := Vector2(instance.position.x, instance.position.z).distance_to(target)
		if distance < nearest_distance:
			nearest_distance = distance
			nearest = instance
	return nearest


func _has_near(positions: Array[Vector3], position: Vector3) -> bool:
	return positions.any(func(p: Vector3) -> bool: return p.distance_to(position) < TOLERANCE)


func _check_callback(callbacks: Array[Vector3], position: Vector3, offset: float, block_size: int) -> void:
	_check(callbacks.size() == 1, "%d callbacks instead of 1" % callbacks.size())
	var expected := position
	if DisplayServer.get_name() == "headless":
		# Without a renderer, the instancer finds every instance at the origin of its block
		expected = ((position - Vector3(0, offset, 0)) / block_size).floor() * block_size
	for callback in callbacks:
		_check(
			callback.distance_to(expected) < TOLERANCE,
			"callback at %s instead of %s, for the instance at %s" % [callback, expected, position]
		)
	callbacks.clear()
