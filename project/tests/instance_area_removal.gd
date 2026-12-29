extends SceneTree
## Test of removing instances of VoxelInstancer in an area, in a sphere or by editing the terrain (fork addition, see
## FORK.md). The right ones must be removed, and after saving and loading, the others must be where they were. This must
## also work without a renderer, where Godot does not store the transforms of multimeshes. Edits made while instances are
## still loading must not lose saved instances. Exits with 1 if anything is wrong. `-- N` only runs case N.
##   godot --headless --path project -s res://tests/instance_area_removal.gd

## NO_BODY and DISTANT_BODY are multimesh items without collision, and with collision only near the camera
enum Kind { BODY, NO_BODY, DISTANT_BODY, SCENE }
enum Operation { SPHERE, EDIT }
## What happens after an edit, before the instances around it are loaded
enum Then { SAVE, UNLOAD, SAVE_AND_UNLOAD, UNLOAD_AND_GET_OLD_RESULTS }

const ITEM_ID := 1
## An item that never has instances
const EMPTY_ITEM_ID := 2
const OTHER_ITEM_ID := 3
const LOD_COUNT := 2
const DENSITY := 0.03
const HALF_SIDE := 64
const GROUND_HEIGHT := 8.5
## Where instances are removed. Each is in one data block, and they are in different mesh blocks.
const AREAS: Array[Vector2] = [Vector2(8, 8), Vector2(56, 24), Vector2(-24, -40), Vector2(24, -56)]
const RADIUS := 6
## Edited while instances load. The first is in a data block without saved instances, but with mesh blocks of 32 voxels
## and at LOD 1, one of `AREAS` is in the same mesh block. The second is in the same data block as one of them.
const LOADING_AREAS: Array[Vector2] = [Vector2(40, 8), Vector2(-28, -44)]
## Instances closer than this to the border of an edit can be removed or not
const EDIT_MARGIN := 2.0
## Saved positions are slightly rounded
const TOLERANCE := 0.02
## Models of blocky terrains
const CUBE := 1
const FLUID := 7
## Of `_create_large_model_library`, 2.5 voxels along X
const WIDE := 4
## Where the fluid of `ShapesGenerator` begins
const POOL_X := 32
const TIMEOUT_FRAMES := 3000
## More than the terrain needs to go through all its steps (loading, meshing, spawning...) when no task is slow
const SETTLE_FRAMES := 10


class CallbackItem extends VoxelInstanceLibraryMultiMeshItem:
	var positions: Array[Vector3] = []

	func _on_instance_removed(_instancer: VoxelInstancer, transform: Transform3D) -> void:
		positions.append(transform.origin)


## Shapes on a floor and in the air, made of the models of `_create_blocky_library`
class ShapesGenerator extends VoxelGeneratorScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		var size := buffer.get_size()
		for z in size.z:
			for x in size.x:
				for y in size.y:
					var value := get_shape_voxel(origin + Vector3i(x, y, z) * (1 << lod))
					if value != 0:
						buffer.set_voxel(value, x, y, z, VoxelBuffer.CHANNEL_TYPE)

	static func get_shape_voxel(pos: Vector3i) -> int:
		if pos.y < 0:
			return CUBE
		if pos.x >= POOL_X:
			return FLUID if pos.y < 2 else 0
		var cell := Vector2i(posmod(pos.x, 8), posmod(pos.z, 8))
		# Models from the second one, each in its own column
		var model := posmod(floori(pos.x / 8.0) + 3 * floori(pos.z / 8.0), FLUID - 1) + 1
		if cell == Vector2i(3, 3):
			# A hanging one, one on the floor and one on a cube
			return {0: model, 4: model, 10: CUBE, 11: model}.get(pos.y, 0)
		if cell.x >= 5 and cell.y >= 5:
			# Overhang
			return CUBE if pos.y == 5 or pos.y == 6 else 0
		return 0


## Models of `_create_large_model_library` in the air, each alone in its cell
class LargeModelsGenerator extends VoxelGeneratorScript:
	const CELL_SIZE := 16
	const MODEL_COUNT := 8
	## Of the voxel of the model in its cell. Voxels at even positions are also those of LOD 1.
	const VOXEL := Vector3i(4, 4, 4)

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		var size := buffer.get_size()
		for z in size.z:
			for x in size.x:
				for y in size.y:
					var pos := origin + Vector3i(x, y, z) * (1 << lod)
					if pos.y == VOXEL.y and posmod(pos.x, CELL_SIZE) == VOXEL.x and posmod(pos.z, CELL_SIZE) == VOXEL.z:
						var cell := Vector2i(floori(float(pos.x) / CELL_SIZE), floori(float(pos.z) / CELL_SIZE))
						buffer.set_voxel(posmod(cell.x + 3 * cell.y, MODEL_COUNT) + 1, x, y, z, VoxelBuffer.CHANNEL_TYPE)


## A floor, and models reaching over the floor of the next block
class BorderModelsGenerator extends VoxelGeneratorScript:
	var mesh_block_size := 16

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		var size := buffer.get_size()
		for z in size.z:
			for x in size.x:
				for y in size.y:
					var pos := origin + Vector3i(x, y, z) * (1 << lod)
					if pos.y < 0:
						buffer.set_voxel(CUBE, x, y, z, VoxelBuffer.CHANNEL_TYPE)
					elif (
						pos.y == 0
						and posmod(pos.x, 2 * mesh_block_size) == mesh_block_size - 1
						and posmod(pos.z, 8) == 4
					):
						buffer.set_voxel(WIDE, x, y, z, VoxelBuffer.CHANNEL_TYPE)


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
## Of all items that are created
var _offset_along_normal := 0.0
## If not set, terrains use a file
var _memory_stream: VoxelStreamMemory
## Used by the next terrain if it is not null
var _custom_generator: VoxelGenerator
var _custom_blocky_library: VoxelBlockyLibrary


func _initialize() -> void:
	OS.add_logger(_errors)
	_directory = DirAccess.create_temp("instance_area_removal")
	_database_path = _directory.get_current_dir().path_join("instances.sqlite")
	_run.call_deferred()


func _process(_delta: float) -> bool:
	if _errors.get_count() > 0:
		printerr("FAILED: there were errors")
		quit(1)
		return true
	return false


