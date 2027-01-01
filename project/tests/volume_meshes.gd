extends SceneTree
## Tests the meshes of VoxelVolume (fork addition, see FORK.md): they equal those of a VoxelTerrain with the same voxels,
## signals come in the right order, all changes of the mesher, library and chunk size are shown, volumes can be freed
## while they are meshed, and they follow moves with physics interpolation. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/volume_meshes.gd [-- --only=<functions, see TESTS>]

const TESTS: Array[String] = [
	"terrain", "signals", "handlers", "mesher", "appearance", "interpolation",
	"freeing", # Last, because it also tests quitting while volumes are meshed
]
## Distance from the origin to the sides of terrains. Voxels are not placed near them.
const TERRAIN_EXTENT := 48
## Full light from the sky without light from blocks, for terrains, where a mesher with light reads it
const FULL_LIGHT := 15 << 4
const FULL_COLORED_LIGHT := 15 << 12
const TIMEOUT_MSEC := 30000
const SEED := 347

var _failed := false
var _finished_tests := 0
var _random := RandomNumberGenerator.new()


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var only := PackedStringArray(TESTS)
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--only="):
			only = arg.trim_prefix("--only=").split(",")
	_random.seed = SEED
	var viewer := VoxelViewer.new()
	viewer.view_distance = 128
	root.add_child(viewer)
	# The first terrain starts the processing of VoxelEngine, which tells tasks where viewers are
	root.add_child(VoxelTerrain.new())
	for i in 3:
		await process_frame
	for test_name in only:
		var begin := Time.get_ticks_msec()
		await call("_test_" + test_name)
		print("%s: %d ms" % [test_name, Time.get_ticks_msec() - begin])
	# A script error stops a function without failing the test
	_check(_finished_tests == only.size(), "only %d of %d tests came to their end" % [_finished_tests, only.size()])
	print("Volume meshes test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", what)


## Waits until the function returns true
func _wait_for(condition: Callable, what: String) -> bool:
	var deadline := Time.get_ticks_msec() + TIMEOUT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > deadline:
			_check(false, "timeout: " + what)
			return false
		await process_frame
	return true


func _wait_until_meshed(volume: VoxelVolume, what: String) -> void:
	await _wait_for(volume.is_meshed, what)


func _is_engine_idle() -> bool:
	var stats := VoxelEngine.get_stats()
	if stats.thread_pools.general.tasks > 0:
		return false
	for count: int in stats.tasks.values():
		if count > 0:
			return false
	return true


## Edits of terrains take a few frames to go through the queues
func _wait_for_terrain(terrain: VoxelTerrain, what: String) -> void:
	var quiet := [0]
	var box := AABB(-Vector3.ONE * TERRAIN_EXTENT, Vector3.ONE * TERRAIN_EXTENT * 2)
	await _wait_for(
		func() -> bool:
			quiet[0] = quiet[0] + 1 if terrain.is_area_meshed(box) and _is_engine_idle() else 0
			return quiet[0] > 6,
		what)


# Comparison of meshes -------------------------------------------------------------------------------------------------

## Everything about the triangles of a node, in its space: key of a triangle -> [how many there are, one of its corners].
## The order of triangles doesn't matter, and how they are spread over meshes neither.
func _get_triangles(node: VoxelNode) -> Dictionary:
	var triangles := {}
	var converted := node.convert_to_nodes(0)
	for instance: MeshInstance3D in converted.get_children():
		var mesh := instance.mesh
		for surface in mesh.get_surface_count():
			var material := mesh.surface_get_material(surface)
			var material_id := material.get_instance_id() if material != null else 0
			_add_triangles(triangles, mesh.surface_get_arrays(surface), instance.position, material_id)
	converted.free()
	return triangles


func _add_triangles(triangles: Dictionary, arrays: Array, offset: Vector3, material_id: int) -> void:
	var positions: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
	var indices: PackedInt32Array = arrays[Mesh.ARRAY_INDEX]
	var keys: Array[int] = []
	for i in positions.size():
		# Positions in chunks of another size are rounded differently
		var vertex := [((positions[i] + offset) * 1024.0).round()]
		for type in Mesh.ARRAY_MAX:
			if type == Mesh.ARRAY_VERTEX or type == Mesh.ARRAY_INDEX or arrays[type] == null:
				continue
			@warning_ignore("integer_division")
			var stride: int = arrays[type].size() / positions.size()
			vertex.append(type)
			vertex.append(arrays[type].slice(i * stride, (i + 1) * stride))
		keys.append(vertex.hash())
	for i in range(0, indices.size(), 3):
		# The same triangle can start with any of its corners, but not go the other way around
		var key := [keys[indices[i]], keys[indices[i + 1]], keys[indices[i + 2]]]
		while key[0] != key.min():
			key.push_back(key.pop_front())
		if key[0] == key[1] and key[0] == key[2]:
			_check(false, "triangle without a size")
		key.append(material_id)
		if not triangles.has(key):
			triangles[key] = [0, positions[indices[i]] + offset]
		triangles[key][0] += 1


