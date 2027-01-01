extends SceneTree
## Tests VoxelToolTerrain.get_top_voxels from a script (fork addition, see FORK.md): results before and after loading and
## after edits, the example of the class reference, and calls that can't work. Exits with 1 if anything is wrong. It
## prints some errors on purpose, for the calls that can't work.
##   godot --headless --path project -s res://tests/top_voxels.gd

const TIMEOUT_FRAMES := 3000
const NOT_LOADED := VoxelToolTerrain.TOP_VOXEL_NOT_LOADED
const NOT_FOUND := VoxelToolTerrain.TOP_VOXEL_NOT_FOUND

var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _create_terrain(format: VoxelFormat = null) -> VoxelTerrain:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), VoxelBlockyModelCube.new()]
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = 0.0
	var terrain := VoxelTerrain.new()
	if format != null:
		terrain.format = format
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 64
	terrain.bounds = AABB(Vector3(-48, -64, -48), Vector3(96, 128, 96))
	root.add_child(terrain)
	return terrain


## Each column has this result
func _has_only(tops: PackedInt32Array, column_count: int, height: int, id: int) -> bool:
	if tops.size() != 2 * column_count:
		return false
	for i in range(0, tops.size(), 2):
		if tops[i] != height or tops[i + 1] != id:
			return false
	return true


## The example of the class reference. Returns the positions and IDs of the ground.
func _get_ground(terrain: VoxelTerrain) -> Dictionary:
	var ground := {}
	var vt: VoxelToolTerrain = terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var origin := Vector3i(-32, -64, -32)
	var size := Vector3i(64, 128, 64)
	var tops := vt.get_top_voxels(origin, size, [1, 2, 3])
	for dz in size.z:
		for dx in size.x:
			var i := 2 * (dx + dz * size.x)
			if tops[i + 1] == -1:
				# Nothing found, or not loaded. Could be tried again later.
				continue
			var ground_position := Vector3i(origin.x + dx, tops[i], origin.z + dz)
			var ground_id := tops[i + 1]
			ground[ground_position] = ground_id
	return ground


func _run() -> void:
	_check(NOT_LOADED == -2147483648 and NOT_FOUND == -2147483647, "wrong constants")

	var terrain := _create_terrain()
	var vt: VoxelToolTerrain = terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var origin := Vector3i(-32, -64, -32)
	var size := Vector3i(64, 128, 64)

	# Nothing is loaded without a viewer, and the generator is not asked
	_check(_has_only(vt.get_top_voxels(origin, size, [1]), 64 * 64, NOT_LOADED, -1), "wrong result before loading")
	_check(_get_ground(terrain).is_empty(), "the example found ground before loading")

	var viewer := VoxelViewer.new()
	viewer.view_distance = 64
	root.add_child(viewer)
	var frame := 0
	while not vt.is_area_editable(AABB(origin, size)):
		frame += 1
		if frame > TIMEOUT_FRAMES:
			printerr("FAIL: the terrain did not load")
			quit(1)
			return
		await process_frame

	_check(_has_only(vt.get_top_voxels(origin, size, [1]), 64 * 64, -1, 1), "wrong result after loading")
	_check(_has_only(vt.get_top_voxels(origin, size, [2]), 64 * 64, NOT_FOUND, -1), "found an ID that is not there")
	_check(_has_only(vt.get_top_voxels(origin, size, []), 64 * 64, NOT_FOUND, -1), "found something without IDs")
	_check(_has_only(vt.get_top_voxels(Vector3i(0, 1000, 0), Vector3i(3, 5, 2), [0]), 6, 1004, 0),
		"wrong result outside of the bounds")

	# Edits count right away, and columns are in the documented order
	vt.value = 2
	vt.do_point(Vector3i(5, 20, -7))
	vt.value = 0
	vt.do_box(Vector3i(8, -3, 9), Vector3i(8, 5, 9))
	var tops := vt.get_top_voxels(origin, size, [2, 1])
	var i := 2 * ((5 - origin.x) + (-7 - origin.z) * size.x)
	_check(tops[i] == 20 and tops[i + 1] == 2, "a placed voxel was not found")
	i = 2 * ((8 - origin.x) + (9 - origin.z) * size.x)
	_check(tops[i] == -4 and tops[i + 1] == 1, "wrong height in a hole")
	var ground := _get_ground(terrain)
	_check(ground.size() == 64 * 64 and ground.get(Vector3i(5, 20, -7)) == 2 and ground.get(Vector3i(8, -4, 9)) == 1
		and ground.get(Vector3i(0, -1, 0)) == 1, "the example gives a wrong result")

	# The channel of the tool is used
	vt.channel = VoxelBuffer.CHANNEL_DATA6
	_check(_has_only(vt.get_top_voxels(origin, size, [1]), 64 * 64, NOT_FOUND, -1), "another channel was searched")
	vt.channel = VoxelBuffer.CHANNEL_TYPE

	# The most columns and IDs
	var all_ids := PackedInt32Array(range(65536))
	_check(vt.get_top_voxels(Vector3i(-512, 0, -512), Vector3i(1024, 1, 1024), all_ids).size() == 2 * 1024 * 1024,
		"the largest area does not work")

	print("Errors from here are expected")
	_check_error(vt, origin, Vector3i(0, 1, 1), [1], "width of 0")
	_check_error(vt, origin, Vector3i(1, 0, 1), [1], "height of 0")
	_check_error(vt, origin, Vector3i(1, 1, -1), [1], "negative depth")
	_check_error(vt, origin, Vector3i(-1, 1, -1), [1], "two negative sizes")
	_check_error(vt, origin, Vector3i(1024, 1, 1025), [1], "too many columns")
	_check_error(vt, origin, Vector3i(65536, 1, 65536), [1], "a number of columns with more than 32 bits")
	_check_error(vt, Vector3i(0, 2147483647, 0), Vector3i(1, 1, 1), [1], "too high")
	_check_error(vt, Vector3i(2147483647, 0, 0), Vector3i(1, 1, 1), [1], "too far along X")
	_check_error(vt, Vector3i(0, 0, 2147483647), Vector3i(1, 1, 1), [1], "too far along Z")
	_check_error(vt, Vector3i(0, NOT_FOUND, 0), Vector3i(1, 1, 1), [1], "too low")
	_check_error(vt, origin, size, [1, -1], "negative ID")
	_check_error(vt, origin, size, [65536, 1], "ID above 65535")
	all_ids.append(0)
	_check_error(vt, origin, size, all_ids, "too many IDs")

	var format := VoxelFormat.new()
	format.set_channel_depth(VoxelBuffer.CHANNEL_COLOR, VoxelBuffer.DEPTH_32_BIT)
	var deep_terrain := _create_terrain(format)
	var deep_tool: VoxelToolTerrain = deep_terrain.get_voxel_tool()
	deep_tool.channel = VoxelBuffer.CHANNEL_COLOR
	_check_error(deep_tool, origin, size, [1], "32 bit channel")

	if _failed:
		quit(1)
		return
	print("Top voxels test passed")
	quit(0)


func _check_error(
		vt: VoxelToolTerrain, position: Vector3i, size: Vector3i, ids: PackedInt32Array, what: String) -> void:
	_check(vt.get_top_voxels(position, size, ids).is_empty(), "no empty result: " + what)