func _run() -> void:
	var camera := Camera3D.new()
	camera.position = Vector3(50, GROUND_HEIGHT, 50)
	root.add_child(camera)
	camera.make_current()
	for mesh_block_size: int in [16, 32]:
		for kind: Kind in Kind.values():
			for operation: Operation in Operation.values():
				await _test("fixed", mesh_block_size, 0, kind, operation)
				await _test("octree", mesh_block_size, 1, kind, operation)
				await _test("clipbox", mesh_block_size, 1, kind, operation)
	for mesh_block_size: int in [16, 32]:
		for kind: Kind in [Kind.BODY, Kind.SCENE]:
			for with_saved_blocks: bool in [false, true]:
				for then: Then in Then.values():
					await _test_edit_while_loading("fixed", mesh_block_size, 0, kind, with_saved_blocks, then)
					await _test_edit_while_loading("octree", mesh_block_size, 1, kind, with_saved_blocks, then)
					await _test_edit_while_loading("clipbox", mesh_block_size, 1, kind, with_saved_blocks, then)
	for kind: Kind in [Kind.BODY, Kind.SCENE]:
		# Instances are above their mesh block
		_offset_along_normal = 10.0
		await _test_edit_while_loading("fixed", 16, 0, kind, false, Then.SAVE)
		_offset_along_normal = 0.0
	for mesh_block_size: int in [16, 32]:
		for kind: Kind in [Kind.BODY, Kind.SCENE]:
			for then: Then in [Then.SAVE, Then.UNLOAD]:
				await _test_change_while_other_item_loads("fixed", mesh_block_size, 0, kind, then)
				await _test_change_while_other_item_loads("octree", mesh_block_size, 1, kind, then)
				await _test_change_while_other_item_loads("clipbox", mesh_block_size, 1, kind, then)
	for with_memory_stream: bool in [false, true]:
		for mesh_block_size: int in [16, 32]:
			for kind: Kind in [Kind.BODY, Kind.SCENE]:
				for terrain_type: String in ["fixed", "clipbox", "full load octree", "full load clipbox"]:
					for then: Then in [Then.SAVE, Then.UNLOAD]:
						await _test_edit_without_mesh_blocks(terrain_type, mesh_block_size, kind, then, with_memory_stream)
	for mesh_block_size: int in [16, 32]:
		await _test_library_change_while_loading(mesh_block_size)
		await _test_item_without_generator(mesh_block_size)
		await _test_scenes_without_sdf(mesh_block_size)
		await _test_blocky_edit_while_loading(mesh_block_size)
	for terrain_type: String in ["blocky", "cubes", "blocky octree", "blocky clipbox"]:
		for mesh_block_size: int in [16, 32]:
			for kind: Kind in [Kind.BODY, Kind.NO_BODY, Kind.SCENE]:
				await _test_ground_without_sdf(terrain_type, mesh_block_size, kind)
	for terrain_type: String in ["blocky", "blocky clipbox"]:
		for alignment: float in [0.0, 1.0]:
			for offset: float in [0.0, 0.4]:
				for flip: bool in [false, true]:
					await _test_ground_of_shapes(terrain_type, alignment, offset, flip)
	await _test_ground_in_fluid()
	for kind: Kind in [Kind.BODY, Kind.NO_BODY, Kind.SCENE]:
		await _test_ground_of_large_models("blocky", 16, kind)
		await _test_ground_of_large_models("blocky", 32, kind)
		await _test_ground_of_large_models("blocky clipbox", 16, kind)
		await _test_ground_of_model_in_next_block("blocky", 16, kind)
		await _test_ground_of_model_in_next_block("blocky", 32, kind)
		await _test_ground_of_model_in_next_block("blocky clipbox", 16, kind)
	# Errors of threads can come after the last frame
	_failed = _failed or _errors.get_count() > 0
	print("Instance area removal test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", _case, ": ", what)


## Returns false if the case must not run
func _begin_case(description: String) -> bool:
	_case_number += 1
	var only := OS.get_cmdline_user_args()
	if not only.is_empty() and only[0] != str(_case_number):
		return false
	_case = "case %d (%s)" % [_case_number, description]
	print(_case)
	return true


func _test(terrain_type: String, mesh_block_size: int, lod_index: int, kind: Kind, operation: Operation) -> void:
	if not _begin_case("%s, mesh blocks of %d, LOD %d, %s, %s" % [
		terrain_type, mesh_block_size, lod_index, Kind.find_key(kind), Operation.find_key(operation)
	]):
		return

	# Where instances are. The same with every kind, but only bodies and scenes show it.
	await _create_terrain(terrain_type, mesh_block_size, _create_item(Kind.BODY, lod_index))
	var before := _get_positions()
	_check(before.size() > 100, "there are enough instances (%d)" % before.size())
	await _remove_terrain()

	var item := _create_item(kind, lod_index)
	await _create_terrain(terrain_type, mesh_block_size, item)
	_check(_get_count() == before.size(), "%d instances instead of %d" % [_get_count(), before.size()])

	var removed: Array[Vector3] = []
	var kept: Array[Vector3] = []
	for position in before:
		var is_removed := false
		var is_near_border := false
		for area in AREAS:
			var offset := (Vector2(position.x, position.z) - area).abs()
			if operation == Operation.SPHERE:
				is_removed = is_removed or offset.length() < RADIUS
			else:
				var distance := maxf(offset.x, offset.y) - RADIUS
				is_removed = is_removed or distance < -EDIT_MARGIN
				is_near_border = is_near_border or absf(distance) <= EDIT_MARGIN
		if is_removed:
			removed.append(position)
		elif not is_near_border:
			kept.append(position)
	_check(removed.size() >= AREAS.size(), "there are instances to remove (%d)" % removed.size())

	for area in AREAS:
		if operation == Operation.SPHERE:
			_instancer.remove_instances_in_sphere(Vector3(area.x, before[0].y, area.y), RADIUS)
		else:
			_dig(area)
	await _settle()

	var count := _get_count()
	if operation == Operation.SPHERE:
		_check(count == kept.size(), "%d instances instead of %d" % [count, kept.size()])
	if kind == Kind.BODY or kind == Kind.SCENE:
		_check_positions(_get_positions(), removed, kept, "after removing")
	if kind == Kind.BODY:
		var callbacks := (item as CallbackItem).positions
		_check(callbacks.size() == before.size() - count, "%d callbacks instead of %d" % [
			callbacks.size(), before.size() - count
		])
		_check_positions(callbacks, kept, removed, "in callbacks")
	elif kind == Kind.DISTANT_BODY:
		_check_distant_bodies(before)

	await _reload_blocks()
	_check(_get_count() == count, "%d instances instead of %d after loading" % [_get_count(), count])
	if kind == Kind.BODY or kind == Kind.SCENE:
		_check_positions(_get_positions(), removed, kept, "after loading")
	elif kind == Kind.DISTANT_BODY:
		_check_distant_bodies(before)
	else:
		# Give them bodies to see where they are
		item.collision_shapes = [BoxShape3D.new(), Transform3D()]
		await _reload_blocks()
		_check_positions(_get_positions(), removed, kept, "after loading with bodies")
	await _remove_terrain()