func _count_triangles(triangles: Dictionary) -> int:
	var count := 0
	for key: Array in triangles:
		count += triangles[key][0]
	return count


func _check_same_triangles(triangles: Dictionary, expected: Dictionary, with_counts: bool, what: String) -> void:
	var wrong: Array[Vector3] = []
	for key: Array in expected:
		if not triangles.has(key) or (with_counts and triangles[key][0] != expected[key][0]):
			wrong.append(expected[key][1])
	for key: Array in triangles:
		if not expected.has(key):
			wrong.append(triangles[key][1])
	_check(wrong.is_empty(), "%s: %d triangles are missing or too many, first at %s" % [
		what, wrong.size(), wrong[0] if not wrong.is_empty() else Vector3()])


func _make_material(color: Color) -> Material:
	var material := StandardMaterial3D.new()
	material.albedo_color = color
	return material


func _make_slab_mesh() -> Mesh:
	var mesh := BoxMesh.new()
	mesh.size = Vector3(1.0, 0.5, 0.75)
	var arrays := mesh.get_mesh_arrays()
	var positions: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
	for i in positions.size():
		positions[i] += Vector3(0.5, 0.25, 0.5)
	arrays[Mesh.ARRAY_VERTEX] = positions
	var result := ArrayMesh.new()
	result.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
	return result


const FIRST_FLUID_ID := 7

## Cubes with different materials, a transparent one, one with connected textures, one that is not a whole cube, and two
## fluids with 4 levels. Each has its own material, because tangents of fluids depend on the other models of a surface.
func _make_library() -> VoxelBlockyLibrary:
	var models: Array[VoxelBlockyModel] = [VoxelBlockyModelEmpty.new()]
	for i in 3:
		var cube := VoxelBlockyModelCube.new()
		cube.atlas_size_in_tiles = Vector2i(4, 4)
		for side in 6:
			cube.set_tile(side, Vector2i(side % 4, i))
		cube.set_material_override(0, _make_material(Color(0.2 * i, 0.5, 0.5)))
		cube.color = Color(1.0, 0.25 * i, 0.5)
		models.append(cube)
	var glass := VoxelBlockyModelCube.new()
	glass.transparency_index = 1
	glass.set_material_override(0, _make_material(Color(1, 1, 1, 0.5)))
	models.append(glass)
	var connected := VoxelBlockyModelCube.new()
	connected.atlas_size_in_tiles = Vector2i(8, 1)
	connected.connect_group = 1
	connected.connect_uv_offsets = PackedVector2Array(
		[Vector2(0.125, 0), Vector2(0.25, 0), Vector2(0.375, 0), Vector2(0.5, 0)])
	connected.set_material_override(0, _make_material(Color(1, 1, 0)))
	models.append(connected)
	var slab := VoxelBlockyModelMesh.new()
	slab.mesh = _make_slab_mesh()
	slab.transparency_index = 2
	slab.shader_data = 5
	slab.set_material_override(0, _make_material(Color(0, 1, 0)))
	models.append(slab)
	assert(models.size() == FIRST_FLUID_ID)
	for i in 2:
		var fluid := VoxelBlockyFluid.new()
		fluid.material = _make_material(Color(0, i, 1))
		for level in 4:
			var model := VoxelBlockyModelFluid.new()
			model.fluid = fluid
			model.level = level
			model.transparency_index = 3 + i
			models.append(model)
	var library := VoxelBlockyLibrary.new()
	library.models = models
	library.bake()
	return library


func _get_model_count() -> int:
	return FIRST_FLUID_ID + 8


func _make_blocky_mesher(with_light := false) -> VoxelMesherBlocky:
	var mesher := VoxelMesherBlocky.new()
	mesher.library = _make_library()
	mesher.light_enabled = with_light
	mesher.tint_mode = VoxelMesherBlocky.TINT_RAW_COLOR
	mesher.shader_data_enabled = true
	return mesher


func _make_cubes_mesher(greedy: bool) -> VoxelMesherCubes:
	var mesher := VoxelMesherCubes.new()
	mesher.greedy_meshing_enabled = greedy
	mesher.color_mode = VoxelMesherCubes.COLOR_RAW
	mesher.set_material_by_index(VoxelMesherCubes.MATERIAL_OPAQUE, _make_material(Color.RED))
	mesher.set_material_by_index(VoxelMesherCubes.MATERIAL_TRANSPARENT, _make_material(Color.BLUE))
	return mesher


