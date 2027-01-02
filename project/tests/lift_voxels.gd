extends SceneTree
## Tests VoxelToolTerrain.lift_connected_voxels, place_voxels and check_place_voxels from a script (fork addition, see
## FORK.md): light and meshes after each edit equal those of a terrain edited voxel by voxel, and each mesh block is
## built once for each edit. If the voxels are far apart, only the blocks that changed are modified and only the meshes
## that show them are built. Also the examples of the documentation, refusals, areas that are only partly loaded, saving, and calls that can't work.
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


## Remembers which blocks were saved. Nothing can be loaded.
class SaveCounter extends VoxelStreamScript:
	var _mutex := Mutex.new()
	var _saved: Array[Vector3i] = []

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _load_voxel_block(_out_buffer: VoxelBuffer, _position_in_blocks: Vector3i, _lod: int) -> int:
		return VoxelStream.RESULT_BLOCK_NOT_FOUND

	func _save_voxel_block(_buffer: VoxelBuffer, position_in_blocks: Vector3i, _lod: int) -> void:
		_mutex.lock()
		_saved.append(position_in_blocks)
		_mutex.unlock()

	## Sorted
	func take_saved() -> Array[Vector3i]:
		_mutex.lock()
		var saved := _saved.duplicate()
		_saved.clear()
		_mutex.unlock()
		saved.sort()
		return saved


class NotifyingTerrain extends VoxelTerrain:
	var edited_areas: Array[AABB] = []

	func _on_area_edited(area_origin: Vector3i, area_size: Vector3i) -> void:
		edited_areas.append(AABB(area_origin, area_size))


# Of the example in the documentation
const GRASS = 3

var _failed := false
var _library: VoxelBlockyTypeLibrary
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
	await _test_scattered(false, 16)
	await _test_scattered(false, 32)
	await _test_scattered(true, 16)
	await _test_partly_loaded()
	await _test_saving()
	_test_types()
	await _test_examples()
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


## Runs an edit, and checks that it was one edit and that each mesh block was built once at most. The number of mesh
## blocks that were built goes into `out_mesh_count[0]`.
func _check_edit(terrain: NotifyingTerrain, with_light: bool, what: String, edit: Callable,
		out_mesh_count := [0]) -> VoxelTransferResult:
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
	out_mesh_count[0] = builds.size()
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


## Along three sides of a box that has 32 blocks. Passes beside other blocks, and touches the ground.
func _get_scattered_positions() -> Array[Vector3i]:
	var positions: Array[Vector3i] = []
	for x in range(-30, 25):
		positions.append(Vector3i(x, 20, -17))
	for z in range(-17, 28):
		positions.append(Vector3i(25, 20, z))
	for y in 21:
		positions.append(Vector3i(25, y, 28))
	return positions


func _save(terrain: VoxelTerrain) -> Array[Vector3i]:
	var tracker := terrain.save_modified_blocks()
	await _wait_until("saving", func() -> bool: return tracker.is_complete())
	return (terrain.stream as SaveCounter).take_saved()