## Edits the terrain after its mesh blocks are there, but before their instances are
func _test_edit_while_loading(
	terrain_type: String, mesh_block_size: int, lod_index: int, kind: Kind, with_saved_blocks: bool, then: Then
) -> void:
	if not _begin_case("%s, mesh blocks of %d, LOD %d, %s, offset %d, edit while %s instances load, %s" % [
		terrain_type, mesh_block_size, lod_index, Kind.find_key(kind), _offset_along_normal,
		"saved" if with_saved_blocks else "generated", Then.find_key(then)
	]):
		return

	await _create_terrain(terrain_type, mesh_block_size, _create_item(kind, lod_index))
	# Only blocks where instances were removed are saved
	var saved_areas: Array[Vector2] = []
	if with_saved_blocks:
		for area in AREAS:
			var initial_count := _get_count()
			_instancer.remove_instances_in_sphere(Vector3(area.x, _get_positions()[0].y, area.y), RADIUS)
			if _get_count() < initial_count:
				saved_areas.append(area)
		_check(saved_areas.size() > 1, "instances were removed before")
		await _reload_blocks()
	var before := _get_positions()
	var removed: Array[Vector3] = []
	var kept: Array[Vector3] = []
	for position in before:
		var distance := INF
		var is_in_saved_block := false
		for area in LOADING_AREAS:
			var offset := (Vector2(position.x, position.z) - area).abs()
			distance = minf(distance, maxf(offset.x, offset.y) - RADIUS)
		var data_block_size := float(16 << lod_index)
		for area in saved_areas:
			is_in_saved_block = is_in_saved_block or (
				(Vector2(position.x, position.z) / data_block_size).floor() == (area / data_block_size).floor()
			)
		if distance < -EDIT_MARGIN:
			removed.append(position)
		elif distance > EDIT_MARGIN:
			# If blocks unload before their instances were there, those that were not saved are generated on the new mesh
			if then == Then.SAVE or is_in_saved_block:
				kept.append(position)
	_check(removed.size() > 0, "there are instances to remove")
	_check(kept.size() > 0 or (then != Then.SAVE and not with_saved_blocks), "there are instances to keep")

	_viewer.position.x = 100000.0
	await _settle()
	_change_stream()
	# Loading tasks finish, but the instancer does not get their results
	_instancer.set_process_internal(false)
	_viewer.position.x = 0.0
	await _settle()
	_check(_instancer.debug_get_block_count() > 0 and _get_count() == 0, "instances are still loading")
	if then == Then.UNLOAD_AND_GET_OLD_RESULTS:
		_instancer._debug_hold_loading_results(-1)
	for area in LOADING_AREAS:
		_dig(area)
	await _settle()
	if then in [Then.SAVE, Then.SAVE_AND_UNLOAD]:
		var tracker := _terrain.save_modified_blocks()
		await _settle()
		_check(tracker.is_complete() and not tracker.has_failed(), "saving completes")
	if then != Then.SAVE:
		_viewer.position.x = 100000.0
		await _settle()
		_check(_instancer.debug_get_block_count() == 0, "blocks unload while loading")
	_instancer.set_process_internal(true)
	_viewer.position.x = 0.0
	await _settle()

	_check_positions(_get_positions(), removed, kept, "after loading")
	var count := _get_count()
	if then == Then.UNLOAD_AND_GET_OLD_RESULTS:
		# Tasks can finish in another order than they started, so the first load can be done after the second one
		var loaded := _get_positions()
		_instancer._debug_release_loading_results()
		await _settle()
		_check(_get_count() == count, "%d instances instead of %d after old results" % [_get_count(), count])
		_check_positions(_get_positions(), removed, loaded, "after old results")
	await _reload_blocks()
	_check(_get_count() == count, "%d instances instead of %d after loading again" % [_get_count(), count])
	_check_positions(_get_positions(), removed, kept, "after loading again")
	await _remove_terrain()


## Changes an item in blocks where another item is still loading. Neither the changes nor the saved instances of the other
## item must get lost, also if the game quits before the other item is there.
func _test_change_while_other_item_loads(
	terrain_type: String, mesh_block_size: int, lod_index: int, kind: Kind, then: Then
) -> void:
	if not _begin_case("%s, mesh blocks of %d, LOD %d, %s, change while another item loads, %s" % [
		terrain_type, mesh_block_size, lod_index, Kind.find_key(kind), Then.find_key(then)
	]):
		return

	await _create_terrain(terrain_type, mesh_block_size, _create_item(kind, lod_index))
	await _add_other_item(kind, lod_index)
	# Some blocks have saved instances of both items, the others have none
	for area in AREAS:
		_instancer.remove_instances_in_sphere(Vector3(area.x, _get_positions()[0].y, area.y), RADIUS)
	await _reload_blocks()
	var before := _get_positions()
	_check(_get_count() > 0 and _get_count(OTHER_ITEM_ID) > 0, "both items have instances")

	_viewer.position.x = 100000.0
	await _settle()
	_change_stream()
	_instancer.set_process_internal(false)
	_viewer.position.x = 0.0
	await _settle()
	_instancer._debug_hold_loading_results(OTHER_ITEM_ID)
	_instancer.set_process_internal(true)
	await _settle()
	_check(_get_count() > 0 and _get_count(OTHER_ITEM_ID) == 0, "only the other item is still loading")
	var removed: Array[Vector3] = []
	var data_block_size := float(16 << lod_index)
	for area: Vector2 in AREAS + LOADING_AREAS:
		for position in _get_positions():
			if (Vector2(position.x, position.z) / data_block_size).floor() == (area / data_block_size).floor():
				_instancer.remove_instances_in_sphere(position, TOLERANCE)
				removed.append(position)
				break
	_check(removed.size() > 3, "there are instances to remove")
	var kept := before.filter(func(p: Vector3) -> bool: return not _has_near(removed, p))
	_check(kept.size() == before.size() - removed.size(), "%d instances are removed" % removed.size())

	if then == Then.SAVE:
		var tracker := _terrain.save_modified_blocks()
		await _settle()
		_check(tracker.is_complete() and not tracker.has_failed(), "saving completes")
		# Like quitting: everything that is not saved is lost
		_change_stream()
		await _settle()
	else:
		await _reload_blocks()
	_instancer._debug_release_loading_results()
	await _settle()
	var count := _get_count() + _get_count(OTHER_ITEM_ID)
	_check(count == kept.size(), "%d instances instead of %d" % [count, kept.size()])
	_check_positions(_get_positions(), removed, kept, "after loading")
	await _remove_terrain()