## A terrain and volumes with each of the chunk sizes, which get the same edits
class Comparison:
	var terrain := VoxelTerrain.new()
	var volumes: Array[VoxelVolume] = []
	var nodes: Array[VoxelNode] = []

	func _init(mesher: VoxelMesher, chunk_sizes: Array[int], format: VoxelFormat) -> void:
		terrain.bounds = AABB(-Vector3.ONE * TERRAIN_EXTENT, Vector3.ONE * TERRAIN_EXTENT * 2)
		terrain.generate_collisions = false
		# Without a generator, no block would load. This one only makes air.
		var generator := VoxelGeneratorFlat.new()
		generator.channel = VoxelBuffer.CHANNEL_TYPE
		generator.height = -1000.0
		terrain.generator = generator
		for chunk_size in chunk_sizes:
			var volume := VoxelVolume.new()
			volume.name = "Volume"
			volume.build_meshes_when_headless = true
			volume.chunk_size = chunk_size
			volumes.append(volume)
		nodes.append(terrain)
		nodes.append_array(volumes)
		for node in nodes:
			if format != null:
				node.format = format
			node.mesher = mesher

	func for_each_tool(action: Callable) -> void:
		for node in nodes:
			action.call(node.get_voxel_tool())

	func free_nodes() -> void:
		for node in nodes:
			node.free()


func _start_comparison(comparison: Comparison, what: String) -> void:
	for node in comparison.nodes:
		root.add_child(node)
	var tool := comparison.terrain.get_voxel_tool()
	var box := AABB(-Vector3.ONE * (TERRAIN_EXTENT - 1), Vector3.ONE * (TERRAIN_EXTENT - 1) * 2)
	await _wait_for(func() -> bool: return tool.is_area_editable(box), "load the terrain: " + what)


func _compare(comparison: Comparison, what: String, min_triangle_count: int) -> void:
	await _wait_for_terrain(comparison.terrain, "mesh the terrain: " + what)
	var expected := _get_triangles(comparison.terrain)
	_check(_count_triangles(expected) >= min_triangle_count,
		"%s: the terrain only has %d triangles" % [what, _count_triangles(expected)])
	for volume in comparison.volumes:
		await _wait_until_meshed(volume, "mesh the volume: " + what)
		# VoxelMesherCubes draws faces at the border of two blocks in both of them, so their number depends on the blocks
		var with_counts := not volume.mesher is VoxelMesherCubes
		_check_same_triangles(
			_get_triangles(volume), expected, with_counts, "%s, chunk size %d" % [what, volume.chunk_size])


func _get_random_position(extent: int) -> Vector3i:
	return Vector3i(
		_random.randi_range(-extent, extent), _random.randi_range(-extent, extent), _random.randi_range(-extent, extent))


## Single voxels, boxes and layers of fluids, across borders of chunks
func _make_random_voxels(size: int) -> VoxelBuffer:
	var voxels := VoxelBuffer.new()
	_create_buffer(voxels, Vector3i.ONE * size)
	for i in 60:
		var begin := Vector3i(_random.randi() % size, _random.randi() % size, _random.randi() % size)
		var end := begin + Vector3i(_random.randi() % 7, _random.randi() % 3, _random.randi() % 7)
		_fill(voxels, _random.randi() % _get_model_count(), begin, end.min(Vector3i.ONE * size))
	for i in 600:
		var pos := Vector3i(_random.randi() % size, _random.randi() % size, _random.randi() % size)
		_fill(voxels, _random.randi() % _get_model_count(), pos, pos + Vector3i.ONE)
	return voxels


func _create_buffer(voxels: VoxelBuffer, size: Vector3i) -> void:
	voxels.create(size.x, size.y, size.z)
	voxels.set_channel_depth(VoxelBuffer.CHANNEL_COLOR, VoxelBuffer.DEPTH_16_BIT)


func _fill(voxels: VoxelBuffer, id: int, begin: Vector3i, end: Vector3i) -> void:
	voxels.fill_area(id, begin, end, VoxelBuffer.CHANNEL_TYPE)
	var color := Color(_random.randi() % 4 / 3.0, _random.randi() % 4 / 3.0, 1.0, 1.0 if _random.randi() % 2 else 0.5)
	voxels.fill_area(VoxelTool.color_to_u16(color) if id != 0 else 0, begin, end, VoxelBuffer.CHANNEL_COLOR)


