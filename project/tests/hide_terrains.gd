extends SceneTree
## Tests that VoxelTerrain, VoxelLodTerrain and VoxelInstancer are hidden with their parents, like other nodes (fork
## addition, see FORK.md). It counts the meshes, shadow occluders and instances that the rendering server can draw:
## those that exist when a parent is hidden or the terrain enters the tree, and those that are built while it is hidden.
## Needs a library that was built with `voxel_tests=yes`.
## Prints "Hide terrains test passed" and exits with 0, or exits with 1.
##   godot --headless --path project -s res://tests/hide_terrains.gd

const HOME := Vector3(8, 20, 8)
const AWAY := Vector3(264, 20, 8) # Far enough to share no blocks with HOME
const TIMEOUT_MSEC := 30000
const SETTLE_FRAMES := 4 # Frames without tasks until the terrain counts as settled

var _grandparent: Node3D
var _parent: Node3D
var _terrain: VoxelNode
var _instancer: VoxelInstancer
var _viewer: VoxelViewer
var _what := ""
var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	_viewer = VoxelViewer.new()
	_viewer.view_distance = 64
	root.add_child(_viewer)

	for with_lod: bool in [false, true]:
		_what = "VoxelLodTerrain" if with_lod else "VoxelTerrain"
		_viewer.position = HOME
		_grandparent = Node3D.new()
		_parent = Node3D.new()
		_grandparent.add_child(_parent)
		root.add_child(_grandparent)

		_create_terrain(with_lod)
		_parent.add_child(_terrain)
		await _settle()
		var shown := _get_shown()
		print(_what, ": ", shown, " meshes, shadow occluders and instance blocks")
		_check(shown.x > 0 and shown.y > 0 and shown.z > 0, "everything is shown at the start")

		_test_existing_blocks(shown)
		_test_entering_the_tree(shown)
		await _test_new_blocks()
		_terrain.free()
		await _test_start_hidden(with_lod, shown)
		_test_other_parents()
		_grandparent.free()

	print("Hide terrains test passed" if not _failed else "Hide terrains test FAILED")
	quit(1 if _failed else 0)


func _test_existing_blocks(shown: Vector3i) -> void:
	for node: Node3D in [_parent, _grandparent, _terrain]:
		var node_name := "the terrain" if node == _terrain else "the parent" if node == _parent else "the grandparent"
		node.hide()
		_check_shown(Vector3i(), node_name + " is hidden")
		node.show()
		_check_shown(shown, node_name + " is shown")

	# All of them have to be visible, in whatever order that changes
	var nodes: Array[Node3D] = [_grandparent, _parent, _terrain]
	for first in 3:
		for step in 3:
			nodes[(first + step) % 3].hide()
			_check_shown(Vector3i(), "%d of 3 nodes are hidden" % (step + 1))
		for step in 3:
			nodes[(first + step) % 3].show()
			_check_shown(shown if step == 2 else Vector3i(), "%d of 3 nodes are shown" % (step + 1))


func _test_entering_the_tree(shown: Vector3i) -> void:
	_parent.remove_child(_terrain)
	_check_shown(Vector3i(), "the terrain is not in the tree")
	_parent.add_child(_terrain)
	_check_shown(shown, "the terrain is in the tree again")

	_parent.remove_child(_terrain)
	_parent.hide()
	_parent.add_child(_terrain)
	_check_shown(Vector3i(), "the terrain enters under a hidden parent")
	_parent.show()
	_check_shown(shown, "the parent is shown after the terrain entered")

	# The terrain only remembers that its parent was hidden
	_parent.hide()
	_parent.remove_child(_terrain)
	root.add_child(_terrain)
	_check_shown(shown, "the terrain enters under a visible parent after a hidden one")
	_terrain.reparent(_parent)
	_check_shown(Vector3i(), "the terrain moves to a hidden parent")
	_parent.show()
	_check_shown(shown, "the parent is shown after the terrain moved")

	# Nodes outside of the tree send no notification when they are hidden
	_parent.remove_child(_terrain)
	_terrain.hide()
	_parent.add_child(_terrain)
	_check_shown(Vector3i(), "the terrain was hidden outside of the tree")
	_parent.remove_child(_terrain)
	_terrain.show()
	_parent.add_child(_terrain)
	_check_shown(shown, "the terrain was shown outside of the tree")

	# The whole branch leaves, and changes meanwhile
	root.remove_child(_grandparent)
	_check_shown(Vector3i(), "the grandparent is not in the tree")
	_parent.hide()
	root.add_child(_grandparent)
	_check_shown(Vector3i(), "the parent was hidden outside of the tree")
	root.remove_child(_grandparent)
	_parent.show()
	root.add_child(_grandparent)
	_check_shown(shown, "the parent was shown outside of the tree")