## Edits the terrain where its voxels are loaded, but not its mesh blocks and instances
func _test_edit_without_mesh_blocks(
	terrain_type: String, mesh_block_size: int, kind: Kind, then: Then, with_memory_stream: bool
) -> void:
	if not _begin_case("%s, mesh blocks of %d, %s, edit without mesh blocks, %s, %s stream" % [
		terrain_type, mesh_block_size, Kind.find_key(kind), Then.find_key(then), "memory" if with_memory_stream else "file"
	]):
		return
	var lod_index := 0 if terrain_type == "fixed" else 1
	var is_full_load := terrain_type.begins_with("full load")
	_memory_stream = VoxelStreamMemory.new() if with_memory_stream else null
	await _create_terrain(terrain_type, mesh_block_size, _create_item(kind, lod_index))

	# Every instance of the block at the first area is removed, the other blocks keep some
	var data_block_size := float(16 << lod_index)
	var saved_areas: Array[Vector2] = []
	var empty_block := (AREAS[0] / data_block_size).floor()
	for position in _get_positions():
		if (Vector2(position.x, position.z) / data_block_size).floor() == empty_block:
			_instancer.remove_instances_in_sphere(position, TOLERANCE)
	for area: Vector2 in AREAS.slice(1):
		var initial_count := _get_count()
		_instancer.remove_instances_in_sphere(Vector3(area.x, _get_positions()[0].y, area.y), RADIUS)
		if _get_count() < initial_count:
			saved_areas.append(area)
	_check(saved_areas.size() > 0, "instances were removed before")
	await _reload_blocks()
	var is_in_saved_block := func(p: Vector3) -> bool:
		return saved_areas.any(func(area: Vector2) -> bool:
			return (Vector2(p.x, p.z) / data_block_size).floor() == (area / data_block_size).floor()
		)
	var is_in_empty_block := func(p: Vector3) -> bool:
		return (Vector2(p.x, p.z) / data_block_size).floor() == empty_block
	var saved := _get_positions().filter(is_in_saved_block)
	_check(saved.size() > 0, "there are saved instances")
	_check(not _get_positions().any(is_in_empty_block), "the first block is empty")

	_viewer.position.x = 100000.0
	await _settle()
	_change_stream()
	if not is_full_load:
		_viewer.requires_visuals = false
		_viewer.requires_collisions = false
		_viewer.position.x = 0.0
	await _settle()
	_check(_instancer.debug_get_block_count() == 0, "there are no mesh blocks")
	for area in AREAS:
		# Only where no instances are left
		var tool := _terrain.get_voxel_tool()
		tool.channel = VoxelBuffer.CHANNEL_SDF
		tool.mode = VoxelTool.MODE_REMOVE
		tool.do_box(Vector3i(int(area.x) - 3, 0, int(area.y) - 3), Vector3i(int(area.x) + 3, 12, int(area.y) + 3))
		_check(tool.get_voxel_f(Vector3i(int(area.x), 4, int(area.y))) > 0.0, "the terrain is edited")
	await _settle()
	if then == Then.UNLOAD:
		_viewer.position.x = 100000.0
		await _settle()
	var tracker := _terrain.save_modified_blocks()
	await _settle()
	_check(tracker.is_complete() and not tracker.has_failed(), "saving completes")
	_viewer.position.x = 100000.0
	await _settle()
	_viewer.requires_visuals = true
	await _reload_blocks()
	_check_positions(_get_positions(), [], saved, "after loading")
	var count := _get_positions().filter(is_in_saved_block).size()
	_check(count == saved.size(), "%d instead of %d instances in saved blocks" % [count, saved.size()])
	_check(not _get_positions().any(is_in_empty_block), "the first block stays empty")
	await _remove_terrain()
	_memory_stream = null


## An item that is removed and added again meanwhile still gets its saved instances
func _test_library_change_while_loading(mesh_block_size: int) -> void:
	if not _begin_case("mesh blocks of %d, library changes while instances load" % mesh_block_size):
		return
	await _create_terrain("fixed", mesh_block_size, _create_item(Kind.BODY, 0))
	for area in AREAS:
		_instancer.remove_instances_in_sphere(Vector3(area.x, _get_positions()[0].y, area.y), RADIUS)
	await _reload_blocks()
	var before := _get_positions()

	_viewer.position.x = 100000.0
	await _settle()
	_change_stream()
	_instancer.set_process_internal(false)
	_viewer.position.x = 0.0
	await _settle()
	_check(_instancer.debug_get_block_count() > 0 and _get_count() == 0, "instances are still loading")
	var item := _instancer.library.get_item(ITEM_ID)
	_instancer.library.remove_item(ITEM_ID)
	_instancer.library.add_item(ITEM_ID, item)
	_instancer.library.remove_item(EMPTY_ITEM_ID)
	await _add_other_item(Kind.BODY, 0)
	_instancer.set_process_internal(true)
	await _settle()
	_check(_get_count() == before.size(), "%d instances instead of %d" % [_get_count(), before.size()])
	_check(_get_count(OTHER_ITEM_ID) > 0, "the new item has instances")
	_check_positions(_get_positions(), [], before, "after loading")
	await _remove_terrain()


## An item without generator that is added later gets its saved instances, and edits of another item must not lose them
func _test_item_without_generator(mesh_block_size: int) -> void:
	if not _begin_case("mesh blocks of %d, change where another item only has saved instances" % mesh_block_size):
		return
	await _create_terrain("fixed", mesh_block_size, _create_item(Kind.BODY, 0))
	await _add_other_item(Kind.BODY, 0)
	# Only blocks where instances were removed are saved
	var saved_areas: Array[Vector2] = []
	for area in AREAS:
		var initial_count := _get_count()
		_instancer.remove_instances_in_sphere(Vector3(area.x, _get_positions()[0].y, area.y), RADIUS)
		if _get_count() < initial_count:
			saved_areas.append(area)
	_check(saved_areas.size() > 0, "instances were removed before")
	await _reload_blocks()
	var before := _get_positions()

	var other_item := _instancer.library.get_item(OTHER_ITEM_ID)
	_instancer.library.remove_item(OTHER_ITEM_ID)
	other_item.generator = null
	_instancer.library.add_item(OTHER_ITEM_ID, other_item)
	await _settle()
	var other_count := _get_count(OTHER_ITEM_ID)
	_check(_get_count() > 0 and other_count > 0, "the other item has its saved instances")
	var removed: Array[Vector3] = []
	var kept: Array[Vector3] = []
	for area in saved_areas:
		var is_in_block := func(p: Vector3) -> bool:
			return (Vector2(p.x, p.z) / 16.0).floor() == (area / 16.0).floor()
		var position: Vector3 = _get_positions().filter(is_in_block)[0]
		_instancer.remove_instances_in_sphere(position, TOLERANCE)
		removed.append(position)
		kept.append_array(before.filter(is_in_block).filter(func(p: Vector3) -> bool: return p != position))
	await _reload_blocks()
	_check(_get_count(OTHER_ITEM_ID) == other_count, "the other item still has its saved instances")
	_check_positions(_get_positions(), removed, kept, "after loading")
	await _remove_terrain()


