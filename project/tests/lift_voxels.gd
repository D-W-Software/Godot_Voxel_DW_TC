extends SceneTree
## Tests VoxelToolTerrain.lift_connected_voxels, place_voxels and check_place_voxels from a script (fork addition, see
## FORK.md): light and meshes after each edit equal those of a terrain edited voxel by voxel, and each mesh block is
## built once for each edit. Also refusals, areas that are only partly loaded, saving, and calls that can't work.
## Exits with 1 if anything is wrong. It prints some errors on purpose.
##   godot --headless --path project -s res://tests/lift_voxels.gd

const STONE := 1
const LAMP := 2
const BRICK := 3
const SLAB := 4
const LIGHT_CHANNEL := VoxelBuffer.CHANNEL_DATA7
const TIME_LIMIT_MSEC := 60000
## After this long, edits are meshed even if their light is not computed yet, and again when it is
const EDIT_MESH_DELAY_MSEC := 100
const MAX_ATTEMPTS := 5
const QUIET_FRAMES := 20
const AREA_POSITION := Vector3i(-32, -16, -32)
const AREA_SIZE := Vector3i(64, 48, 64)


class FlatStone extends VoxelGeneratorScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		if origin.y < 0:
			out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)


class NotifyingTerrain extends VoxelTerrain:
	var edited_areas: Array[AABB] = []

	func _on_area_edited(area_origin: Vector3i, area_size: Vector3i) -> void:
		edited_areas.append(AABB(area_origin, area_size))


var _failed := false
var _region_dir := "user://lift_voxels_regions_%d" % OS.get_process_id()


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	# The first terrain starts the processing of VoxelEngine, which tells tasks where viewers are
	root.add_child(VoxelTerrain.new())
	for i in 3:
		await process_frame
	await _test_edits(false)
	await _test_edits(true)
	await _test_partly_loaded()
	await _test_saving()
	_test_types()
	await _test_refusals()
	print("Lift voxels test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> bool:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)
	return ok


func _make_terrain(with_light: bool) -> NotifyingTerrain:
	var lamp := VoxelBlockyModelCube.new()
	lamp.light_emission = 14
	var slab := VoxelBlockyModelCube.new()
	slab.height = 0.5
	var library := VoxelBlockyLibrary.new()
	library.models = [
		VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), lamp, VoxelBlockyModelCube.new(), slab]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = with_light
	var terrain := NotifyingTerrain.new()
	terrain.mesher = mesher
	terrain.generator = FlatStone.new()
	terrain.max_view_distance = 64
	terrain.bounds = AABB(AREA_POSITION, AREA_SIZE)
	terrain.generate_collisions = false
	terrain.light_enabled = with_light
	terrain.area_edit_notification_enabled = true
	root.add_child(terrain)
	return terrain


func _make_viewer(distance: int, position := Vector3()) -> VoxelViewer:
	var viewer := VoxelViewer.new()
	viewer.view_distance = distance
	viewer.position = position
	root.add_child(viewer)
	return viewer


func _get_tool(terrain: VoxelTerrain) -> VoxelToolTerrain:
	var vt: VoxelToolTerrain = terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	return vt


func _wait_until(what: String, condition: Callable) -> bool:
	var deadline := Time.get_ticks_msec() + TIME_LIMIT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > deadline:
			return _check(false, what + ": timed out")
		await process_frame
	return true


func _is_idle(terrain: VoxelTerrain) -> bool:
	for count: int in VoxelEngine.get_stats().tasks.values():
		if count > 0:
			return false
	var s := terrain.get_statistics()
	return s.light_unlit_blocks == 0 and s.light_queued_blocks == 0 and s.light_tasks_running == 0


func _settle(terrain: VoxelTerrain, what: String) -> bool:
	# In an array because lambdas get copies of local variables
	var quiet := [0]
	return await _wait_until(what, func() -> bool:
		quiet[0] = quiet[0] + 1 if terrain.is_area_meshed(terrain.bounds) and _is_idle(terrain) else 0
		return quiet[0] >= QUIET_FRAMES)


