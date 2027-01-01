extends SceneTree
## Tests that VoxelTool writes `eraser_value` with each shape in MODE_REMOVE, and `value` in the other modes, if voxels
## are blocky. Fork addition (see FORK.md).
##   godot --headless --path project -s res://tests/erase_shapes.gd

const TIME_LIMIT_MSEC := 20000
const GROUND := 1
const VALUE := 2
const ORIGIN := Vector3i(-16, -16, -16)
const SIZE := 32

var _tool: VoxelTool
## Corner of the edited area in the coordinates of the tool
var _origin: Vector3i
var _failed := false


func _initialize() -> void:
	_run()


func _run() -> void:
	# Positions inside of the area, in the middle of it
	var center := Vector3(16, 16, 16)
	var mesh_sdf := VoxelMeshSDF.new()
	var box_mesh := BoxMesh.new()
	box_mesh.size = Vector3(8, 6, 4)
	mesh_sdf.mesh = box_mesh
	mesh_sdf.cell_count = 24
	mesh_sdf.bake()
	_check(mesh_sdf.is_baked(), "the mesh is baked")

	var point := func() -> void: _tool.do_point(_origin + Vector3i(center))
	var box := func() -> void: _tool.do_box(_origin + Vector3i(9, 10, 11), _origin + Vector3i(20, 18, 17))
	var sphere := func() -> void: _tool.do_sphere(Vector3(_origin) + center, 6.5)
	var hemisphere := func() -> void:
		_tool.call(&"do_hemisphere", Vector3(_origin) + center, 7.0, Vector3.UP, 1.0)
	var path := func() -> void:
		var from := Vector3(_origin) + Vector3(8, 9, 10)
		_tool.do_path(PackedVector3Array([from, from + Vector3(12, 4, 5), from + Vector3(13, 13, 8)]),
				PackedFloat32Array([2.0, 3.0, 2.5]))
	var mesh := func() -> void: _tool.do_mesh(mesh_sdf, Transform3D(Basis(), Vector3(_origin) + center), 0.0)
	var sphere_async := func() -> void: _tool.call(&"do_sphere_async", Vector3(_origin) + center, 6.5)

	var buffer := VoxelBuffer.new()
	buffer.create(SIZE, SIZE, SIZE)
	_tool = buffer.get_voxel_tool()
	_origin = Vector3i()
	await _test("buffer", {"point": point, "box": box, "sphere": sphere, "path": path})

	var terrain := VoxelTerrain.new()
	terrain.generator = _create_generator()
	var viewer := VoxelViewer.new()
	viewer.view_distance = 48
	root.add_child(viewer)
	root.add_child(terrain)
	_tool = terrain.get_voxel_tool()
	_origin = ORIGIN
	await _test("terrain",
			{"point": point, "box": box, "sphere": sphere, "hemisphere": hemisphere, "path": path, "mesh": mesh})
	_tool = null
	terrain.free()
	viewer.free()

	var lod_terrain := VoxelLodTerrain.new()
	lod_terrain.generator = _create_generator()
	lod_terrain.stream = VoxelStreamMemory.new()
	lod_terrain.full_load_mode_enabled = true
	root.add_child(lod_terrain)
	_tool = lod_terrain.get_voxel_tool()
	await _test("terrain with LOD", {"point": point, "box": box, "sphere": sphere, "hemisphere": hemisphere,
			"path": path, "mesh": mesh, "async sphere": sphere_async})
	_tool = null
	lod_terrain.free()

	print("Erase shapes test passed" if not _failed else "Erase shapes test FAILED")
	quit(1 if _failed else 0)


func _create_generator() -> VoxelGeneratorFlat:
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = GROUND
	generator.height = 1000.0
	return generator


func _test(target: String, shapes: Dictionary) -> void:
	_tool.channel = VoxelBuffer.CHANNEL_TYPE
	_tool.value = VALUE
	var area := AABB(_origin, Vector3.ONE * SIZE)
	if not await _wait_until(func() -> bool: return _tool.is_area_editable(area), target + " loads"):
		return
	for shape: String in shapes:
		var edit: Callable = shapes[shape]
		# The same voxels must change in each mode
		var expected := await _get_edited(edit, VoxelTool.MODE_SET, 0)
		var count := expected.count(VALUE)
		var what := "%s, %s" % [target, shape]
		_check(count > 0 and count < expected.size() and expected.count(GROUND) == expected.size() - count,
				what + ": MODE_SET writes `value`")
		_check(await _get_edited(edit, VoxelTool.MODE_ADD, 0) == expected, what + ": MODE_ADD writes `value`")
		for eraser_value: int in [0, 3]:
			var erased := expected.duplicate()
			for i in erased.size():
				if erased[i] == VALUE:
					erased[i] = eraser_value
			_check(await _get_edited(edit, VoxelTool.MODE_REMOVE, eraser_value) == erased,
					what + ": MODE_REMOVE writes `eraser_value` %d" % eraser_value)
		print(what, ": ", count, " voxels")


## Fills the area with ground, does the edit and returns the voxels.
func _get_edited(edit: Callable, mode: VoxelTool.Mode, eraser_value: int) -> PackedByteArray:
	_tool.mode = VoxelTool.MODE_SET
	_tool.value = GROUND
	_tool.do_box(_origin, _origin + Vector3i.ONE * (SIZE - 1))
	var ground := _read()
	_check(ground.count(GROUND) == ground.size(), "the area is filled before an edit")
	_tool.value = VALUE
	_tool.mode = mode
	_tool.eraser_value = eraser_value
	edit.call()
	# Only asynchronous edits need that
	await _wait_until(func() -> bool: return _read() != ground, "an edit changes voxels")
	return _read()


func _read() -> PackedByteArray:
	var voxels := PackedByteArray()
	voxels.resize(SIZE * SIZE * SIZE)
	var i := 0
	for z in SIZE:
		for x in SIZE:
			for y in SIZE:
				voxels[i] = _tool.get_voxel(_origin + Vector3i(x, y, z))
				i += 1
	return voxels


func _wait_until(condition: Callable, what: String) -> bool:
	var end := Time.get_ticks_msec() + TIME_LIMIT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > end:
			_check(false, what + " in time")
			return false
		await process_frame
	return true


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)