## Edits of the air above scenes must keep them
func _test_scenes_without_sdf(mesh_block_size: int) -> void:
	if not _begin_case("blocky, mesh blocks of %d" % mesh_block_size):
		return
	var item := _create_item(Kind.SCENE, 0)
	# The faces of voxels are too small for this density
	item.generator.emit_mode = VoxelInstanceGenerator.EMIT_FROM_VERTICES
	item.generator.density = DENSITY / 4.0
	await _create_terrain("blocky", mesh_block_size, item)
	var before := _get_positions()
	_check(before.size() > 100, "there are enough instances (%d)" % before.size())
	for area in AREAS:
		var tool := _terrain.get_voxel_tool()
		tool.channel = VoxelBuffer.CHANNEL_TYPE
		# Up to the surface, but only air changes
		tool.value = 0
		tool.do_box(
			Vector3i(int(area.x) - RADIUS, int(before[0].y), int(area.y) - RADIUS),
			Vector3i(int(area.x) + RADIUS, 12, int(area.y) + RADIUS)
		)
	await _settle()
	_check(_get_count() == before.size(), "%d instances instead of %d" % [_get_count(), before.size()])
	await _reload_blocks()
	_check(_get_count() == before.size(), "%d instances instead of %d after loading" % [_get_count(), before.size()])
	_check_positions(_get_positions(), [], before, "after loading")
	await _remove_terrain()


func _test_blocky_edit_while_loading(mesh_block_size: int) -> void:
	if not _begin_case("blocky, mesh blocks of %d, edit while instances load" % mesh_block_size):
		return
	var item := _create_item(Kind.BODY, 0)
	# The faces of voxels are too small for this density
	item.generator.emit_mode = VoxelInstanceGenerator.EMIT_FROM_VERTICES
	item.generator.density = DENSITY / 4.0
	await _create_terrain("blocky", mesh_block_size, item)
	var before := _get_positions()
	_viewer.position.x = 100000.0
	await _settle()
	_instancer.set_process_internal(false)
	_viewer.position.x = 0.0
	await _settle()
	_check(_instancer.debug_get_block_count() > 0 and _get_count() == 0, "instances are still loading")
	var removed: Array[Vector3] = []
	var kept := before.duplicate()
	for area in AREAS:
		var box := AABB(Vector3(area.x - RADIUS, 0, area.y - RADIUS), Vector3(RADIUS * 2, 12, RADIUS * 2))
		var tool := _terrain.get_voxel_tool()
		tool.channel = VoxelBuffer.CHANNEL_TYPE
		tool.value = 0
		tool.do_box(Vector3i(box.position), Vector3i(box.end))
		removed.append_array(before.filter(func(p: Vector3) -> bool: return box.grow(-EDIT_MARGIN).has_point(p)))
		kept = kept.filter(func(p: Vector3) -> bool: return not box.grow(EDIT_MARGIN).has_point(p))
	_check(removed.size() > 0 and kept.size() > 0, "there are instances to remove and to keep")
	await _settle()
	_instancer.set_process_internal(true)
	await _settle()
	_check_positions(_get_positions(), removed, kept, "after loading")
	await _reload_blocks()
	_check_positions(_get_positions(), removed, kept, "after loading again")
	await _remove_terrain()


func _test_ground_without_sdf(terrain_type: String, mesh_block_size: int, kind: Kind) -> void:
	if not _begin_case("ground, %s, mesh blocks of %d, %s" % [terrain_type, mesh_block_size, Kind.find_key(kind)]):
		return
	var lod_index := 1 if " " in terrain_type else 0
	await _create_terrain(terrain_type, mesh_block_size, _create_item(Kind.BODY, lod_index))
	var before := _get_positions()
	_check(before.size() > 100, "there are enough instances (%d)" % before.size())
	await _remove_terrain()
	var item := _create_item(kind, lod_index)
	await _create_terrain(terrain_type, mesh_block_size, item)

	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_COLOR if terrain_type == "cubes" else VoxelBuffer.CHANNEL_TYPE
	tool.value = 0
	var top := 0
	while tool.get_voxel(Vector3i(0, top, 0)) != 0:
		top += 1

	# Only air changes, from the surface upwards
	for area in AREAS:
		tool.do_box(
			Vector3i(int(area.x) - RADIUS, top, int(area.y) - RADIUS),
			Vector3i(int(area.x) + RADIUS, top + 4, int(area.y) + RADIUS)
		)
	await _settle()
	_check(_get_count() == before.size(), "%d instances instead of %d after editing air" % [
		_get_count(), before.size()
	])

	# One layer of the voxels that instances are on. Those of LOD 1 begin at even positions, and the areas do too.
	var layer_height := 1 << lod_index
	_check(top % layer_height == 0, "all LODs have the same surface")
	var removed: Array[Vector3] = []
	var kept: Array[Vector3] = before.duplicate()
	for area in AREAS:
		tool.do_box(
			Vector3i(int(area.x) - RADIUS, top - layer_height, int(area.y) - RADIUS),
			Vector3i(int(area.x) + RADIUS - 1, top - 1, int(area.y) + RADIUS - 1)
		)
		var box := AABB(Vector3(area.x - RADIUS, -64, area.y - RADIUS), Vector3(RADIUS * 2, 128, RADIUS * 2))
		removed.append_array(before.filter(func(p: Vector3) -> bool: return box.grow(-0.05).has_point(p)))
		kept = kept.filter(func(p: Vector3) -> bool: return not box.grow(0.05).has_point(p))
	_check(removed.size() >= AREAS.size(), "there are instances to remove (%d)" % removed.size())
	await _settle()
	var count := _get_count()
	_check(count >= kept.size() and count <= before.size() - removed.size(), "%d instances instead of %d to %d" % [
		count, kept.size(), before.size() - removed.size()
	])
	if kind != Kind.NO_BODY:
		_check_positions(_get_positions(), removed, kept, "after digging")
	if kind == Kind.BODY:
		_check_positions((item as CallbackItem).positions, kept, removed, "in callbacks")
	else:
		item.set("collision_shapes", [BoxShape3D.new(), Transform3D()])
	await _reload_blocks()
	_check(_get_count() == count, "%d instances instead of %d after loading" % [_get_count(), count])
	_check_positions(_get_positions(), removed, kept, "after loading")
	await _remove_terrain()