## Current mesh of each mesh block that has one, by name. Meshing a block again gives it another Mesh object.
func _get_meshes(terrain: VoxelTerrain) -> Dictionary:
	var node := terrain.convert_to_nodes(VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
	var meshes := {}
	for child in node.get_children():
		meshes[String(child.name)] = child.mesh
	node.free()
	return meshes


func _get_mesh_arrays(terrain: VoxelTerrain) -> Dictionary:
	var meshes := _get_meshes(terrain)
	for block_name: String in meshes:
		var arrays := []
		for surface: int in meshes[block_name].get_surface_count():
			arrays.append(meshes[block_name].surface_get_arrays(surface))
		meshes[block_name] = arrays
	return meshes


## All voxels with their metadata, as bytes
func _get_voxels(terrain: VoxelTerrain, with_light: bool) -> PackedByteArray:
	var buffer := VoxelBuffer.new()
	buffer.create(AREA_SIZE.x, AREA_SIZE.y, AREA_SIZE.z)
	_get_tool(terrain).copy(AREA_POSITION, buffer, 0xff if with_light else 0xff & ~(1 << LIGHT_CHANNEL), true)
	buffer.compress_uniform_channels()
	return VoxelBlockSerializer.serialize_to_byte_array(buffer, VoxelBlockSerializer.COMPRESSION_NONE)


## Position -> [ID, metadata]. Over the borders of blocks, beside the ground, with a lamp.
func _get_structure() -> Dictionary:
	var voxels := {}
	for y in 14:
		voxels[Vector3i(-1, y + 6, 0)] = [BRICK, null]
	for x in 9:
		voxels[Vector3i(x - 1, 19, 0)] = [SLAB, {"x": x}]
	for z in 5:
		voxels[Vector3i(7, 18, z - 2)] = [LAMP if z == 4 else BRICK, "z%d" % z]
	return voxels


func _set_voxels(terrain: VoxelTerrain, voxels: Dictionary, offset := Vector3i(), turns := 0) -> void:
	var vt := _get_tool(terrain)
	for position: Vector3i in voxels:
		var turned := position
		for i in turns:
			turned = Vector3i(-turned.z, turned.y, turned.x)
		vt.set_voxel(turned + offset, voxels[position][0])
		vt.set_voxel_metadata(turned + offset, voxels[position][1])


func _find(terrain: VoxelTerrain) -> VoxelConnectionResult:
	var rules := VoxelConnectionRules.new()
	rules.set_voxels([LAMP, BRICK, SLAB])
	return _get_tool(terrain).find_connected_voxels(Vector3i(-1, 10, 0), rules, 10000)


## Runs an edit, and checks that it was one edit and that each mesh block was built once at most
func _check_edit(terrain: NotifyingTerrain, with_light: bool, what: String, edit: Callable) -> VoxelTransferResult:
	terrain.edited_areas.clear()
	var meshes := _get_meshes(terrain)
	# All objects are kept, so none gets the place of another
	var builds := {}
	var begin := Time.get_ticks_msec()
	var result: VoxelTransferResult = edit.call()
	var state := {"meshes": meshes, "last_build": begin, "quiet": 0}
	await _wait_until(what, func() -> bool:
		var new_meshes := _get_meshes(terrain)
		# Blocks without voxels have no mesh. Losing it counts as being built.
		for block_name: String in new_meshes.merged(state.meshes):
			if new_meshes.get(block_name) != state.meshes.get(block_name):
				if not builds.has(block_name):
					builds[block_name] = []
				builds[block_name].append(new_meshes.get(block_name))
				state.last_build = Time.get_ticks_msec()
		state.meshes = new_meshes
		state.quiet = state.quiet + 1 if _is_idle(terrain) else 0
		return state.quiet >= QUIET_FRAMES)
	_check(result != null and result.is_ok() and result.get_status() == VoxelTransferResult.STATUS_OK, what + ": status")
	_check(terrain.edited_areas == [AABB(result.get_box_position(), result.get_box_size())],
		"%s: edited areas: %s" % [what, terrain.edited_areas])
	_check(builds.size() >= 2, "%s: only %d mesh blocks were built" % [what, builds.size()])
	var most_builds := 0
	for block_name: String in builds:
		most_builds = maxi(most_builds, builds[block_name].size())
	var msec: int = state.last_build - begin
	print("%s: %d mesh blocks built, %d times at most, the last after %d ms" % [what, builds.size(), most_builds, msec])
	if most_builds > 1:
		# With light, they are built twice if the computer is too slow to light them in time
		_check(with_light and msec >= EDIT_MESH_DELAY_MSEC, what + ": mesh blocks were built several times")
		return null
	return result


func _check_same(terrain: VoxelTerrain, with_light: bool, expected: Array, what: String) -> void:
	_check(_get_voxels(terrain, with_light) == expected[0], what + ": voxels, metadata or light are wrong")
	_check(_get_mesh_arrays(terrain) == expected[1], what + ": meshes are wrong")


func _test_edits(with_light: bool) -> void:
	var what := "With light" if with_light else "Without light"
	var viewer := _make_viewer(64)
	var turned_offset := Vector3i(-10, -3, 5)
	# Made voxel by voxel: with the structure, without it, and with the structure elsewhere
	var expected: Array[Array] = []
	for i in 3:
		var reference := _make_terrain(with_light)
		await _settle(reference, what + ": loading")
		var vt := _get_tool(reference)
		if i == 0:
			_set_voxels(reference, _get_structure())
		elif i == 2:
			_set_voxels(reference, _get_structure(), turned_offset, 1)
		vt.set_voxel(Vector3i(3, 0, 3), STONE)
		await _settle(reference, what + ": reference")
		expected.append([_get_voxels(reference, with_light), _get_mesh_arrays(reference)])
		reference.free()
	_check(expected[0][0] != expected[1][0] and expected[0][1] != expected[1][1], "the structure changes nothing")

	var terrain := _make_terrain(with_light)
	await _settle(terrain, what + ": loading")
	_set_voxels(terrain, _get_structure())
	_get_tool(terrain).set_voxel(Vector3i(3, 0, 3), STONE)
	await _settle(terrain, what + ": structure")
	_check_same(terrain, with_light, expected[0], what + ": before")
	var completed := false
	for attempt in MAX_ATTEMPTS:
		var vt := _get_tool(terrain)
		var found := _find(terrain)
		# In an array because lambdas get copies of local variables
		var lifted_voxels := [found]
		_check(found.is_finished() and found.get_voxel_count() == _get_structure().size(), what + ": search")
		# The tool can have another channel than the search had
		vt.channel = VoxelBuffer.CHANNEL_COLOR
		var results: Array[VoxelTransferResult] = []
		var buffers: Array[VoxelBuffer] = []
		var lift := func() -> VoxelTransferResult:
			var r := vt.lift_connected_voxels(lifted_voxels[0])
			buffers.append(r.get_buffer())
			return r
		results.append(await _check_edit(terrain, with_light, what + ": lifting", lift))
		_check_same(terrain, with_light, expected[1], what + ": lifted")
		vt.channel = VoxelBuffer.CHANNEL_TYPE
		var place := func(position: Vector3i) -> VoxelTransferResult: return vt.place_voxels(position, buffers[-1])

		# Turned around the origin and moved
		var size := buffers[0].get_size()
		buffers[0].rotate_90(Vector3i.AXIS_Y, 1)
		var box_position := found.get_box_position()
		var turned_position := Vector3i(-box_position.z - size.z + 1, box_position.y, box_position.x) + turned_offset
		_check(vt.check_place_voxels(turned_position, buffers[0]).is_ok(), what + ": check")
		results.append(await _check_edit(terrain, with_light, what + ": placing elsewhere",
			place.bind(turned_position)))
		_check_same(terrain, with_light, expected[2], what + ": placed elsewhere")

		var rules := VoxelConnectionRules.new()
		rules.set_voxels([LAMP, BRICK, SLAB])
		lifted_voxels[0] = vt.find_connected_voxels(Vector3i(0, 10, -1) + turned_offset, rules, 10000)
		results.append(await _check_edit(terrain, with_light, what + ": lifting again", lift))
		buffers[-1].rotate_90(Vector3i.AXIS_Y, -1)
		results.append(await _check_edit(terrain, with_light, what + ": placing back", place.bind(box_position)))
		_check_same(terrain, with_light, expected[0], what + ": placed back")
		completed = not results.has(null)
		if completed or _failed:
			break
	_check(completed, what + ": mesh blocks were built several times in each attempt")
	terrain.free()
	viewer.free()
	await process_frame


## A corner of the box around the voxels is in blocks that are not loaded, but all voxels are in loaded ones
func _test_partly_loaded() -> void:
	var viewers: Array[VoxelViewer] = []
	for position: Vector3 in [Vector3(-72, 8, 8), Vector3(8, 8, 8), Vector3(8, 8, 88)]:
		viewers.append(_make_viewer(40, position))
	var terrain := _make_terrain(false)
	terrain.bounds = AABB(Vector3(-128, -32, -128), Vector3(256, 64, 256))
	var vt := _get_tool(terrain)
	var boxes := [AABB(Vector3(-72, 4, 8), Vector3(81, 1, 1)), AABB(Vector3(8, 4, 8), Vector3(1, 1, 81))]
	await _wait_until("partly loaded", func() -> bool: return vt.is_area_editable(boxes[0]) and vt.is_area_editable(boxes[1]))
	vt.value = BRICK
	vt.do_box(Vector3i(-72, 4, 8), Vector3i(8, 4, 8))
	vt.do_box(Vector3i(8, 4, 8), Vector3i(8, 4, 88))
	_check(not vt.is_area_editable(AABB(Vector3(-72, 4, 80), Vector3.ONE)),
		"the corner is loaded")
	var rules := VoxelConnectionRules.new()
	rules.set_voxel(BRICK)
	var found := vt.find_connected_voxels(Vector3i(8, 4, 8), rules, 1000)
	var lifted := vt.lift_connected_voxels(found)
	_check(found.get_voxel_count() == 161 and lifted.is_ok(), "voxels beside an area that is not loaded")
	_check(lifted.get_box_size() == Vector3i(81, 1, 81) and vt.get_voxel(Vector3i(-72, 4, 8)) == 0, "the box is wrong")
	var moved := vt.place_voxels(Vector3i(-72, 5, 8), lifted.get_buffer())
	_check(moved.is_ok() and vt.get_voxel(Vector3i(8, 5, 88)) == BRICK, "placing beside an area that is not loaded")
	# Now the corner has voxels
	lifted.get_buffer().rotate_90(Vector3i.AXIS_Y, 2)
	_check(vt.place_voxels(Vector3i(-72, 7, 8), lifted.get_buffer()).get_status()
		== VoxelTransferResult.STATUS_NOT_LOADED, "placing in an area that is not loaded")
	_check(vt.get_voxel(Vector3i(8, 7, 88)) == 0 and vt.get_voxel(Vector3i(-72, 7, 8)) == 0, "a part was placed")
	terrain.free()
	for viewer in viewers:
		viewer.free()
	await process_frame


func _remove_dir(path: String) -> void:
	if not DirAccess.dir_exists_absolute(path):
		return
	for dir in DirAccess.get_directories_at(path):
		_remove_dir(path.path_join(dir))
	for file in DirAccess.get_files_at(path):
		DirAccess.remove_absolute(path.path_join(file))
	DirAccess.remove_absolute(path)


func _test_saving() -> void:
	_remove_dir(_region_dir)
	var viewer := _make_viewer(64)
	var saved := PackedByteArray()
	# Saves the structure, lifts and places it, then loads it
	for i in 3:
		var terrain := _make_terrain(false)
		var stream := VoxelStreamRegionFiles.new()
		stream.directory = _region_dir
		terrain.stream = stream
		await _settle(terrain, "saving: loading")
		var vt := _get_tool(terrain)
		if i == 0:
			_set_voxels(terrain, _get_structure())
		elif i == 1:
			var lifted := vt.lift_connected_voxels(_find(terrain), SLAB)
			_check(lifted.is_ok() and vt.get_voxel(Vector3i(-1, 10, 0)) == SLAB, "the replacement is wrong")
			_check(vt.place_voxels(lifted.get_box_position() + Vector3i(-12, 2, 9), lifted.get_buffer()).is_ok(),
				"saving: placing")
			saved = _get_voxels(terrain, false)
		else:
			_check(_get_voxels(terrain, false) == saved, "what was lifted and placed is not saved")
		var tracker := terrain.save_modified_blocks()
		await _wait_until("saving", func() -> bool: return tracker.is_complete())
		terrain.free()
		await process_frame
	viewer.free()
	_remove_dir(_region_dir)


func _test_types() -> void:
	var direction := VoxelBlockyAttributeDirection.new()
	var type := VoxelBlockyType.new()
	type.unique_name = &"chest"
	type.base_model = VoxelBlockyModelCube.new()
	type.attributes = [direction]
	var air := VoxelBlockyType.new()
	air.unique_name = &"air"
	var library := VoxelBlockyTypeLibrary.new()
	library.types = [air, type]
	library.bake()
	var get_id := func(value: int) -> int: return library.get_model_index_single_attribute(&"chest", value)
	var buffer := VoxelBuffer.new()
	buffer.create(3, 1, 1)
	buffer.set_voxel(get_id.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_X), 0, 0, 0)
	buffer.set_voxel(get_id.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_Y), 1, 0, 0)
	buffer.set_voxel(1000, 2, 0, 0)
	var up: int = get_id.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_Y)
	_check(library.rotate_buffer_90(buffer, 1) == PackedInt32Array([up, 1000]), "IDs that were not mapped")
	_check(buffer.get_size() == Vector3i(1, 1, 3), "the size of the turned buffer")
	_check(buffer.get_voxel(0, 0, 0) == get_id.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_Z), "the turned ID")
	_check(buffer.get_voxel(0, 0, 1) == up and buffer.get_voxel(0, 0, 2) == 1000, "IDs must remain")