## Voxels that are in few of the blocks in the box around them
func _test_scattered(with_light: bool, mesh_block_size: int) -> void:
	var what := "Scattered, light %s, meshes of %d" % ["on" if with_light else "off", mesh_block_size]
	var positions := _get_scattered_positions()
	var changed := {}
	var near := {}
	for position in positions:
		changed[Vector3i((Vector3(position) / 16).floor())] = true
		for i in 27:
			var neighbor := position + Vector3i(i % 3 - 1, i / 3 % 3 - 1, i / 9 - 1)
			near[Vector3i((Vector3(neighbor) / mesh_block_size).floor())] = true
	var changed_blocks: Array[Vector3i] = []
	changed_blocks.assign(changed.keys())
	changed_blocks.sort()

	var viewer := _make_viewer(64)
	# Made voxel by voxel: with the voxels, and without them. The last one is for the edits.
	var expected: Array[Array] = []
	var terrain: NotifyingTerrain
	for i in 3:
		terrain = _make_terrain(with_light)
		terrain.mesh_block_size = mesh_block_size
		terrain.bounds = AABB(Vector3(-32, -32, -32), Vector3(64, 64, 64))
		terrain.stream = SaveCounter.new()
		await _settle(terrain, what + ": loading")
		var vt := _get_tool(terrain)
		# So each block has a mesh, and it can be seen if it is built
		for z in range(-24, 32, 16):
			for x in range(-24, 32, 16):
				for y in [8, 24]:
					vt.set_voxel(Vector3i(x, y, z), STONE)
		if i != 1:
			for position in positions:
				vt.set_voxel(position, BRICK)
		await _settle(terrain, what + ": voxels")
		if i < 2:
			expected.append([_get_voxels(terrain, with_light), _get_mesh_arrays(terrain)])
			terrain.free()
	_check(near.size() < expected[0][1].size(), what + ": all meshes change")
	await _save(terrain)

	var rules := VoxelConnectionRules.new()
	rules.set_voxel(BRICK)
	var vt := _get_tool(terrain)
	var found := vt.find_connected_voxels(positions[0], rules, 10000)
	_check(found.get_voxel_count() == positions.size(), what + ": search")
	var lifted: Array[VoxelTransferResult] = []
	var mesh_count := [0]
	var lift := func() -> VoxelTransferResult:
		lifted.append(vt.lift_connected_voxels(found))
		return lifted[0]
	var place := func() -> VoxelTransferResult:
		return vt.place_voxels(lifted[0].get_box_position(), lifted[0].get_buffer())
	for edit: Callable in [lift, place]:
		var edit_name := what + (": lifting" if edit == lift else ": placing")
		# Light of large boxes can take so long that meshes don't wait for it, then they are built twice
		await _check_edit(terrain, with_light, edit_name, edit, mesh_count)
		# New light can change more meshes, but not all
		_check(mesh_count[0] == near.size()
			or (with_light and mesh_count[0] > near.size() and mesh_count[0] < expected[0][1].size()),
			"%s: %d meshes were built, not %d" % [edit_name, mesh_count[0], near.size()])
		_check_same(terrain, with_light, expected[1 if edit == lift else 0], edit_name)
		var saved := await _save(terrain)
		_check(saved == changed_blocks, "%s: modified blocks: %s, not %s" % [edit_name, saved, changed_blocks])
	if with_light:
		found = vt.find_connected_voxels(positions[0], rules, 10000)
		var lift_and_turn_off := func() -> VoxelTransferResult:
			var result := vt.lift_connected_voxels(found)
			terrain.light_enabled = false
			return result
		await _check_edit(terrain, false, what + ": turned off while meshes wait for it", lift_and_turn_off, mesh_count)
		_check(mesh_count[0] == near.size(), "%s: %d meshes were built without it" % [what, mesh_count[0]])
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


## Example of VoxelToolTerrain.lift_connected_voxels in the class reference
func move_structure(vt: VoxelToolTerrain, start: Vector3i, rules: VoxelConnectionRules, motion: Vector3i) -> bool:
	var found := vt.find_connected_voxels(start, rules, 10000)
	var lifted := vt.lift_connected_voxels(found)
	if not lifted.is_ok():
		return false
	var origin := lifted.get_box_position()
	if vt.place_voxels(origin + motion, lifted.get_buffer()).is_ok():
		return true
	vt.place_voxels(origin, lifted.get_buffer())
	return false


## Example of "Moving structures" in doc/source/blocky_terrain.md
func turn_structure(vt: VoxelToolTerrain, start: Vector3i, rules: VoxelConnectionRules) -> bool:
	var found := vt.find_connected_voxels(start, rules, 10000)
	# This fails if the search was stopped, for example because there are more voxels
	var lifted := vt.lift_connected_voxels(found)
	if not lifted.is_ok():
		return false
	var origin := lifted.get_box_position()
	var buffer := lifted.get_buffer()
	# Types with a rotation attribute get the IDs of their turned variants.
	# With a VoxelBlockyLibrary, use buffer.rotate_90(Vector3i.AXIS_Y, 1) instead.
	var unmapped_ids := _library.rotate_buffer_90(buffer, 1)
	if unmapped_ids.size() > 0:
		print("These voxels keep their rotation: ", unmapped_ids)
	# Only air and grass may be replaced
	var placed := vt.place_voxels(origin, buffer, [GRASS])
	if placed.is_ok():
		return true
	print(placed.get_conflict_count(), " voxels are in the way")
	_library.rotate_buffer_90(buffer, -1)
	vt.place_voxels(origin, buffer)
	return false