func _test_terrain() -> void:
	var sizes: Array[int] = [8, 16]
	await _compare_random("models", _make_blocky_mesher(), sizes, 0)
	await _compare_random("models with light", _make_blocky_mesher(true), sizes, FULL_LIGHT)
	await _compare_random("models with colored light", _make_blocky_mesher(true), sizes, FULL_COLORED_LIGHT)
	await _compare_random("colored cubes", _make_cubes_mesher(false), sizes, 0)
	# Merged faces end at the borders of chunks, so only chunks of the size of the terrain's blocks give the same
	await _compare_random("merged colored cubes", _make_cubes_mesher(true), [16], 0)
	await _compare_solid_block()
	_finished_tests += 1


func _compare_random(
		what: String, mesher: VoxelMesher, sizes: Array[int], terrain_light: int) -> void:
	var format := VoxelFormat.new()
	format.set_channel_depth(VoxelBuffer.CHANNEL_COLOR, VoxelBuffer.DEPTH_16_BIT)
	if terrain_light == FULL_COLORED_LIGHT:
		format.set_channel_depth(VoxelBuffer.CHANNEL_DATA5, VoxelBuffer.DEPTH_16_BIT)
	var comparison := Comparison.new(mesher, sizes, format)
	await _start_comparison(comparison, what)
	if terrain_light != 0:
		var light_tool := comparison.terrain.get_voxel_tool()
		light_tool.channel = VoxelBuffer.CHANNEL_DATA5
		light_tool.value = terrain_light
		light_tool.do_box(-Vector3i.ONE * TERRAIN_EXTENT, Vector3i.ONE * (TERRAIN_EXTENT - 1))

	var channels := 1 << VoxelBuffer.CHANNEL_TYPE | 1 << VoxelBuffer.CHANNEL_COLOR
	var voxels := _make_random_voxels(24)
	comparison.for_each_tool(func(tool: VoxelTool) -> void: tool.paste(Vector3i(-13, -11, -12), voxels, channels))
	await _compare(comparison, what, 2000)

	# Random edits while the volumes are meshed
	for i in 60:
		var id := _random.randi() % _get_model_count()
		var begin := _get_random_position(20)
		var size := Vector3i.ONE
		if _random.randi() % 3 == 0:
			size = Vector3i(_random.randi_range(1, 8), _random.randi_range(1, 8), _random.randi_range(1, 8))
		var stamp := VoxelBuffer.new()
		_create_buffer(stamp, size)
		_fill(stamp, id, Vector3i.ZERO, size)
		comparison.for_each_tool(func(tool: VoxelTool) -> void: tool.paste(begin, stamp, channels))
		if _random.randi() % 2 == 0:
			await process_frame
	await _compare(comparison, what + " after edits", 2000)
	comparison.free_nodes()


func _compare_solid_block() -> void:
	var mesher := _make_blocky_mesher()
	mesher.tint_mode = VoxelMesherBlocky.TINT_NONE
	var comparison := Comparison.new(mesher, [8, 16], null)
	await _start_comparison(comparison, "solid block")
	# Fills one chunk, then also the ones around it, which then hide it
	for extent: int in [0, 16]:
		comparison.for_each_tool(
			func(tool: VoxelTool) -> void:
				tool.channel = VoxelBuffer.CHANNEL_TYPE
				tool.value = 1
				tool.do_box(-Vector3i.ONE * extent, Vector3i.ONE * (15 + extent)))
		var size := 16 + 2 * extent
		await _compare(comparison, "solid block of %d" % size, 6 * size * size * 2)
		for volume in comparison.volumes:
			_check(_count_triangles(_get_triangles(volume)) == 6 * size * size * 2,
				"faces inside of a solid block of %d" % size)
	comparison.free_nodes()


# Signals --------------------------------------------------------------------------------------------------------------

func _make_simple_mesher(material: Material = null) -> VoxelMesherBlocky:
	var cube := VoxelBlockyModelCube.new()
	cube.set_material_override(0, material)
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), cube]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


func _make_volume(mesher: VoxelMesher) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.name = "Volume" # Nodes that are made from it get the same
	volume.build_meshes_when_headless = true
	volume.mesher = mesher
	return volume


func _get_triangle_count(volume: VoxelVolume) -> int:
	return _count_triangles(_get_triangles(volume))


func _wait_frames(count: int) -> void:
	for i in count:
		await process_frame