func _test_new_blocks() -> void:
	# A block in the air gets its first mesh, and the one below a new one
	var mesh_count := _get_mesh_count()
	_parent.hide()
	var tool: VoxelTool = _terrain.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 1
	tool.do_box(Vector3i(8, 0, 8), Vector3i(8, 20, 8))
	await _wait_until(func() -> bool: return _get_mesh_count() > mesh_count, "an edit adds a mesh block")
	await _settle()
	_check_shown(Vector3i(), "blocks were edited while the parent is hidden")
	_parent.show()
	var shown := _get_shown()
	_check(shown.x > 0 and shown.y > 0 and shown.z > 0, "edited blocks are shown with the parent")

	# All blocks are new, and their instances too
	_parent.hide()
	_viewer.position = AWAY
	await _wait_until(_is_meshed.bind(AWAY), "blocks load around the viewer")
	await _settle()
	_check_shown(Vector3i(), "blocks were loaded while the parent is hidden")
	_parent.show()
	shown = _get_shown()
	_check(shown.x > 0 and shown.y > 0 and shown.z > 0, "loaded blocks are shown with the parent")
	_viewer.position = HOME
	await _wait_until(_is_meshed.bind(HOME), "blocks load around the viewer again")


func _test_start_hidden(with_lod: bool, shown: Vector3i) -> void:
	_grandparent.hide()
	_create_terrain(with_lod)
	_parent.add_child(_terrain)
	await _wait_until(_is_meshed.bind(HOME), "a terrain loads under a hidden parent")
	await _settle()
	_check_shown(Vector3i(), "the terrain started under a hidden parent")
	_grandparent.show()
	_check_shown(shown, "the parent of a terrain that started hidden is shown")


## Visibility only passes through an unbroken chain of Node3D, as with other nodes.
func _test_other_parents() -> void:
	for between: Node in [Node.new(), Node2D.new()]:
		_parent.add_child(between)
		_terrain.reparent(between)
		if between is Node2D:
			between.hide()
		_parent.hide()
		var what := "the terrain is below a %s, which is not a Node3D" % between.get_class()
		_check(_terrain.is_visible_in_tree(), what)
		_check(_get_shown().x > 0, what + ", and it is shown")
		_terrain.reparent(_parent)
		_check_shown(Vector3i(), "the terrain is below the hidden parent again")
		_parent.show()
		between.free()


func _create_terrain(with_lod: bool) -> void:
	var library := VoxelBlockyLibrary.new()
	library.add_model(VoxelBlockyModelEmpty.new())
	library.add_model(VoxelBlockyModelCube.new())
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.shadow_occluder_negative_y = true
	mesher.shadow_occluder_positive_x = true
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = 8

	# Ground and some air above it
	var bounds := AABB(Vector3(-512, -32, -64), Vector3(1024, 64, 128))
	if with_lod:
		var terrain := VoxelLodTerrain.new()
		terrain.lod_count = 2
		terrain.view_distance = 64
		terrain.voxel_bounds = bounds
		_terrain = terrain
	else:
		var terrain := VoxelTerrain.new()
		terrain.max_view_distance = 64
		terrain.bounds = bounds
		_terrain = terrain
	_terrain.mesher = mesher
	_terrain.generator = generator

	var instance_generator := VoxelInstanceGenerator.new()
	instance_generator.density = 0.5
	var item := VoxelInstanceLibraryMultiMeshItem.new()
	item.set_mesh(BoxMesh.new(), 0)
	item.generator = instance_generator
	var instance_library := VoxelInstanceLibrary.new()
	instance_library.add_item(0, item)
	_instancer = VoxelInstancer.new()
	_instancer.library = instance_library
	_terrain.add_child(_instancer)


## Meshes, shadow occluders and multimeshes that can be drawn.
func _get_shown() -> Vector3i:
	var meshes: Vector2i = _terrain._debug_get_shown_mesh_counts()
	return Vector3i(meshes.x, meshes.y, _instancer._debug_get_shown_multimesh_count())


func _check_shown(expected: Vector3i, what: String) -> void:
	var shown := _get_shown()
	_check(shown == expected, "%s: %s should be shown, but %s are" % [what, expected, shown])


func _get_mesh_count() -> int:
	if _terrain is VoxelLodTerrain:
		return _terrain.debug_get_mesh_block_count()
	return _terrain.get_statistics().meshed_blocks


func _is_meshed(position: Vector3) -> bool:
	var area := AABB(Vector3(position.x - 8, 0, 0), Vector3.ONE * 16)
	return _terrain.is_area_meshed(area, 0) if _terrain is VoxelLodTerrain else _terrain.is_area_meshed(area)


func _settle() -> void:
	var idle_frames := [0]
	await _wait_until(func() -> bool:
		var stats := VoxelEngine.get_stats()
		var is_idle: bool = stats.thread_pools.general.tasks == 0 and stats.tasks.main_thread == 0
		idle_frames[0] = idle_frames[0] + 1 if is_idle and _is_meshed(_viewer.position) else 0
		return idle_frames[0] >= SETTLE_FRAMES, "the terrain settles")


func _wait_until(condition: Callable, what: String) -> void:
	var end := Time.get_ticks_msec() + TIMEOUT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > end:
			_check(false, what)
			return
		await process_frame


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", _what, ": ", what)
