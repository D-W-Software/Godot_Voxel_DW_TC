extends SceneTree
## Tests VoxelRaycaster from a script (fork addition, see FORK.md): nodes under other nodes, terrains that are partly
## loaded, lists with nodes that can't be used, nodes that are freed after the ray, and the example of the manual.
## Exits with 1 if anything is wrong. It prints some errors on purpose.
##   godot --headless --path project -s res://tests/voxel_raycaster.gd

const TIMEOUT_FRAMES := 3000
const FREED := "it was freed, or is not a voxel node"
const MESHER := "its mesher is not VoxelMesherBlocky or VoxelMesherCubes"


class ErrorLogger extends Logger:
	var _mutex := Mutex.new()
	var _messages: Array[String] = []

	func _log_error(_function: String, _file: String, _line: int, code: String, rationale: String, _editor: bool,
			_type: int, _backtraces: Array[ScriptBacktrace]) -> void:
		_mutex.lock()
		_messages.append(rationale if rationale != "" else code)
		_mutex.unlock()

	func take_messages() -> Array[String]:
		_mutex.lock()
		var messages := _messages
		_messages = []
		_mutex.unlock()
		return messages


var _failed := false
var _logger := ErrorLogger.new()
var _mesher: VoxelMesherBlocky


func _initialize() -> void:
	OS.add_logger(_logger)
	_run.call_deferred()


func _run() -> void:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	_mesher = VoxelMesherBlocky.new()
	_mesher.library = library

	_test_lists()
	_test_wrong_rays()
	_test_node_of_result()
	_test_cubes()
	for use_lod: bool in [false, true]:
		await _test_terrain(use_lod)
	await _test_manual_example()

	_check_errors([], "at the end")
	if _failed:
		print("Voxel raycaster test FAILED")
	else:
		print("Voxel raycaster test passed")
	quit(1 if _failed else 0)


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


## Each expected text must be in one error, and there must be no other errors
func _check_errors(expected: Array[String], what: String) -> void:
	var messages := _logger.take_messages()
	var ok := messages.size() == expected.size()
	for i in mini(messages.size(), expected.size()):
		ok = ok and messages[i].contains(expected[i])
	_check(ok, "%s: expected errors %s, got %s" % [what, expected, messages])


func _make_volume(transform: Transform3D, parent: Node = root) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = _mesher
	volume.transform = transform
	if parent != null:
		parent.add_child(volume)
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 1
	tool.do_box(Vector3i(-2, -2, -2), Vector3i(1, 1, 1))
	return volume


func _test_lists() -> void:
	var near := _make_volume(Transform3D(Basis(Vector3.UP, 0.3), Vector3(0, 0, -10)))
	var far := _make_volume(Transform3D(Basis(), Vector3(0, 0, -20)))
	# Its own transform alone would be somewhere else
	var parent := Node3D.new()
	parent.transform = Transform3D(Basis(Vector3.RIGHT, PI / 2.0).scaled(Vector3(2, 2, 2)), Vector3(0, 0, -6))
	root.add_child(parent)
	var child := _make_volume(Transform3D(Basis(), Vector3(0, 0.5, 0)), parent)
	# Not in the tree
	var outside := _make_volume(Transform3D(Basis(), Vector3(0, 0, -15)), null)
	var mesherless := VoxelVolume.new()
	var smooth := VoxelTerrain.new()
	smooth.mesher = VoxelMesherTransvoxel.new()
	var without_library := VoxelVolume.new()
	without_library.mesher = VoxelMesherBlocky.new()
	without_library.get_voxel_tool().set_voxel(Vector3i(), 1)
	var other := Node3D.new()
	var freed := _make_volume(Transform3D())
	freed.free()

	var origin := Vector3(0.1, 0.1, 0)
	var forward := Vector3.FORWARD

	_check(VoxelRaycaster.cast_ray(origin, forward, []) == null, "hit without nodes")
	_check(VoxelRaycaster.cast_ray(origin, forward, [near, far], 7.0) == null, "hit too far away")
	_check(VoxelRaycaster.cast_ray(origin, Vector3.UP, [near, far, child, outside], 100.0) == null, "hit above")
	_check(VoxelRaycaster.cast_ray(origin, forward, [without_library], 100.0) == null, "hit without a library")
	_check_errors([], "rays that hit nothing")

	for nodes: Array in [[near, far, outside], [outside, far, near]]:
		var hit := VoxelRaycaster.cast_ray(origin, forward, nodes, 100.0)
		_check(hit != null and hit.node == near, "the nearest volume was not hit")
	for nodes: Array in [[far, outside], [outside, far]]:
		var hit := VoxelRaycaster.cast_ray(origin, forward, nodes, 100.0)
		_check(hit != null and hit.node == outside and hit.position == Vector3i(0, 0, 1)
			and hit.previous_position == Vector3i(0, 0, 2) and is_equal_approx(hit.distance, 13.0)
			and hit.normal.is_equal_approx(Vector3.BACK), "wrong hit of a volume outside of the tree")

	# Turned by a quarter: the top of the child looks at the ray. It is at 2 * (0.5 + 2) in front of its parent.
	var child_hit := VoxelRaycaster.cast_ray(origin, forward, [near, far, child, outside], 100.0)
	_check(child_hit != null and child_hit.node == child and child_hit.position == Vector3i(0, 1, -1)
		and child_hit.previous_position == Vector3i(0, 2, -1) and is_equal_approx(child_hit.distance, 1.0)
		and child_hit.normal.is_equal_approx(Vector3.BACK), "wrong hit of a volume under a node")

	# A typed array works too
	var typed: Array[VoxelVolume] = [far, near]
	var typed_hit := VoxelRaycaster.cast_ray(origin, forward, typed, 100.0)
	_check(typed_hit != null and typed_hit.node == near, "wrong hit with a typed array")
	_check_errors([], "rays that hit something")

	# One error for each call, and the others still work
	for wrong: Array in [[freed, FREED], [null, FREED], [other, FREED], [5, FREED], ["volume", FREED],
			[mesherless, MESHER], [smooth, MESHER]]:
		var hit := VoxelRaycaster.cast_ray(origin, forward, [far, wrong[0], near], 100.0)
		_check(hit != null and hit.node == near, "not hit beside a node that can't be used")
		_check_errors(["node 1 of the list: " + wrong[1]], "list with a node that can't be used")
	var hit_beside := VoxelRaycaster.cast_ray(origin, forward, [smooth, near, other, null], 100.0)
	_check(hit_beside != null and hit_beside.node == near, "not hit beside nodes that can't be used")
	_check_errors(["node 0 of the list: %s. It was left out, like 2 more" % MESHER], "three nodes that can't be used")

	for node: Node in [near, far, parent, outside, mesherless, smooth, without_library, other]:
		node.free()


