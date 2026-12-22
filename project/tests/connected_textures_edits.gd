extends SceneTree
## Scene test for connected textures at mesh block borders after edits (fork addition, see FORK.md). Places and removes
## cubes of one `connect_group` around the point where eight mesh blocks meet: on each side of every face border and
## every edge, and in every corner. After each edit, all meshes must equal those of a terrain meshed from scratch with
## the same voxels. Exits with 1 on failure.
##   godot --headless --path project -s res://tests/connected_textures_edits.gd [-- --only=<cases, see CASES>]

const AIR := 0
const CUBE := 1
## Case name -> [node class, mesh block size, light enabled]
const CASES := {
	"terrain16": ["VoxelTerrain", 16, false],
	"terrain32": ["VoxelTerrain", 32, false],
	"light16": ["VoxelTerrain", 16, true],
	"light32": ["VoxelTerrain", 32, true],
	"lod16": ["VoxelLodTerrain", 16, false],
	"lod32": ["VoxelLodTerrain", 32, false],
}
## Lowest corners of cubes of 2x2x2 voxels: at the corner, on the 3 edges and on the 3 face borders. When one voxel
## of such a cube changes, the tiles change in all blocks sharing a face or an edge with the block of that voxel.
const CLUSTERS: Array[Vector3i] = [
	Vector3i(-1, -1, -1),
	Vector3i(8, -1, -1), Vector3i(-1, 8, -1), Vector3i(-1, -1, 8),
	Vector3i(-1, 8, 8), Vector3i(8, -1, 8), Vector3i(8, 8, -1),
]
## Frames without any work before a terrain counts as done. An edit takes a few to go through the queues.
const QUIET_FRAMES := 6
## Mesh comparisons per case: before edits and after each edit, for 2 edits of 8 voxels in 7 clusters, then for 4 times 6
## edits in opposite corners
const CHECKS_PER_CASE := (7 * 16 + 1) + (4 * 6 + 1)
## Only there to end the test if something hangs
const TIMEOUT_MSEC := 120000

var _failed := false
var _timed_out := false
## Number of times all meshes were compared to the end. A script error stops a function without failing the test.
var _finished_checks := 0