## Instances on all sides of various models
func _test_ground_of_shapes(terrain_type: String, alignment: float, offset: float, flip: bool) -> void:
	if not _begin_case("ground, shapes, %s, vertical alignment %s, offset %s, flip %s" % [
		terrain_type, alignment, offset, flip
	]):
		return
	var item := _create_shapes_item(1 if " " in terrain_type else 0)
	item.generator.vertical_alignment = alignment
	item.generator.offset_along_normal = offset
	item.generator.random_vertical_flip = flip
	_custom_generator = ShapesGenerator.new()
	await _create_terrain(terrain_type, 16, item)
	_custom_generator = null
	var before := _get_positions()
	var in_shapes := before.filter(func(p: Vector3) -> bool: return p.y > 0.5 and p.x < POOL_X)
	_check(in_shapes.size() > 100, "there are enough instances on shapes (%d)" % in_shapes.size())

	# An edit that changes nothing. If instances are upright, sides of the pool are left out, because a fluid does not
	# hold what is beside it.
	var end_x := HALF_SIDE if alignment == 0.0 else POOL_X - 4
	var origin := Vector3i(-HALF_SIDE, -2, -HALF_SIDE)
	var voxels := VoxelBuffer.new()
	voxels.create(HALF_SIDE + end_x, 20, HALF_SIDE * 2)
	var tool := _terrain.get_voxel_tool()
	tool.copy(origin, voxels, 1 << VoxelBuffer.CHANNEL_TYPE)
	tool.paste(origin, voxels, 1 << VoxelBuffer.CHANNEL_TYPE)
	await _settle()
	_check(_get_count() == before.size(), "%d instances instead of %d after an edit without changes" % [
		_get_count(), before.size()
	])
	_check_positions(_get_positions(), [], before, "after an edit without changes")

	# All shapes of an area, and the floor around them
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 0
	var begin := Vector3i(-32, -4, -32)
	var end := Vector3i(0, 20, 0)
	tool.do_box(begin, end - Vector3i.ONE)
	await _settle()
	var box := AABB(begin, end - begin)
	var margin := offset + 0.1
	var removed := before.filter(func(p: Vector3) -> bool: return box.grow(-margin).has_point(p))
	# Models can be larger than their voxel, and be drawn at the size of LOD 1
	var kept := before.filter(func(p: Vector3) -> bool: return not box.grow(margin + 2.0).has_point(p))
	_check(removed.size() > 50 and kept.size() > 50, "there are instances to remove and to keep")
	_check_positions(_get_positions(), removed, kept, "after digging")
	await _remove_terrain()


## The fluid above does not hold the instances on the floor of a pool
func _test_ground_in_fluid() -> void:
	if not _begin_case("ground, below a fluid"):
		return
	var item := _create_shapes_item(0)
	item.generator.max_slope_degrees = 45.0
	_custom_generator = ShapesGenerator.new()
	await _create_terrain("blocky", 16, item)
	_custom_generator = null
	var before := _get_positions()
	var box := AABB(Vector3(40, -0.5, -16), Vector3(16, 1, 32))
	var removed := before.filter(func(p: Vector3) -> bool: return box.grow(-0.05).has_point(p))
	var kept := before.filter(func(p: Vector3) -> bool: return not box.grow(0.05).has_point(p))
	_check(removed.size() > 10, "there are instances to remove (%d)" % removed.size())
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 0
	tool.do_box(Vector3i(40, -1, -16), Vector3i(55, -1, 15))
	await _settle()
	_check_positions(_get_positions(), removed, kept, "after digging")
	await _remove_terrain()


## Models that are larger than their voxel, or slightly smaller
func _test_ground_of_large_models(terrain_type: String, mesh_block_size: int, kind: Kind) -> void:
	if not _begin_case("ground, large models, %s, mesh blocks of %d, %s" % [
		terrain_type, mesh_block_size, Kind.find_key(kind)
	]):
		return
	_custom_generator = LargeModelsGenerator.new()
	_custom_blocky_library = _create_large_model_library()
	var lod_index := 1 if " " in terrain_type else 0
	var item := _create_shapes_item(lod_index)
	item.generator.density = 1.0
	await _create_terrain(terrain_type, mesh_block_size, item)
	var before := _get_positions()
	await _remove_terrain()
	var generator := item.generator
	item = _create_item(kind, lod_index)
	item.generator = generator
	await _create_terrain(terrain_type, mesh_block_size, item)
	_check(_get_count() == before.size(), "instances are the same with each kind of item")

	# Only air changes, everywhere around the voxels of the models. At LOD 1, these are 2 voxels large.
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 0
	var voxel := LargeModelsGenerator.VOXEL
	var cell_size := LargeModelsGenerator.CELL_SIZE
	var voxel_end := voxel + Vector3i.ONE * (1 << lod_index)
	var begin := Vector3i(-HALF_SIDE, -4, -HALF_SIDE)
	var end := Vector3i(HALF_SIDE - 1, 20, HALF_SIDE - 1)
	tool.do_box(begin, Vector3i(end.x, voxel.y - 1, end.z))
	tool.do_box(Vector3i(begin.x, voxel_end.y, begin.z), end)
	for i in range(-HALF_SIDE, HALF_SIDE, cell_size):
		tool.do_box(Vector3i(i, begin.y, begin.z), Vector3i(i + voxel.x - 1, end.y, end.z))
		tool.do_box(Vector3i(i + voxel_end.x, begin.y, begin.z), Vector3i(i + cell_size - 1, end.y, end.z))
		tool.do_box(Vector3i(begin.x, begin.y, i), Vector3i(end.x, end.y, i + voxel.z - 1))
		tool.do_box(Vector3i(begin.x, begin.y, i + voxel_end.z), Vector3i(end.x, end.y, i + cell_size - 1))
	await _settle()
	_check(_get_count() == before.size(), "%d instances instead of %d after editing air" % [
		_get_count(), before.size()
	])

	# The voxels of half of the models, one by one
	for x in range(-HALF_SIDE, 0, cell_size):
		for z in range(-HALF_SIDE, HALF_SIDE, cell_size):
			tool.do_box(voxel + Vector3i(x, 0, z), voxel + Vector3i(x, 0, z))
	await _settle()
	# None of the models reaches this position
	var removed := before.filter(func(p: Vector3) -> bool: return p.x < 0.0)
	var kept := before.filter(func(p: Vector3) -> bool: return p.x >= 0.0)
	_check(removed.size() > 200 and kept.size() > 200, "there are instances to remove and to keep")
	_check(_get_count() == kept.size(), "%d instances instead of %d after digging" % [_get_count(), kept.size()])
	if kind != Kind.NO_BODY:
		_check_positions(_get_positions(), removed, kept, "after digging")
	if kind != Kind.BODY:
		item.set("collision_shapes", [BoxShape3D.new(), Transform3D()])
	await _reload_blocks()
	_check_positions(_get_positions(), removed, kept, "after loading")
	await _remove_terrain()
	_custom_generator = null
	_custom_blocky_library = null