func _test_wrong_rays() -> void:
	var volume := _make_volume(Transform3D())
	for ray: Array in [
		[Vector3(NAN, 0, 0), Vector3.UP, 10.0],
		[Vector3.ZERO, Vector3(0, INF, 0), 10.0],
		[Vector3.ZERO, Vector3.UP, NAN],
	]:
		_check(VoxelRaycaster.cast_ray(ray[0], ray[1], [volume], ray[2]) == null, "hit with a wrong ray")
		_check_errors(["not finite"], "wrong ray")
	_check(VoxelRaycaster.cast_ray(Vector3(0, 9, 0), Vector3.ZERO, [volume]) == null, "hit without a direction")
	_check_errors([], "ray without a direction")
	volume.free()


func _test_node_of_result() -> void:
	var volume := _make_volume(Transform3D())
	var origin := Vector3(0.5, 6.0, 0.5)
	var hit := VoxelRaycaster.cast_ray(origin, Vector3.DOWN, [volume])
	_check(hit != null and hit.node == volume, "wrong node")
	_check(volume.get_voxel_tool().raycast(origin, Vector3.DOWN).node == null, "node in the result of a tool")
	volume.free()
	_check(hit.node == null and hit.position == Vector3i(0, 1, 0), "wrong result after the node was freed")
	_check_errors([], "node of a result")


func _test_cubes() -> void:
	var volume := VoxelVolume.new()
	volume.mesher = VoxelMesherCubes.new()
	volume.rotation = Vector3(0.3, 0.7, 0.1)
	root.add_child(volume)
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_COLOR
	tool.set_voxel(Vector3i(3, 0, 0), 0xffff)
	var from := volume.transform * Vector3(3.5, 5.0, 0.5)
	var hit := VoxelRaycaster.cast_ray(from, -volume.basis.y, [volume])
	_check(hit != null and hit.position == Vector3i(3, 0, 0) and hit.previous_position == Vector3i(3, 1, 0)
		and is_equal_approx(hit.distance, 4.0) and hit.normal.is_equal_approx(volume.basis.y), "wrong hit of a cube")
	volume.free()
	_check_errors([], "cubes")