func _test_examples() -> void:
	_library = VoxelBlockyTypeLibrary.new()
	var types: Array[VoxelBlockyType] = []
	for type_name: StringName in [&"air", &"stone", &"dirt", &"grass", &"chest"]:
		var type := VoxelBlockyType.new()
		type.unique_name = type_name
		type.base_model = VoxelBlockyModelEmpty.new() if type_name == &"air" else VoxelBlockyModelCube.new()
		types.append(type)
	types[4].attributes = [VoxelBlockyAttributeDirection.new()]
	_library.types = types
	_library.bake()
	_check(_library.get_model_index_default(&"grass") == GRASS, "the ID of grass")
	var get_chest := func(value: int) -> int: return _library.get_model_index_single_attribute(&"chest", value)
	var east: int = get_chest.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_X)
	var south: int = get_chest.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_Z)
	var up: int = get_chest.call(VoxelBlockyAttributeDirection.DIR_POSITIVE_Y)
	var dirt := _library.get_model_index_default(&"dirt")

	var viewer := _make_viewer(64)
	var terrain := _make_terrain(false)
	(terrain.mesher as VoxelMesherBlocky).library = _library
	await _settle(terrain, "examples: loading")
	var vt := _get_tool(terrain)
	var rules := VoxelConnectionRules.new()
	rules.set_voxels([dirt, east, south, up])
	var set_row := func(position: Vector3i, direction: Vector3i, ids: Array[int]) -> void:
		for i in ids.size():
			vt.set_voxel(position + i * direction, ids[i])
			vt.set_voxel_metadata(position + i * direction, i if ids[i] != 0 else null)
	var is_row := func(position: Vector3i, direction: Vector3i, ids: Array[int]) -> bool:
		for i in ids.size():
			if (vt.get_voxel(position + i * direction) != ids[i]
				or vt.get_voxel_metadata(position + i * direction) != (i if ids[i] != 0 else null)):
				return false
		return true
	var right := Vector3i(1, 0, 0)
	var forward := Vector3i(0, 0, 1)
	var start := Vector3i(-1, 5, 0)
	var moved_start := start + Vector3i(4, 6, -3)

	set_row.call(start, right, [east, up, dirt] as Array[int])
	_check(move_structure(vt, start, rules, moved_start - start), "example: moving")
	_check(is_row.call(moved_start, right, [east, up, dirt] as Array[int])
		and is_row.call(start, right, [0, 0, 0] as Array[int]), "example: moved voxels")
	vt.set_voxel(start + 2 * right, STONE)
	_check(not move_structure(vt, moved_start, rules, start - moved_start), "example: moving into something")
	_check(is_row.call(moved_start, right, [east, up, dirt] as Array[int])
		and is_row.call(start, right, [0, 0] as Array[int]), "example: not moved voxels")

	vt.set_voxel(moved_start + forward, GRASS)
	_check(turn_structure(vt, moved_start, rules), "example: turning")
	_check(is_row.call(moved_start, forward, [south, up, dirt] as Array[int])
		and vt.get_voxel(moved_start + right) == 0, "example: turned voxels")
	vt.set_voxel(moved_start + right, STONE)
	_check(not turn_structure(vt, moved_start, rules), "example: turning into something")
	_check(is_row.call(moved_start, forward, [south, up, dirt] as Array[int])
		and vt.get_voxel(moved_start + right) == STONE, "example: not turned voxels")
	terrain.free()
	viewer.free()
	await process_frame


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