## When the ground of instances is a model from the next block, an edit in that block removes them
func _test_ground_of_model_in_next_block(terrain_type: String, mesh_block_size: int, kind: Kind) -> void:
	if not _begin_case("ground, model in the next block, %s, mesh blocks of %d, %s" % [
		terrain_type, mesh_block_size, Kind.find_key(kind)
	]):
		return
	var generator_with_models := BorderModelsGenerator.new()
	generator_with_models.mesh_block_size = mesh_block_size
	_custom_generator = generator_with_models
	_custom_blocky_library = _create_large_model_library()
	var item := _create_shapes_item(0)
	item.generator.density = 2.0
	item.generator.max_slope_degrees = 45.0
	await _create_terrain(terrain_type, mesh_block_size, item)
	var before := _get_positions()
	await _remove_terrain()
	var generator := item.generator
	item = _create_item(kind, 0)
	item.generator = generator
	await _create_terrain(terrain_type, mesh_block_size, item)

	# On the floor and below the models
	var is_below_model := func(p: Vector3) -> bool:
		var x := fposmod(p.x, 2.0 * mesh_block_size) - mesh_block_size
		var z := fposmod(p.z, 8.0)
		return absf(p.y) < 0.05 and x > 0.05 and x < 1.45 and z > 4.05 and z < 4.95
	var below := before.filter(is_below_model)
	_check(below.size() > 25, "there are instances below models (%d)" % below.size())

	# The models hold them without the floor
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 0
	for x in range(-HALF_SIDE + mesh_block_size, HALF_SIDE, 2 * mesh_block_size):
		for z in range(-HALF_SIDE, HALF_SIDE, 8):
			tool.do_box(Vector3i(x, -1, z + 4), Vector3i(x + 1, -1, z + 4))
	await _settle()
	var count := _get_count()
	if kind != Kind.NO_BODY:
		_check_positions(_get_positions(), [], below, "after digging the floor")
	# What is removed next must be saved, although the edited voxels are in other blocks
	_terrain.save_modified_blocks()
	await _settle()

	for x in range(-HALF_SIDE + mesh_block_size, HALF_SIDE, 2 * mesh_block_size):
		for z in range(-HALF_SIDE, HALF_SIDE, 8):
			tool.do_box(Vector3i(x - 1, 0, z + 4), Vector3i(x - 1, 0, z + 4))
	await _settle()
	_check(_get_count() <= count - below.size(), "%d instances instead of up to %d" % [
		_get_count(), count - below.size()
	])
	if kind != Kind.NO_BODY:
		_check_positions(_get_positions(), below, [], "after digging the models")
	if kind != Kind.BODY:
		item.set("collision_shapes", [BoxShape3D.new(), Transform3D()])
	await _reload_blocks()
	# There can be new ones on the floor that was covered by the voxels of the models
	_check_positions(_get_positions(), below, [], "after loading")
	await _remove_terrain()
	_custom_generator = null
	_custom_blocky_library = null


func _create_shapes_item(lod_index: int) -> VoxelInstanceLibraryItem:
	var item := _create_item(Kind.BODY, lod_index)
	item.generator.max_slope_degrees = 180.0
	item.generator.density = 0.15
	return item


## The models are `CUBE`, a carpet, slabs, a post that is higher than a voxel, a cube smaller than a voxel and a fluid
func _create_blocky_library() -> VoxelBlockyLibrary:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	for box: AABB in [
		AABB(Vector3.ZERO, Vector3(1, 0.05, 1)),
		AABB(Vector3.ZERO, Vector3(1, 0.5, 1)),
		AABB(Vector3(0, 0.5, 0), Vector3(1, 0.5, 1)),
		AABB(Vector3(0.25, 0, 0.25), Vector3(0.5, 1.5, 0.5)),
		AABB(Vector3(0.2, 0.0, 0.2), Vector3(0.6, 0.6, 0.6)),
	]:
		library.add_model(_create_box_model(box))
	var fluid := VoxelBlockyModelFluid.new()
	fluid.fluid = VoxelBlockyFluid.new()
	fluid.transparency_index = 1
	library.add_model(fluid)
	library.bake()
	return library


## The models are `CUBE`, boxes 2 and 3.5 voxels high, `WIDE`, one reaching to the negative side, boxes slightly inset
## from the sides and from the bottom of the voxel, and a plant of two crossed quads that almost touch the sides
func _create_large_model_library() -> VoxelBlockyLibrary:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	for box: AABB in [
		AABB(Vector3.ZERO, Vector3(1, 2, 1)),
		AABB(Vector3.ZERO, Vector3(1, 3.5, 1)),
		AABB(Vector3.ZERO, Vector3(2.5, 1, 1)),
		AABB(Vector3(-1.5, 0, 0), Vector3(2.5, 1, 1)),
		AABB(Vector3(0.005, 0, 0.005), Vector3(0.99, 1, 0.99)),
		AABB(Vector3(0, 0.005, 0), Vector3(1, 0.995, 1)),
	]:
		library.add_model(_create_box_model(box))
	var surface := SurfaceTool.new()
	for i in 2:
		var quad := QuadMesh.new()
		quad.size = Vector2(0.99 * sqrt(2.0), 0.9)
		var basis := Basis(Vector3.UP, PI * (0.25 + 0.5 * i))
		surface.append_from(quad, 0, Transform3D(basis, Vector3(0.5, 0.45, 0.5)))
	var plant := VoxelBlockyModelMesh.new()
	plant.mesh = surface.commit()
	library.add_model(plant)
	library.bake()
	return library


func _create_box_model(box: AABB) -> VoxelBlockyModelMesh:
	var box_mesh := BoxMesh.new()
	box_mesh.size = box.size
	var surface := SurfaceTool.new()
	surface.append_from(box_mesh, 0, Transform3D(Basis(), box.get_center()))
	var model := VoxelBlockyModelMesh.new()
	model.mesh = surface.commit()
	return model


func _dig(area: Vector2) -> void:
	var tool := _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_SDF
	tool.mode = VoxelTool.MODE_REMOVE
	tool.do_box(
		Vector3i(int(area.x) - RADIUS, 0, int(area.y) - RADIUS),
		Vector3i(int(area.x) + RADIUS, 12 + int(_offset_along_normal), int(area.y) + RADIUS)
	)