func _test_signals() -> void:
	for in_tree: bool in [false, true]:
		for with_mesher: bool in [false, true]:
			var what := "signals, in tree: %s, mesher: %s" % [in_tree, with_mesher]
			var volume := _make_volume(_make_simple_mesher() if with_mesher else null)
			if in_tree:
				root.add_child(volume)
			var events: Array[String] = []
			var cube_triangles := 12 if with_mesher else 0
			volume.changed.connect(
				func(_box: AABB) -> void:
					_check(not volume.is_meshed(), what + ": meshed in `changed`")
					events.append("changed"))
			volume.emptied.connect(func() -> void: events.append("emptied"))
			volume.meshed.connect(
				func() -> void:
					_check(volume.is_meshed(), what + ": not meshed in `meshed`")
					events.append("meshed %d" % _get_triangle_count(volume)))
			await _wait_frames(5)
			_check(volume.is_meshed() and events.is_empty(), what + ": signals of an empty volume")

			var tool := volume.get_voxel_tool()
			tool.channel = VoxelBuffer.CHANNEL_TYPE
			tool.set_voxel(Vector3i.ZERO, 1)
			_check(not volume.is_meshed(), what + ": meshed right after an edit")
			await _wait_until_meshed(volume, what)
			await _wait_frames(5)
			_check(events == ["changed", "meshed %d" % cube_triangles], "%s: %s after an edit" % [what, events])
			events.clear()

			# Nothing visible changes
			tool.set_voxel_metadata(Vector3i(50, 0, 0), "a")
			await _wait_until_meshed(volume, what)
			await _wait_frames(5)
			_check(events == ["changed", "meshed %d" % cube_triangles], "%s: %s after metadata" % [what, events])
			events.clear()

			volume.clear()
			await _wait_until_meshed(volume, what)
			await _wait_frames(5)
			_check(events == ["changed", "emptied", "meshed 0"], "%s: %s after clearing" % [what, events])
			volume.free()
	_finished_tests += 1


## Edits, other changes and freeing in handlers
func _test_handlers() -> void:
	# Each `changed` comes before the `meshed` that includes its edit
	var volume := _make_volume(_make_simple_mesher())
	root.add_child(volume)
	var tool := volume.get_voxel_tool()
	var events: Array[String] = []
	volume.changed.connect(
		func(_box: AABB) -> void:
			events.append("changed")
			if events.count("changed") < 4:
				tool.set_voxel(Vector3i(2 * events.count("changed"), 0, 0), 1))
	volume.meshed.connect(
		func() -> void:
			events.append("meshed %d" % _get_triangle_count(volume))
			if events.size() < 8:
				tool.set_voxel(Vector3i(0, 20, 0), 1))
	tool.set_voxel(Vector3i.ZERO, 1)
	await _wait_until_meshed(volume, "edits in handlers")
	await _wait_frames(5)
	_check(events[-1] == "meshed 60" and volume.is_meshed(), "edits in handlers: %s" % [events])
	_check(events.find("meshed 48") > events.rfind("changed", 4), "`meshed` before `changed`: %s" % [events])
	volume.free()

	# Changes that are not visible, or that need no mesh, made by the handler of `changed`
	for mesher: VoxelMesher in [_make_simple_mesher(), null]:
		volume = _make_volume(mesher)
		tool = volume.get_voxel_tool()
		var order: Array[String] = []
		volume.changed.connect(
			func(_box: AABB) -> void:
				order.append("changed")
				if order.size() == 1:
					tool.set_voxel_metadata(Vector3i(100, 0, 0), "a"))
		volume.meshed.connect(func() -> void: order.append("meshed"))
		tool.set_voxel_metadata(Vector3i.ZERO, "a")
		await _wait_frames(20)
		await _wait_until_meshed(volume, "metadata in handlers")
		_check(order == ["changed", "changed", "meshed"], "metadata in handlers, mesher %s: %s" % [mesher, order])
		volume.free()

	# Everything that can be taken away in a handler. Freeing the last terrain removes all tasks.
	for what: String in ["volume later", "mesher", "clear", "chunk size", "terrain"]:
		volume = _make_volume(_make_simple_mesher())
		root.add_child(volume)
		var count := [0]
		volume.meshed.connect(
			func() -> void:
				count[0] += 1
				if count[0] > 1:
					return
				_take_away(what, volume))
		tool = volume.get_voxel_tool()
		tool.value = 1
		tool.do_sphere(Vector3.ZERO, 12.0)
		await _wait_for(func() -> bool: return count[0] > 0, "first signal: " + what)
		await _wait_frames(3)
		if what == "volume later":
			_check(not is_instance_valid(volume), "was not freed")
			continue
		await _wait_until_meshed(volume, what)
		_check((_get_triangle_count(volume) > 0) == (what in ["chunk size", "terrain"]), "wrong mesh: " + what)
		_check(count[0] == (1 if what in ["mesher", "terrain"] else 2), "%d signals: %s" % [count[0], what])
		volume.free()
	root.add_child(VoxelTerrain.new())
	_finished_tests += 1


func _take_away(what: String, volume: VoxelVolume) -> void:
	match what:
		"volume later":
			volume.queue_free()
		"mesher":
			volume.mesher = null
		"clear":
			volume.clear()
		"chunk size":
			volume.chunk_size = 8
		"terrain":
			for terrain: Node in root.find_children("*", "VoxelTerrain", false, false):
				terrain.free()