func _test_refusals() -> void:
	var viewer := _make_viewer(64)
	var terrain := _make_terrain(false)
	await _settle(terrain, "refusals: loading")
	_set_voxels(terrain, _get_structure())
	await _settle(terrain, "refusals: structure")
	var vt := _get_tool(terrain)
	var found := _find(terrain)
	var copy := VoxelBuffer.new()
	var size := found.get_box_size()
	copy.create(size.x, size.y, size.z)
	vt.copy(found.get_box_position(), copy, 0xff, true)
	var position := found.get_box_position()
	vt.set_voxel(Vector3i(-1, 12, 0), STONE)
	vt.set_voxel(Vector3i(3, 19, 0), 0)
	var before := _get_voxels(terrain, true)
	terrain.edited_areas.clear()

	var changed := vt.lift_connected_voxels(found)
	_check(changed.get_status() == VoxelTransferResult.STATUS_VOXELS_CHANGED and not changed.is_ok(), "changed voxels")
	_check(changed.get_buffer() == null and changed.get_conflict_count() == 2, "the result of changed voxels")
	var conflicts := Array(changed.get_conflict_positions())
	_check(conflicts.has(Vector3(-1, 12, 0)) and conflicts.has(Vector3(3, 19, 0))
		and Vector3(changed.get_conflict_position(1)) == conflicts[1], "positions of changed voxels")
	for result: VoxelTransferResult in [vt.check_place_voxels(position, copy), vt.place_voxels(position, copy)]:
		_check(result.get_status() == VoxelTransferResult.STATUS_OVERLAP
			and result.get_conflict_count() == _get_structure().size() - 1, "overlap")
	_check(vt.check_place_voxels(position, copy, [STONE, LAMP, BRICK, SLAB]).is_ok(), "replaceable voxels")
	_check(vt.place_voxels(Vector3i(1000, 0, 0), copy).get_status() == VoxelTransferResult.STATUS_OUT_OF_BOUNDS,
		"out of bounds")
	_check(vt.place_voxels(Vector3i(2147483647, -2147483648, 0), copy).get_status()
		== VoxelTransferResult.STATUS_OUT_OF_BOUNDS, "far out of bounds")
	var rules := VoxelConnectionRules.new()
	rules.set_voxels([LAMP, BRICK, SLAB])
	_check(vt.lift_connected_voxels(vt.find_connected_voxels(Vector3i(-1, 15, 0), rules, 2)).get_status()
		== VoxelTransferResult.STATUS_SEARCH_NOT_FINISHED, "a search that was stopped")
	var empty := VoxelBuffer.new()
	empty.create(2, 2, 2)
	_check(vt.place_voxels(position, empty).get_status() == VoxelTransferResult.STATUS_EMPTY, "only air")

	print("Errors from here are expected")
	_check(vt.lift_connected_voxels(null) == null, "nothing to lift")
	for value: int in [-1, 65536, 1 << 32]:
		_check(vt.lift_connected_voxels(found, value) == null, "replacement %d" % value)
		if value < 1 << 32:
			_check(vt.place_voxels(position, copy, [value]) == null, "replaceable ID %d" % value)
	_check(vt.place_voxels(position, null) == null and vt.check_place_voxels(position, null) == null, "no buffer")
	_check(changed.get_conflict_position(2) == Vector3i(), "a conflict that is not there")
	_check(terrain.edited_areas.is_empty(), "a refused edit was reported as edit")
	_check(_get_voxels(terrain, true) == before, "a refused edit changed something")
	# A searched distance counts as finished
	var near := vt.find_connected_voxels(Vector3i(-1, 15, 0), rules, 100, Vector3i(-1, -1, -1), 1)
	_check(vt.lift_connected_voxels(near).is_ok() and vt.get_voxel(Vector3i(-1, 17, 0)) == BRICK, "limited distance")
	terrain.free()
	viewer.free()