func _check_positions(
	positions: Array[Vector3], unexpected: Array[Vector3], expected: Array[Vector3], when: String
) -> void:
	var wrong := unexpected.filter(func(p: Vector3) -> bool: return _has_near(positions, p))
	_check(wrong.is_empty(), "%d wrong instances %s, such as %s" % [wrong.size(), when, wrong.slice(0, 1)])
	var missing := expected.filter(func(p: Vector3) -> bool: return not _has_near(positions, p))
	_check(missing.is_empty(), "%d missing instances %s, such as %s" % [missing.size(), when, missing.slice(0, 1)])


## Bodies are only near the camera, and must be where instances are
func _check_distant_bodies(before: Array[Vector3]) -> void:
	var positions := _get_positions()
	_check(positions.size() > 0, "there are bodies near the camera")
	_check(positions.size() < _get_count(), "there are no bodies far from the camera")
	var wrong := positions.filter(func(p: Vector3) -> bool: return not _has_near(before, p))
	_check(wrong.is_empty(), "%d bodies are where no instance is, such as %s" % [wrong.size(), wrong.slice(0, 1)])


func _create_item(kind: Kind, lod_index: int) -> VoxelInstanceLibraryItem:
	var item: VoxelInstanceLibraryItem
	if kind == Kind.SCENE:
		var node := Node3D.new()
		var scene := PackedScene.new()
		scene.pack(node)
		node.free()
		item = VoxelInstanceLibrarySceneItem.new()
		item.scene = scene
	else:
		item = CallbackItem.new() if kind == Kind.BODY else VoxelInstanceLibraryMultiMeshItem.new()
		item.mesh = BoxMesh.new()
		if kind == Kind.BODY:
			item.removal_behavior = VoxelInstanceLibraryMultiMeshItem.REMOVAL_BEHAVIOR_CALLBACK
		if kind != Kind.NO_BODY:
			item.collision_shapes = [BoxShape3D.new(), Transform3D()]
		if kind == Kind.DISTANT_BODY:
			item.collision_distance = 8.0
	item.persistent = true
	item.lod_index = lod_index
	item.generator = VoxelInstanceGenerator.new()
	# Vertices can be exactly between two blocks
	item.generator.emit_mode = VoxelInstanceGenerator.EMIT_FROM_FACES
	item.generator.density = DENSITY
	# Not on the sides of the terrain
	item.generator.max_slope_degrees = 45.0
	item.generator.offset_along_normal = _offset_along_normal
	return item


## Its instances are at other positions than those of the first item
func _add_other_item(kind: Kind, lod_index: int) -> void:
	var item := _create_item(kind, lod_index)
	item.generator.offset_along_normal = 1.0
	_instancer.library.add_item(OTHER_ITEM_ID, item)
	await _settle()


func _create_terrain(terrain_type: String, mesh_block_size: int, item: VoxelInstanceLibraryItem) -> void:
	var bounds := AABB(Vector3(-HALF_SIDE, -64, -HALF_SIDE), Vector3(HALF_SIDE * 2, 128, HALF_SIDE * 2))
	if terrain_type in ["fixed", "blocky", "cubes"]:
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 256
		terrain.bounds = bounds
		terrain.mesh_block_size = mesh_block_size
		_terrain = terrain
	else:
		var terrain := VoxelLodTerrain.new()
		terrain.streaming_system = (
			VoxelLodTerrain.STREAMING_SYSTEM_LEGACY_OCTREE
			if terrain_type.ends_with("octree")
			else VoxelLodTerrain.STREAMING_SYSTEM_CLIPBOX
		)
		terrain.full_load_mode_enabled = terrain_type.begins_with("full load")
		terrain.lod_count = LOD_COUNT
		# All of the terrain has LOD 0
		terrain.lod_distance = 128.0
		terrain.view_distance = 256
		terrain.voxel_bounds = bounds
		terrain.mesh_block_size = mesh_block_size
		_terrain = terrain
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_SDF
	generator.voxel_type = CUBE
	if terrain_type.begins_with("blocky"):
		generator.channel = VoxelBuffer.CHANNEL_TYPE
	elif terrain_type == "cubes":
		generator.channel = VoxelBuffer.CHANNEL_COLOR
		# Opaque
		generator.voxel_type = 255
	generator.height = GROUND_HEIGHT
	_terrain.generator = generator if _custom_generator == null else _custom_generator
	DirAccess.remove_absolute(_database_path)
	if _memory_stream == null:
		_terrain.stream = VoxelStreamSQLite.new()
		_terrain.stream.database_path = _database_path
	else:
		_terrain.stream = _memory_stream
	if terrain_type.begins_with("blocky"):
		_terrain.mesher = VoxelMesherBlocky.new()
		_terrain.mesher.library = (
			_create_blocky_library() if _custom_blocky_library == null else _custom_blocky_library
		)
	elif terrain_type == "cubes":
		_terrain.mesher = VoxelMesherCubes.new()
	else:
		_terrain.mesher = VoxelMesherTransvoxel.new()
	_terrain.generate_collisions = false

	var library := VoxelInstanceLibrary.new()
	library.add_item(ITEM_ID, item)
	# Nothing to load and nothing to generate, which must not keep blocks waiting
	var empty_item := VoxelInstanceLibrarySceneItem.new()
	empty_item.scene = PackedScene.new()
	empty_item.persistent = true
	empty_item.lod_index = item.lod_index
	library.add_item(EMPTY_ITEM_ID, empty_item)
	_instancer = VoxelInstancer.new()
	_instancer.library = library
	_terrain.add_child(_instancer)
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 256
	_viewer.position = Vector3(0, GROUND_HEIGHT, 0)
	root.add_child(_terrain)
	root.add_child(_viewer)
	await _settle()


func _remove_terrain() -> void:
	if _memory_stream == null:
		(_terrain.stream as VoxelStreamSQLite).database_path = ""
	_viewer.queue_free()
	_terrain.queue_free()
	await process_frame


func _reload_blocks() -> void:
	_viewer.position.x = 100000.0
	await _settle()
	_check(_get_count() == 0, "blocks unload")
	_change_stream()
	_viewer.position.x = 0.0
	await _settle()


## Next blocks load from the file and not from a cache
func _change_stream() -> void:
	if _memory_stream != null:
		_terrain.stream = null
		_terrain.stream = _memory_stream
		return
	var stream: VoxelStreamSQLite = _terrain.stream
	stream.flush()
	stream.database_path = ""
	stream = VoxelStreamSQLite.new()
	stream.database_path = _database_path
	_terrain.stream = stream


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


func _get_count(item_id := ITEM_ID) -> int:
	return _instancer.debug_get_instance_counts().get(item_id, 0)


func _has_near(positions: Array[Vector3], position: Vector3) -> bool:
	return positions.any(func(p: Vector3) -> bool: return p.distance_to(position) < TOLERANCE)