# Mesher and library ---------------------------------------------------------------------------------------------------

## The material of the only surface, if all meshes have the same
func _get_mesh_material(volume: VoxelVolume) -> Material:
	var materials := {}
	var converted := volume.convert_to_nodes(0)
	for instance: MeshInstance3D in converted.get_children():
		for surface in instance.mesh.get_surface_count():
			materials[instance.mesh.surface_get_material(surface)] = true
	converted.free()
	return materials.keys()[0] if materials.size() == 1 else null


func _test_mesher() -> void:
	var materials: Array[Material] = []
	for i in 4:
		materials.append(_make_material(Color(i * 0.25, 0, 0)))
	var volume := _make_volume(null)
	root.add_child(volume)
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 1
	tool.do_box(Vector3i(-2, 0, 0), Vector3i(1, 1, 1))
	var signal_count := [0]
	volume.meshed.connect(func() -> void: signal_count[0] += 1)
	await _wait_until_meshed(volume, "no mesher")
	_check(_get_triangle_count(volume) == 0, "a mesh without a mesher")

	# All of it also while the meshes of the change before are built
	for wait: bool in [true, false]:
		var what := "waiting" if wait else "not waiting"
		var check := func(material: Material, triangle_count: int, change: String) -> void:
			if not wait:
				# Only so far that tasks are running
				await process_frame
				return
			_check(not volume.is_meshed(), "still meshed after: " + change)
			await _wait_until_meshed(volume, change)
			_check(_get_mesh_material(volume) == material, "wrong material after: " + change)
			_check(_get_triangle_count(volume) == triangle_count, "wrong mesh after: " + change)
		var faces := 4 * 2 * 2 * 2 + 2 * 2 * 2 * 2 + 4 * 2 * 2 * 2
		volume.mesher = _make_simple_mesher(materials[0])
		await check.call(materials[0], faces, "new mesher")
		var mesher: VoxelMesherBlocky = volume.mesher
		var library: VoxelBlockyLibrary = mesher.library
		library.models[1].set_material_override(0, materials[1])
		library.bake()
		await process_frame
		await check.call(materials[1], faces, "baked library")
		mesher.library = _make_simple_mesher(materials[2]).library
		await process_frame
		await check.call(materials[2], faces, "other library")
		# The library before must not matter any more
		library.bake()
		await _wait_frames(2)
		_check(volume.is_meshed() or not wait, "listens to an old library")
		# Libraries loaded from files are not baked
		var unbaked := VoxelBlockyLibrary.new()
		unbaked.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
		unbaked.models[1].set_material_override(0, materials[3])
		mesher.library = unbaked
		await process_frame
		await check.call(materials[3], faces, "library that was not baked")
		volume.chunk_size = 8 if volume.chunk_size == 16 else 16
		await check.call(materials[3], faces, "chunk size")
		volume.mesher = null
		_check(_get_triangle_count(volume) == 0, "a mesh after the mesher was removed, " + what)
		# No mesher, so nothing to wait for
		volume.chunk_size = 8 if volume.chunk_size == 16 else 16
		await _wait_until_meshed(volume, "chunk size without a mesher")
		mesher.library = library
		library.bake()
		await _wait_frames(2)
		_check(volume.is_meshed(), "listens to an old mesher")
		volume.mesher = _make_cubes_mesher(false)
		await check.call(null, 0, "mesher of another channel")
		volume.mesher = mesher
		library.models[1].set_material_override(0, materials[0])
		library.bake()
		await process_frame
		await check.call(materials[0], faces, "mesher from before")
		await _wait_until_meshed(volume, "last change, " + what)
		_check(_get_mesh_material(volume) == materials[0], "wrong material in the end, " + what)
		_check(_get_triangle_count(volume) == faces, "wrong mesh in the end, " + what)

	# Settings of the mesher need this. Edges between faces get darker with occlusion.
	tool.set_voxel(Vector3i(0, 2, 0), 1)
	await _wait_until_meshed(volume, "edge")
	var blocky_mesher: VoxelMesherBlocky = volume.mesher
	var before := _get_triangles(volume)
	blocky_mesher.occlusion_enabled = not blocky_mesher.occlusion_enabled
	signal_count[0] = 0
	volume.remesh_all_blocks()
	_check(not volume.is_meshed(), "still meshed after remesh_all_blocks")
	await _wait_until_meshed(volume, "remesh_all_blocks")
	_check(_get_triangles(volume).keys() != before.keys(), "same meshes after remesh_all_blocks")
	_check(signal_count[0] == 1, "%d signals after remesh_all_blocks" % signal_count[0])
	volume.free()
	_finished_tests += 1