## Read by several threads, so `cubes` must not change once the generator is used
class CubesGenerator extends VoxelGeneratorScript:
	var cubes := {}

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		if lod > 0:
			return
		var last := out_buffer.get_size() - Vector3i.ONE
		for cube: Vector3i in cubes:
			var pos := cube - origin
			if pos == pos.clamp(Vector3i.ZERO, last):
				out_buffer.set_voxel(CUBE, pos.x, pos.y, pos.z, VoxelBuffer.CHANNEL_TYPE)


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var only := PackedStringArray(CASES.keys())
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--only="):
			only = arg.trim_prefix("--only=").split(",")
	var viewer := VoxelViewer.new()
	viewer.view_distance = 128
	root.add_child(viewer)
	# The first terrain starts the processing of VoxelEngine, which tells tasks where viewers are. Tasks running before
	# that count as too far from any viewer, and blocks whose meshing is cancelled this way are not meshed again later.
	# So let an empty terrain start it.
	root.add_child(VoxelTerrain.new())
	for i in 3:
		await process_frame
	for case_name in only:
		if not CASES.has(case_name):
			_check(false, "unknown case %s" % case_name)
			continue
		await _test_connected_tiles(case_name)
		if not _timed_out:
			await _test_opposite_corners(case_name)
		if _timed_out:
			break
	_check(_finished_checks == only.size() * CHECKS_PER_CASE,
			"only %d mesh comparisons were completed" % _finished_checks)
	print("Connected textures edits test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


## Removes each voxel of the clusters and places it again. Tiles change across face borders and edges.
func _test_connected_tiles(case_name: String) -> void:
	var cubes := {}
	var edits: Array[Vector3i] = []
	for cluster in CLUSTERS:
		for i in 8:
			var pos := cluster + Vector3i(i & 1, (i >> 1) & 1, i >> 2)
			cubes[pos] = true
			edits.append_array([pos, pos])
	await _test_edits(case_name + " tiles", CASES[case_name], cubes, edits, false)


## No face is in one plane with voxels of the block across the corner, so tiles never depend on those, but baked
## occlusion does if there is nothing between the two voxels.
func _test_opposite_corners(case_name: String) -> void:
	var edits: Array[Vector3i] = []
	for a: Vector3i in [Vector3i(0, 0, 0), Vector3i(-1, 0, 0), Vector3i(0, -1, 0), Vector3i(0, 0, -1)]:
		var b := -Vector3i.ONE - a
		# Place a, place b, remove a, place a, remove b, remove a
		edits.append_array([a, b, a, a, b, a])
	await _test_edits(case_name + " corners", CASES[case_name], {}, edits, true)


## Starts from `cubes`, then for each position of `edits` removes the cube there, or places one if there is none
func _test_edits(
		what: String, settings: Array, cubes: Dictionary, edits: Array[Vector3i], opposite_corners: bool) -> void:
	var begin_msec := Time.get_ticks_msec()
	var block_size: int = settings[1]

	# One terrain meshed from scratch per different state
	var states: Array[Dictionary] = [cubes]
	for pos in edits:
		var state := states[-1].duplicate()
		if not state.erase(pos):
			state[pos] = true
		states.append(state)
	var keys: Array[String] = []
	var references := {}
	for state in states:
		var positions := state.keys()
		positions.sort()
		keys.append(str(positions))
		if not references.has(keys[-1]):
			references[keys[-1]] = _make_terrain(settings, state)
	var edited := _make_terrain(settings, cubes)
	if not await _settle(references.values() + [edited], block_size):
		_check(false, "%s: timed out loading" % what)
		return
	var expected := {}
	for key: String in references:
		expected[key] = _get_meshes(references[key])
		references[key].queue_free()
	_check_meshes(what + ": before edits", _get_meshes(edited), expected[keys[0]])

	var vt := edited.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	# How many blocks had to change, by the number of axes in which they are apart from the edited block
	var changed_blocks := [0, 0, 0, 0]
	for i in edits.size():
		var pos := edits[i]
		var placed: bool = states[i + 1].has(pos)
		var edit_name := "%s: edit %d, %s %s" % [what, i, "placed" if placed else "removed", pos]
		var before: Dictionary = expected[keys[i]]
		var after: Dictionary = expected[keys[i + 1]]
		var bpos := _get_block_position(pos, block_size)

		# Make sure the edit really shows in the neighbor blocks, otherwise the test would prove nothing
		for neighbor in _get_blocks_around(pos, block_size):
			var axes := _count_axes(neighbor - bpos)
			var changed := false
			if axes == 3:
				changed = before.get(neighbor) != after.get(neighbor)
				var has_opposite := states[i].has(-Vector3i.ONE - pos)
				_check(changed or not (opposite_corners and has_opposite),
						"%s changes nothing across the corner" % edit_name)
			else:
				changed = _get_uvs(before, neighbor) != _get_uvs(after, neighbor)
				_check(changed or opposite_corners, "%s changes no UVs in block %s" % [edit_name, neighbor])
			if changed:
				changed_blocks[axes] += 1

		vt.set_voxel(pos, CUBE if placed else AIR)
		if not await _settle([edited], block_size):
			_check(false, "%s: timed out" % edit_name)
			return
		_check_meshes(edit_name, _get_meshes(edited), after)
	edited.queue_free()
	await process_frame
	print("%s: %d edits, %d states, changed blocks: %d edited, %d across a face, %d across an edge, %d across a corner (%d ms)"
			% ([what, edits.size(), expected.size()] + changed_blocks + [Time.get_ticks_msec() - begin_msec]))


func _make_terrain(settings: Array, cubes: Dictionary) -> VoxelNode:
	var block_size: int = settings[1]
	var with_light: bool = settings[2]

	var cube := VoxelBlockyModelCube.new()
	cube.atlas_size_in_tiles = Vector2i(8, 1)
	cube.connect_group = 1
	cube.connect_uv_offsets = PackedVector2Array(
			[Vector2(0.125, 0), Vector2(0.25, 0), Vector2(0.375, 0), Vector2(0.5, 0)])
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), cube]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = with_light
	var generator := CubesGenerator.new()
	generator.cubes = cubes

	var terrain: VoxelNode
	if settings[0] == "VoxelLodTerrain":
		var lod_terrain := VoxelLodTerrain.new()
		lod_terrain.lod_count = 2
		lod_terrain.lod_distance = 128
		lod_terrain.view_distance = 128
		lod_terrain.threaded_update_enabled = false
		lod_terrain.voxel_bounds = AABB(-Vector3.ONE * block_size * 2, Vector3.ONE * block_size * 4)
		terrain = lod_terrain
	else:
		var fixed_terrain := VoxelTerrain.new()
		fixed_terrain.max_view_distance = 128
		fixed_terrain.light_enabled = with_light
		fixed_terrain.bounds = AABB(-Vector3.ONE * block_size, Vector3.ONE * block_size * 2)
		terrain = fixed_terrain
	terrain.mesh_block_size = block_size
	terrain.generate_collisions = false
	terrain.mesher = mesher
	terrain.generator = generator
	root.add_child(terrain)
	return terrain


## Waits until the eight blocks around the origin are meshed and there was nothing to do for a few frames
func _settle(terrains: Array, block_size: int) -> bool:
	var deadline := Time.get_ticks_msec() + TIMEOUT_MSEC
	var quiet := 0
	while quiet < QUIET_FRAMES:
		if Time.get_ticks_msec() > deadline:
			_timed_out = true
			_print_busy(terrains, block_size)
			return false
		await process_frame
		var idle := _is_engine_idle()
		for terrain: VoxelNode in terrains:
			idle = idle and _is_terrain_idle(terrain, block_size)
		quiet = quiet + 1 if idle else 0
	return true