## Ground of which only the part near a viewer is loaded, and a volume above it
func _test_terrain(use_lod: bool) -> void:
	var what := "VoxelLodTerrain" if use_lod else "VoxelTerrain"
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = 1
	generator.height = 0.0
	var terrain: VoxelNode
	if use_lod:
		var lod_terrain := VoxelLodTerrain.new()
		lod_terrain.view_distance = 64
		terrain = lod_terrain
	else:
		var fixed_terrain := VoxelTerrain.new()
		fixed_terrain.max_view_distance = 64
		terrain = fixed_terrain
	terrain.mesher = _mesher
	terrain.generator = generator
	terrain.rotation = Vector3(0.1, 0.2, 0.0)
	root.add_child(terrain)
	var viewer := VoxelViewer.new()
	root.add_child(viewer)
	var tool: VoxelTool = terrain.get_voxel_tool()

	var above := terrain.transform * Vector3(0.5, 20.0, 0.5)
	var down := -terrain.basis.y
	# Until the ground is loaded from below the viewer to 40 voxels away, which is less than the view distance
	var loaded := false
	for i in TIMEOUT_FRAMES:
		loaded = true
		for x in range(0, 41, 2):
			var start := terrain.transform * Vector3(x + 0.5, 20.0, 0.5)
			loaded = loaded and VoxelRaycaster.cast_ray(start, down, [terrain], 50.0) != null
		if loaded:
			break
		await process_frame
	_check(loaded, "%s: the ground near the viewer was not hit" % what)

	# Along the surface, from where it is loaded to where it is not. Both functions agree while blocks are loaded.
	var hits := 0
	var misses := 0
	for i in 200:
		var from := terrain.transform * Vector3(i * 2.0 + 0.5, 20.0, 0.5)
		for direction: Vector3 in [down, (down + terrain.basis.x * 0.7).normalized()]:
			var expected := tool.raycast(from, direction, 50.0)
			var hit := VoxelRaycaster.cast_ray(from, direction, [terrain], 50.0)
			if expected == null:
				misses += 1
				_check(hit == null, "%s: hit where nothing is loaded" % what)
				continue
			hits += 1
			_check(hit != null and hit.node == terrain and hit.position == expected.position
				and hit.previous_position == expected.previous_position
				and absf(hit.distance - expected.distance) < 0.001
				and hit.normal.is_equal_approx(expected.normal), "%s: not the same as with the tool" % what)
	_check(hits > 10, "%s: only %d hits" % [what, hits])
	if not use_lod:
		_check(misses > 10, "%s: only %d misses" % [what, misses])

	# The volume is above the ground, then in it
	var volume := _make_volume(Transform3D(Basis(Vector3.UP, 0.5), terrain.transform * Vector3(0.5, 6.0, 0.5)))
	for nodes: Array in [[terrain, volume], [volume, terrain]]:
		volume.position = terrain.transform * Vector3(0.5, 6.0, 0.5)
		var hit := VoxelRaycaster.cast_ray(above, down, nodes, 50.0)
		_check(hit != null and hit.node == volume, "%s: the volume above it was not hit" % what)
		volume.position = terrain.transform * Vector3(0.5, -5.0, 0.5)
		hit = VoxelRaycaster.cast_ray(above, down, nodes, 50.0)
		_check(hit != null and hit.node == terrain, "%s: not hit before the volume in it" % what)
	_check_errors([], what)
	for node: Node in [volume, terrain, viewer]:
		node.queue_free()
	await process_frame


func _test_manual_example() -> void:
	var volume := _make_volume(Transform3D(Basis(Vector3.UP, 0.4), Vector3(0, 0, -8)))
	volume.add_to_group("voxel_nodes")
	var camera := Camera3D.new()
	root.add_child(camera)
	var placed := _place_voxel(camera)
	_check(placed == volume and volume.get_voxel_count() == 4 * 4 * 4 + 1, "the example placed no voxel")
	var removed := _remove_voxel(camera)
	_check(removed == volume and volume.get_voxel_count() == 4 * 4 * 4, "the example removed no voxel")
	_check_errors([], "example")
	camera.free()
	volume.queue_free()
	await process_frame


# The two functions below are those of the manual (doc/source/blocky_terrain.md), and return the node

func _place_voxel(camera: Camera3D) -> VoxelNode:
	var nodes := get_nodes_in_group("voxel_nodes")
	var hit := VoxelRaycaster.cast_ray(camera.global_position, -camera.global_basis.z, nodes, 10.0)
	if hit != null:
		var tool: VoxelTool = hit.node.get_voxel_tool()
		tool.channel = VoxelBuffer.CHANNEL_TYPE
		tool.set_voxel(hit.previous_position, 1)
		return hit.node
	return null


func _remove_voxel(camera: Camera3D) -> VoxelNode:
	var nodes := get_nodes_in_group("voxel_nodes")
	var hit := VoxelRaycaster.cast_ray(camera.global_position, -camera.global_basis.z, nodes, 10.0)
	if hit != null:
		var tool: VoxelTool = hit.node.get_voxel_tool()
		tool.channel = VoxelBuffer.CHANNEL_TYPE
		tool.set_voxel(hit.position, 0)
		return hit.node
	return null