# Nodes ----------------------------------------------------------------------------------------------------------------

## What the renderer was told can't be read, so this only tests what nodes made from the volume have, and that nothing
## fails in any order of changes
func _test_appearance() -> void:
	var material := _make_material(Color.GREEN)
	var volume := _make_volume(_make_simple_mesher())
	_check(volume.material_override == null, "has a material override")
	volume.get_voxel_tool().set_voxel(Vector3i(20, 0, -1), 1)
	var parent := Node3D.new()
	parent.visible = false
	var is_first := true
	for where: String in ["outside of the tree", "in a hidden parent", "in the tree", "in another world"]:
		match where:
			"in a hidden parent":
				parent.add_child(volume)
				root.add_child(parent)
			"in the tree": parent.visible = true
			"in another world":
				var viewport := SubViewport.new()
				viewport.own_world_3d = true
				root.add_child(viewport)
				parent.reparent(viewport)
		volume.material_override = material if is_first else null
		volume.gi_mode = GeometryInstance3D.GI_MODE_DYNAMIC if is_first else GeometryInstance3D.GI_MODE_STATIC
		volume.cast_shadow = (
			GeometryInstance3D.SHADOW_CASTING_SETTING_OFF if is_first
			else GeometryInstance3D.SHADOW_CASTING_SETTING_DOUBLE_SIDED)
		volume.render_layers_mask = 5 if is_first else 2
		volume.position += Vector3.ONE
		volume.get_voxel_tool().set_voxel(Vector3i(20, 2, -1), 1 if is_first else 0)
		await _wait_until_meshed(volume, where)
		var converted := volume.convert_to_nodes(VoxelNode.NODE_CONVERSION_INCLUDE_MATERIAL_OVERRIDES)
		_check(converted.transform == volume.transform and converted.get_child_count() == 1, "wrong nodes " + where)
		var instance: MeshInstance3D = converted.get_child(0)
		_check(instance.name == "Chunk_1_0_-1" and instance.position == Vector3(16, 0, -16), "wrong chunk " + where)
		_check(instance.material_override == volume.material_override, "wrong material override " + where)
		_check(instance.gi_mode == volume.gi_mode, "wrong GI mode " + where)
		_check(instance.cast_shadow == volume.cast_shadow, "wrong shadows " + where)
		_check(instance.layers == volume.render_layers_mask, "wrong layers " + where)
		converted.free()
		is_first = not is_first
	parent.get_parent().free()
	_finished_tests += 1


func _test_freeing() -> void:
	var mesher := _make_simple_mesher()
	for i in 40:
		var volume := _make_volume(mesher)
		if i % 2 == 0:
			root.add_child(volume)
		var tool := volume.get_voxel_tool()
		tool.value = 1
		tool.do_sphere(Vector3.ZERO, 20.0)
		await _wait_frames(i % 5)
		if i % 3 == 0:
			tool.set_voxel(Vector3i.ZERO, 0)
			await _wait_frames(i % 4)
		volume.free()
	await _wait_for(_is_engine_idle, "tasks of freed volumes")
	await _test_freeing_before_handlers()
	# The test also ends while this is meshed
	for i in 10:
		var volume := _make_volume(mesher)
		root.add_child(volume)
		var tool := volume.get_voxel_tool()
		tool.value = 1
		tool.do_sphere(Vector3.ZERO, 30.0)
		volume.meshed.connect(func() -> void: pass)
	await process_frame
	_finished_tests += 1


## Volumes that are freed after a signal they listen to was emitted, but before their handler is called
func _test_freeing_before_handlers() -> void:
	for what: String in ["process_frame", "changed", "baked"]:
		for i in 20:
			var mesher := _make_simple_mesher()
			var volume := _make_volume(mesher)
			if what == "process_frame":
				# Connected before the edit, so it is called first
				process_frame.connect(func() -> void: volume.free(), CONNECT_ONE_SHOT)
				volume.get_voxel_tool().set_voxel(Vector3i.ZERO, 1)
			elif what == "changed":
				mesher.library = null
				volume.free()
			else:
				mesher.library.bake()
				volume.free()
			await process_frame
			_check(not is_instance_valid(volume), "was not freed before %s" % what)


# Physics interpolation ------------------------------------------------------------------------------------------------

## Calls a function when all nodes of the frame are processed
class FrameEnd extends Node:
	var action: Callable

	func _process(_delta: float) -> void:
		action.call()


func _get_frame_handler_count(volume: VoxelVolume) -> int:
	var count := 0
	for connection: Dictionary in get_signal_connection_list("process_frame"):
		count += 1 if (connection.callable as Callable).get_object() == volume else 0
	return count