## Tells what a timeout was waiting for
func _print_busy(terrains: Array, block_size: int) -> void:
	var stats := VoxelEngine.get_stats()
	printerr("Tasks: ", stats.tasks, ", ", stats.thread_pools)
	for i in terrains.size():
		if _is_terrain_idle(terrains[i], block_size):
			continue
		var blocks := []
		for bpos in _get_blocks_around(Vector3i.ZERO, block_size):
			var box := AABB(bpos * block_size, Vector3.ONE * block_size)
			if terrains[i] is VoxelLodTerrain:
				if not terrains[i].is_area_meshed(box, 0):
					blocks.append([bpos, terrains[i].debug_get_mesh_block_info(bpos, 0)])
			elif not terrains[i].is_area_meshed(box):
				blocks.append(bpos)
		printerr("Terrain %d of %d is busy: blocks not meshed: %s, statistics: %s" % [
				i, terrains.size(), blocks, terrains[i].get_statistics()])


func _is_engine_idle() -> bool:
	var stats := VoxelEngine.get_stats()
	if stats.thread_pools.general.tasks > 0:
		return false
	for count: int in stats.tasks.values():
		if count > 0:
			return false
	return true


func _is_terrain_idle(terrain: VoxelNode, block_size: int) -> bool:
	var box := AABB(-Vector3.ONE * block_size, Vector3.ONE * block_size * 2)
	if terrain is VoxelLodTerrain:
		return terrain.is_area_meshed(box, 0)
	if not terrain.is_area_meshed(box):
		return false
	var stats: Dictionary = terrain.get_statistics()
	return stats.light_unlit_blocks == 0 and stats.light_queued_blocks == 0 and stats.light_tasks_running == 0


## Mesh block position -> array of the arrays of each surface. Blocks without a mesh are left out.
func _get_meshes(terrain: VoxelNode) -> Dictionary:
	var node: Node
	if terrain is VoxelLodTerrain:
		# The only access to its meshes from scripts
		var path := "user://connected_textures_edits_%d.scn" % OS.get_process_id()
		_check(terrain.debug_dump_as_scene(path, false) == OK, "dump the terrain")
		var scene: PackedScene = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
		DirAccess.remove_absolute(path)
		node = scene.instantiate()
	else:
		node = terrain.convert_to_nodes(VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
	var meshes := {}
	for mesh_instance: MeshInstance3D in node.find_children("Block_*", "MeshInstance3D", true, false):
		# Block_x_y_z, or Block_x_y_z_LODn
		var parts := String(mesh_instance.name).split("_")
		if parts.size() > 4 and parts[4] != "LOD0":
			continue
		var surfaces := []
		for surface in mesh_instance.mesh.get_surface_count():
			surfaces.append(mesh_instance.mesh.surface_get_arrays(surface))
		if not surfaces.is_empty():
			meshes[Vector3i(int(parts[1]), int(parts[2]), int(parts[3]))] = surfaces
	node.free()
	return meshes


func _get_uvs(meshes: Dictionary, bpos: Vector3i) -> Array:
	return meshes.get(bpos, []).map(func(arrays: Array) -> PackedVector2Array: return arrays[Mesh.ARRAY_TEX_UV])


func _check_meshes(what: String, meshes: Dictionary, expected: Dictionary) -> void:
	var positions := expected.duplicate()
	positions.merge(meshes)
	for bpos: Vector3i in positions:
		if meshes.get(bpos) != expected.get(bpos):
			var same_uvs := _get_uvs(meshes, bpos) == _get_uvs(expected, bpos)
			_check(false, "%s: the mesh of block %s differs from one meshed from scratch (%s)" % [
					what, bpos, "same UVs" if same_uvs else "different UVs"])
	_finished_checks += 1


func _get_block_position(pos: Vector3i, block_size: int) -> Vector3i:
	return Vector3i((Vector3(pos) / block_size).floor())


## Blocks containing the voxel or one of the 26 around it
func _get_blocks_around(pos: Vector3i, block_size: int) -> Array[Vector3i]:
	var a := _get_block_position(pos - Vector3i.ONE, block_size)
	var b := _get_block_position(pos + Vector3i.ONE, block_size)
	var blocks: Array[Vector3i] = []
	for x in range(a.x, b.x + 1):
		for y in range(a.y, b.y + 1):
			for z in range(a.z, b.z + 1):
				blocks.append(Vector3i(x, y, z))
	return blocks


func _count_axes(offset: Vector3i) -> int:
	return int(offset.x != 0) + int(offset.y != 0) + int(offset.z != 0)