func _test_interpolation() -> void:
	var volume := _make_volume(_make_simple_mesher())
	if not volume.has_method("_test_get_shown_transform"):
		_check(false, "this test needs a build with voxel_tests=yes")
		return
	var parent := Node3D.new()
	parent.position = Vector3(100, 0, 0)
	parent.add_child(volume)
	root.add_child(parent)
	volume.get_voxel_tool().set_voxel(Vector3i.ZERO, 1)
	await _wait_until_meshed(volume, "volume to move")
	var get_shown := func() -> Transform3D: return volume._test_get_shown_transform()

	# Without interpolation, all moves are shown at once
	_check(not physics_interpolation, "the project has physics interpolation")
	await physics_frame
	volume.position.x = 7.0
	await process_frame
	await process_frame
	_check(get_shown.call() == volume.global_transform, "wrong transform without interpolation")
	_check(_get_frame_handler_count(volume) == 0, "processes frames without interpolation")

	physics_interpolation = true
	await physics_frame
	await physics_frame
	# The transforms after the last two physics frames
	var transforms: Array[Transform3D] = [volume.global_transform, volume.global_transform]
	var fractions := {}
	var wrong := [0]
	var frame_end := FrameEnd.new()
	frame_end.process_mode = Node.PROCESS_MODE_ALWAYS
	frame_end.action = func() -> void:
		var fraction := Engine.get_physics_interpolation_fraction()
		var expected := transforms[0].interpolate_with(transforms[1], fraction)
		var shown: Transform3D = get_shown.call()
		if not shown.is_equal_approx(expected):
			wrong[0] += 1
			if wrong[0] < 4:
				_check(false, "shows %s instead of %s at %f between %s" % [shown, expected, fraction, transforms])
		if transforms[0] != transforms[1]:
			fractions[fraction] = true
	root.add_child(frame_end)

	var moves := {
		"move": func(i: int) -> void: volume.position.x += 0.5 * (i % 3),
		"turn": func(_i: int) -> void: volume.rotate_y(0.3),
		"move parent": func(_i: int) -> void:
			parent.position.y += 1.0
			parent.rotate_z(0.1),
		"paused": func(_i: int) -> void: volume.position.z += 1.0,
	}
	for what: String in moves:
		fractions.clear()
		paused = what == "paused"
		var move_count := 0
		var frames_after := 0
		while frames_after < 2:
			await physics_frame
			# The physics frame before left its transform, this one sets the next
			transforms[0] = transforms[1]
			# Slow computers can have less frames between physics frames
			if move_count < 10 or (fractions.size() <= 10 and move_count < 1000):
				moves[what].call(move_count)
				move_count += 1
			else:
				frames_after += 1
			transforms[1] = volume.global_transform
		paused = false
		_check(fractions.size() > 10, "only %d frames between physics frames: %s" % [fractions.size(), what])
		await process_frame
		_check(get_shown.call() == volume.global_transform, "does not arrive: " + what)
		await process_frame
		_check(_get_frame_handler_count(volume) == 0, "processes frames while it does not move: " + what)
	_check(wrong[0] == 0, "%d frames with wrong transforms" % wrong[0])
	frame_end.free()

	# Jumps
	await physics_frame
	volume.position = Vector3(-500, 0, 0)
	volume.reset_physics_interpolation()
	await process_frame
	_check(get_shown.call() == volume.global_transform, "moves slowly after a reset")
	await process_frame
	volume.position = Vector3(500, 0, 0)
	await process_frame
	_check(get_shown.call() == volume.global_transform, "a move outside of physics frames is not shown at once")
	# Placed after it was added
	parent.remove_child(volume)
	await physics_frame
	parent.add_child(volume)
	volume.position = Vector3(0, 300, 0)
	await process_frame
	_check(get_shown.call() == volume.global_transform, "moves slowly to its first place")
	# Meshes that appear while it moves, and nodes that don't want interpolation
	volume.physics_interpolation_mode = Node.PHYSICS_INTERPOLATION_MODE_OFF
	await physics_frame
	volume.position = Vector3(0, 0, 0)
	await process_frame
	_check(get_shown.call() == volume.global_transform, "interpolates although it is turned off for the node")
	# Taken out and freed while it moves
	volume.physics_interpolation_mode = Node.PHYSICS_INTERPOLATION_MODE_ON
	await physics_frame
	volume.position = Vector3(0, 10, 0)
	await process_frame
	parent.remove_child(volume)
	_check(_get_frame_handler_count(volume) == 0, "processes frames outside of the tree")
	parent.add_child(volume)
	await physics_frame
	volume.position = Vector3(0, 20, 0)
	await process_frame
	volume.free()
	await process_frame
	physics_interpolation = false
	parent.free()
	_finished_tests += 1
