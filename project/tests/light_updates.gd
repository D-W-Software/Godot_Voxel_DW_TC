extends SceneTree
## Lighting regression tests (fork addition, see FORK.md): light follows library and mesher changes, edits are never
## meshed with light that is not computed yet, edits that change no visible light mesh nothing else, meshes get the color
## of light, light is not sent to multiplayer clients, and mesh blocks hidden by occlusion culling keep casting shadows.
## Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/light_updates.gd [-- --only=library,edit,unchanged,colored,colored_mesh,multiplayer,shadows]

const AIR := 0
const STONE := 1
const LAMP := 2
const RED_LAMP := 3
const BLUE_LAMP := 4
const REGION_DIR := "user://light_updates_regions"
const PORT := 29571
const COLORED_PORT := 29574
const TIMEOUT_FRAMES := 1500

var _failed := false


class FlatStone extends VoxelGeneratorScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		if origin.y < 0:
			out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)


## Counts the warnings about terrains and meshers that do not agree about colored light
class MismatchCounter extends Logger:
	var count := 0

	func _log_error(
			_function: String, _file: String, _line: int, code: String, rationale: String, _editor_notify: bool,
			_error_type: int, _script_backtraces: Array[ScriptBacktrace]
	) -> void:
		if (code + rationale).contains("colored_light_enabled"):
			count += 1


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	Engine.max_fps = 60
	var only := PackedStringArray(["library", "edit", "unchanged", "colored", "colored_mesh", "multiplayer", "shadows"])
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--only="):
			only = arg.trim_prefix("--only=").split(",")
	if only.has("library"):
		await _test_library_change()
	if only.has("edit"):
		await _test_edit_mesh_light()
	if only.has("unchanged"):
		await _test_unchanged_light()
	if only.has("colored"):
		await _test_colored_light()
	if only.has("colored_mesh"):
		await _test_colored_mesh()
	if only.has("multiplayer"):
		await _test_multiplayer(PORT, false)
		await _test_multiplayer(COLORED_PORT, true)
	if only.has("shadows"):
		await _test_culled_shadows()
	print("Light updates test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _make_library(emission: int) -> VoxelBlockyLibrary:
	var library := VoxelBlockyLibrary.new()
	var lamp := VoxelBlockyModelCube.new()
	lamp.light_emission = emission
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), lamp]
	library.bake()
	return library


## The same with two colored lamps, which let light through
func _make_colored_library() -> VoxelBlockyLibrary:
	var library := _make_library(14)
	var red := VoxelBlockyModelCube.new()
	red.light_emission = 14
	red.light_color = Color(1, 0, 0)
	red.light_opacity = 0
	var blue := VoxelBlockyModelCube.new()
	blue.light_emission = 12
	blue.light_color = Color(0, 0.5, 1)
	blue.light_opacity = 0
	library.models = library.models + [red, blue]
	library.bake()
	return library


func _make_mesher(library: VoxelBlockyLibrary) -> VoxelMesherBlocky:
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = true
	return mesher


func _make_terrain(library: VoxelBlockyLibrary) -> VoxelTerrain:
	var terrain := VoxelTerrain.new()
	terrain.mesher = _make_mesher(library)
	terrain.generator = FlatStone.new()
	terrain.max_view_distance = 32
	terrain.generate_collisions = false
	terrain.light_enabled = true
	return terrain


func _make_viewer() -> VoxelViewer:
	var viewer := VoxelViewer.new()
	viewer.view_distance = 32
	return viewer


func _get_tool(terrain: VoxelTerrain) -> VoxelTool:
	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	return vt


## Waits until lighting had nothing to do for a while
func _settle(terrain: VoxelTerrain) -> void:
	var quiet := 0
	for i in TIMEOUT_FRAMES:
		await process_frame
		var s := terrain.get_statistics()
		var idle: bool = s.light_blocks_lit > 0 and s.light_unlit_blocks == 0 and s.light_queued_blocks == 0 \
				and s.light_tasks_running == 0
		quiet = quiet + 1 if idle else 0
		if quiet >= 40:
			return
	_check(false, "timed out waiting for light to settle")


func _test_library_change() -> void:
	var library := _make_library(14)
	var terrain := _make_terrain(library)
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	await _settle(terrain)
	var beside := Vector3i(5, 6, 4)
	vt.set_voxel(Vector3i(4, 6, 4), LAMP)
	await _settle(terrain)
	_check(vt.get_voxel_light(beside) == Vector2i(15, 13), "lamp placed: %s" % vt.get_voxel_light(beside))

	library.models[LAMP].light_emission = 4
	library.bake()
	await _settle(terrain)
	_check(vt.get_voxel_light(beside) == Vector2i(15, 3), "library baked again: %s" % vt.get_voxel_light(beside))

	# Baking without changing light must not light everything again
	var lit_before: int = terrain.get_statistics().light_blocks_lit
	library.bake()
	await _settle(terrain)
	_check(terrain.get_statistics().light_blocks_lit == lit_before, "baking with the same light relights nothing")

	terrain.mesher = _make_mesher(_make_library(9))
	await _settle(terrain)
	_check(vt.get_voxel_light(beside) == Vector2i(15, 8), "mesher replaced: %s" % vt.get_voxel_light(beside))

	# Off and on again at once, while tasks may still run
	for i in 5:
		terrain.light_enabled = false
		terrain.light_enabled = true
		await process_frame
	await _settle(terrain)
	_check(vt.get_voxel_light(beside) == Vector2i(15, 8), "light toggled: %s" % vt.get_voxel_light(beside))
	terrain.queue_free()
	await process_frame


## Sky light baked on the floor of a one-voxel hole dug at `pos` in the flat ground, or -1 if it is not meshed yet
func _get_floor_light(terrain: VoxelTerrain, pos: Vector3i) -> float:
	var bs := terrain.mesh_block_size
	var bpos := Vector3i((Vector3(pos) / bs).floor())
	var node := terrain.convert_to_nodes(VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
	var result := -1.0
	for child in node.get_children():
		if String(child.name) != "Block_%d_%d_%d" % [bpos.x, bpos.y, bpos.z]:
			continue
		var local := Vector3(pos - bpos * bs)
		for surface in child.mesh.get_surface_count():
			var arrays: Array = child.mesh.surface_get_arrays(surface)
			for i in arrays[Mesh.ARRAY_VERTEX].size():
				var v: Vector3 = arrays[Mesh.ARRAY_VERTEX][i]
				if arrays[Mesh.ARRAY_NORMAL][i].y > 0.5 and absf(v.y - local.y) < 0.01 \
						and AABB(local - Vector3(0.01, 0.5, 0.01), Vector3(1.02, 1, 1.02)).has_point(v):
					result = arrays[Mesh.ARRAY_CUSTOM0][i * 2]
	node.free()
	return result


func _test_edit_mesh_light() -> void:
	var terrain := _make_terrain(_make_library(14))
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	await _settle(terrain)
	var dark := 0
	var worst_frames := 0
	for i in 20:
		var pos := Vector3i(1 + (i % 7) * 2, -1, 1 + (i / 7) * 2)
		vt.set_voxel(pos, AIR)
		var light := -1.0
		var frames := 0
		while light < 0.0 and frames < 120:
			await process_frame
			frames += 1
			light = _get_floor_light(terrain, pos)
		_check(light >= 0.0, "hole %s not meshed after %d frames" % [pos, frames])
		if light < 0.99:
			dark += 1
		worst_frames = maxi(worst_frames, frames)
	print("Edits first meshed with wrong light: %d of 20, frames until meshed: %d at most" % [dark, worst_frames])
	_check(dark == 0, "%d edits were first meshed with wrong light" % dark)
	terrain.queue_free()
	await process_frame


## Current mesh of each mesh block that has one, by name. Meshing a block again gives it another Mesh object.
func _get_meshes(terrain: VoxelTerrain) -> Dictionary:
	var node := terrain.convert_to_nodes(VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
	var meshes := {}
	for child in node.get_children():
		meshes[String(child.name)] = child.mesh
	node.free()
	return meshes


## Names of the blocks whose mesh is not the one in `before`
func _get_remeshed(terrain: VoxelTerrain, before: Dictionary) -> Array[String]:
	var names: Array[String] = []
	var meshes := _get_meshes(terrain)
	for block_name: String in meshes:
		if meshes[block_name] != before.get(block_name):
			names.append(block_name)
	return names


## Edits that change no light, or no light that meshes show, must not mesh other blocks again
func _test_unchanged_light() -> void:
	var terrain := _make_terrain(_make_library(14))
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	await _settle(terrain)
	var lamp := Vector3i(8, 2, 8)
	var meshes := _get_meshes(terrain)
	vt.set_voxel(lamp, LAMP)
	await _settle(terrain)
	var remeshed := _get_remeshed(terrain, meshes)
	_check(remeshed.size() > 1, "a lamp meshes the blocks around it again: %s" % [remeshed])

	# Metadata: no lighting task and no mesh update
	meshes = _get_meshes(terrain)
	var tasks: int = terrain.get_statistics().light_tasks
	vt.set_voxel_metadata(lamp, "test")
	_check(terrain.get_statistics().light_queued_blocks == 0, "metadata queues no lighting")
	await _settle(terrain)
	_check(vt.get_voxel_metadata(lamp) == "test", "metadata is set")
	_check(terrain.get_statistics().light_tasks == tasks, "metadata starts no lighting task")
	remeshed = _get_remeshed(terrain, meshes)
	_check(remeshed.is_empty(), "metadata meshes nothing again: %s" % [remeshed])

	# The same voxel again: its light is removed and added again, only the edited block is meshed
	vt.set_voxel(lamp, LAMP)
	await _settle(terrain)
	remeshed = _get_remeshed(terrain, meshes)
	_check(terrain.get_statistics().light_tasks > tasks, "the edit is lit")
	_check(remeshed.all(func(n: String) -> bool: return n == "Block_0_0_0"),
			"an edit that changes no light meshes its block only: %s" % [remeshed])
	terrain.queue_free()
	await process_frame

	# A mesher that does not show light: blocks are meshed once lit, then only where they are edited
	terrain = _make_terrain(_make_library(14))
	terrain.mesher.light_enabled = false
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	vt = _get_tool(terrain)
	await _settle(terrain)
	meshes = _get_meshes(terrain)
	_check(meshes.size() >= 4, "blocks are meshed after their light: %d" % meshes.size())
	vt.set_voxel(lamp, LAMP)
	await _settle(terrain)
	_check(vt.get_voxel_light(lamp + Vector3i(0, 0, 10)) == Vector2i(15, 4), "light is computed for scripts")
	remeshed = _get_remeshed(terrain, meshes)
	_check(remeshed == (["Block_0_0_0"] as Array[String]), "only the edited block is meshed: %s" % [remeshed])
	terrain.queue_free()
	await process_frame


## Checks the light around a red lamp at `red` and a blue one at `blue` in the open air. If `colored` is off, both are
## white.
func _check_lamps(vt: VoxelTool, red: Vector3i, blue: Vector3i, colored: bool, what: String) -> void:
	for dz in range(-3, 4):
		for dy in range(-2, 3):
			for dx in range(-3, 12):
				var pos := red + Vector3i(dx, dy, dz)
				if pos == red or pos == blue:
					continue
				var to_red := (pos - red).abs()
				var to_blue := (pos - blue).abs()
				var r := maxi(0, 14 - to_red.x - to_red.y - to_red.z)
				var b := maxi(0, 12 - to_blue.x - to_blue.y - to_blue.z)
				var g := maxi(0, 6 - to_blue.x - to_blue.y - to_blue.z)
				var block := maxi(r, b)
				if not colored:
					r = block
					g = block
					b = block
				var light := vt.get_voxel_light(pos)
				var color := vt.get_voxel_light_color(pos)
				_check(light.y == block, "%s: block light at %s is %d, expected %d" % [what, pos, light.y, block])
				_check(color.is_equal_approx(Color(r / 15.0, g / 15.0, b / 15.0)),
						"%s: color at %s is %s, expected %s" % [what, pos, color * 15, [r, g, b]])


func _save(terrain: VoxelTerrain) -> void:
	var tracker := terrain.save_modified_blocks()
	for i in TIMEOUT_FRAMES:
		if tracker.is_complete():
			return
		await process_frame
	_check(false, "timed out waiting for blocks to be saved")


func _remove_dir(path: String) -> void:
	if not DirAccess.dir_exists_absolute(path):
		return
	for dir in DirAccess.get_directories_at(path):
		_remove_dir(path.path_join(dir))
	for file in DirAccess.get_files_at(path):
		DirAccess.remove_absolute(path.path_join(file))
	DirAccess.remove_absolute(path)


func _make_region_stream() -> VoxelStreamRegionFiles:
	var stream := VoxelStreamRegionFiles.new()
	stream.directory = REGION_DIR
	return stream


func _test_colored_light() -> void:
	_remove_dir(REGION_DIR)
	var library := _make_colored_library()
	var terrain := _make_terrain(library)
	terrain.stream = _make_region_stream()
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	# Switch while blocks load and lighting tasks run
	for i in 21:
		terrain.colored_light_enabled = not terrain.colored_light_enabled
		await process_frame
	_check(terrain.colored_light_enabled, "colored light is on")
	await _settle(terrain)
	# On both sides of x = 0, where blocks, region files and the regions of lighting tasks end
	var red := Vector3i(-3, 6, 4)
	var blue := Vector3i(3, 6, 4)
	_check(vt.get_voxel_light(red) == Vector2i(15, 0), "open sky: %s" % vt.get_voxel_light(red))
	vt.set_voxel(red, RED_LAMP)
	vt.set_voxel(blue, BLUE_LAMP)
	await _settle(terrain)
	_check_lamps(vt, red, blue, true, "lamps placed")

	terrain.colored_light_enabled = false
	await _settle(terrain)
	_check_lamps(vt, red, blue, false, "colored light off")
	await _save(terrain)

	# Region files were made with the default format: blocks that have or had colored light must still fit in
	terrain.colored_light_enabled = true
	await _settle(terrain)
	_check_lamps(vt, red, blue, true, "colored light on again")
	vt.set_voxel(Vector3i(4, 8, 5), STONE)
	vt.set_voxel(Vector3i(-4, 8, 5), STONE)
	await _save(terrain)
	await _settle(terrain)
	terrain.light_enabled = false
	vt.set_voxel(Vector3i(6, 8, 5), STONE)
	await _save(terrain)

	# Pasting voxels with their light must not bring the light with it
	terrain.light_enabled = true
	await _settle(terrain)
	var buffer := VoxelBuffer.new()
	buffer.create(3, 3, 3)
	var mask := (1 << VoxelBuffer.CHANNEL_TYPE) | (1 << VoxelBuffer.CHANNEL_DATA5)
	vt.copy(red - Vector3i.ONE, buffer, mask)
	_check(buffer.get_channel_depth(VoxelBuffer.CHANNEL_DATA5) == VoxelBuffer.DEPTH_16_BIT, "colored light is copied")
	var far := Vector3i(-3, 6, -20)
	vt.paste(far - Vector3i.ONE, buffer, mask)
	vt.set_voxel(far, AIR)
	await _settle(terrain)
	_check(vt.get_voxel_light(far) == Vector2i(15, 0), "light is not pasted: %s" % vt.get_voxel_light(far))
	terrain.queue_free()
	await process_frame

	terrain = _make_terrain(library)
	terrain.stream = _make_region_stream()
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	vt = _get_tool(terrain)
	await _settle(terrain)
	for pos: Vector3i in [Vector3i(4, 8, 5), Vector3i(-4, 8, 5), Vector3i(6, 8, 5)]:
		_check(vt.get_voxel(pos) == STONE, "the edit at %s was saved" % pos)
	_check(vt.get_voxel(red) == RED_LAMP and vt.get_voxel(blue) == BLUE_LAMP, "the lamps were saved")
	_check(vt.get_voxel_light(red + Vector3i.UP) == Vector2i(15, 13), "loaded blocks are lit again")
	terrain.queue_free()
	await process_frame
	_remove_dir(REGION_DIR)


## Compares the light in the meshes of the flat ground with the light of the voxels above it, around colored lamps
func _check_ground_light(terrain: VoxelTerrain, what: String) -> void:
	var vt := _get_tool(terrain)
	var bs := terrain.mesh_block_size
	var red_vertices := 0
	var blue_vertices := 0
	var mixed_vertices := 0
	var meshes := _get_meshes(terrain)
	for block_name: String in meshes:
		var numbers := block_name.trim_prefix("Block_").split("_")
		var origin := Vector3(int(numbers[0]), int(numbers[1]), int(numbers[2])) * bs
		var mesh: Mesh = meshes[block_name]
		for surface in mesh.get_surface_count():
			var arrays := mesh.surface_get_arrays(surface)
			if not arrays[Mesh.ARRAY_CUSTOM0] is PackedByteArray:
				_check(false, "%s: the mesh of %s has no colored light" % [what, block_name])
				continue
			var light: PackedByteArray = arrays[Mesh.ARRAY_CUSTOM0]
			for i in arrays[Mesh.ARRAY_VERTEX].size():
				var v: Vector3 = arrays[Mesh.ARRAY_VERTEX][i] + origin
				if arrays[Mesh.ARRAY_NORMAL][i].y < 0.5 or absf(v.y) > 0.01 or absf(v.x) > 12 or absf(v.z) > 12:
					continue
				var corner := Vector3i(v.round())
				var expected := Color(0, 0, 0, 0)
				for offset: Vector3i in [Vector3i(-1, 0, -1), Vector3i(0, 0, -1), Vector3i(-1, 0, 0), Vector3i.ZERO]:
					expected += vt.get_voxel_light_color(corner + offset) * 0.25
				var actual := Color8(light[i * 4 + 1], light[i * 4 + 2], light[i * 4 + 3], light[i * 4])
				var difference := actual - expected
				var error := maxf(maxf(absf(difference.r), absf(difference.g)), maxf(absf(difference.b), absf(difference.a)))
				_check(error < 0.003, "%s: light at %s is %s, expected %s" % [what, v, actual, expected])
				red_vertices += int(actual.r > 0.0 and actual.b == 0.0)
				blue_vertices += int(actual.b > 0.0 and actual.r == 0.0)
				mixed_vertices += int(actual.b > 0.0 and actual.r > 0.0)
	_check(red_vertices > 0 and blue_vertices > 0 and mixed_vertices > 0,
			"%s: vertices with red, blue and mixed light: %s" % [what, [red_vertices, blue_vertices, mixed_vertices]])


func _test_colored_mesh() -> void:
	var counter := MismatchCounter.new()
	OS.add_logger(counter)
	var terrain := _make_terrain(_make_colored_library())
	# One after the other, as scripts do. This must not warn.
	terrain.colored_light_enabled = true
	terrain.mesher.colored_light_enabled = true
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	await _settle(terrain)
	vt.set_voxel(Vector3i(-5, 0, 4), RED_LAMP)
	vt.set_voxel(Vector3i(5, 0, 4), BLUE_LAMP)
	await _settle(terrain)
	_check_ground_light(terrain, "colored meshes")
	_check(counter.count == 0, "no warning if the options agree: %d" % counter.count)

	# Either way around, for as long as it lasts: one warning per terrain
	terrain.colored_light_enabled = false
	await _settle(terrain)
	_check(counter.count == 1, "one warning if only the mesher has colored light: %d" % counter.count)
	terrain.colored_light_enabled = true
	terrain.mesher.colored_light_enabled = false
	await _settle(terrain)
	_check(counter.count == 1, "the warning is not repeated: %d" % counter.count)
	terrain.queue_free()
	await process_frame

	terrain = _make_terrain(_make_colored_library())
	terrain.colored_light_enabled = true
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	await _settle(terrain)
	_check(counter.count == 2, "one warning if only the terrain has colored light: %d" % counter.count)
	terrain.queue_free()
	await process_frame
	OS.remove_logger(counter)


## `colored`: both sides have colored light, and the lamps are red.
func _test_multiplayer(port: int, colored: bool) -> void:
	var server_root := Node3D.new()
	server_root.name = "ServerRoot"
	var client_root := Node3D.new()
	client_root.name = "ClientRoot"
	root.add_child(server_root)
	root.add_child(client_root)
	set_multiplayer(MultiplayerAPI.create_default_interface(), server_root.get_path())
	set_multiplayer(MultiplayerAPI.create_default_interface(), client_root.get_path())
	var server_peer := ENetMultiplayerPeer.new()
	var client_peer := ENetMultiplayerPeer.new()
	server_peer.set_bind_ip("127.0.0.1")
	_check(server_peer.create_server(port) == OK, "create server")
	_check(client_peer.create_client("127.0.0.1", port) == OK, "create client")
	server_root.multiplayer.multiplayer_peer = server_peer
	client_root.multiplayer.multiplayer_peer = client_peer

	var library := _make_colored_library() if colored else _make_library(14)
	var lamp := RED_LAMP if colored else LAMP
	var server := _make_terrain(library)
	server.name = "Terrain"
	var client := _make_terrain(library)
	client.name = "Terrain"
	client.generator = null
	client.automatic_loading_enabled = false
	# So what the client's light channel holds can only come from the server
	client.light_enabled = false
	server.colored_light_enabled = colored
	client.colored_light_enabled = colored
	for terrain: VoxelTerrain in [server, client]:
		var synchronizer := VoxelTerrainMultiplayerSynchronizer.new()
		synchronizer.name = "Synchronizer"
		terrain.add_child(synchronizer)
	server_root.add_child(server)
	client_root.add_child(client)
	server.add_child(_make_viewer())
	client.add_child(_make_viewer())
	for i in 300:
		if client_peer.get_connection_status() == MultiplayerPeer.CONNECTION_CONNECTED:
			break
		await process_frame
	await _settle(server)

	# The client enters blocks that are already lit
	var remote_viewer := _make_viewer()
	remote_viewer.requires_data_block_notifications = true
	remote_viewer.set_network_peer_id(client_root.multiplayer.get_unique_id())
	server.add_child(remote_viewer)
	var above := Vector3i(4, 3, 4)
	var vt := _get_tool(client)
	for i in 300:
		await process_frame
		if vt.is_area_editable(AABB(above, Vector3.ONE)):
			break
	var server_vt := _get_tool(server)
	_check(server_vt.get_voxel_light(above) == Vector2i(15, 0), "server is lit")
	_check(vt.is_area_editable(AABB(above, Vector3.ONE)), "client received blocks")
	_check(vt.get_voxel(Vector3i(4, -1, 4)) == STONE, "client received voxels")
	_check(vt.get_voxel_light(above) == Vector2i(0, 0), "blocks are sent without light: %s" % vt.get_voxel_light(above))

	# An edit next to lit voxels
	server_vt.value = lamp
	server_vt.do_box(above, above + Vector3i(2, 0, 0))
	for i in 120:
		await process_frame
		if vt.get_voxel(above) == lamp:
			break
	_check(vt.get_voxel(above) == lamp, "client received the edit")
	server_vt.value = AIR
	await _settle(server)
	server_vt.do_box(above, above + Vector3i(2, 2, 0))
	for i in 120:
		await process_frame
		if vt.get_voxel(above) == AIR:
			break
	_check(vt.get_voxel(above) == AIR, "client received the second edit")
	_check(vt.get_voxel_light(above + Vector3i.UP) == Vector2i(0, 0),
			"edits are sent without light: %s" % vt.get_voxel_light(above + Vector3i.UP))

	# A client with light computes its own, edits included
	client.light_enabled = true
	await _settle(client)
	server_vt.set_voxel(above, lamp)
	for i in 120:
		await process_frame
		if vt.get_voxel(above) == lamp:
			break
	await _settle(client)
	await _settle(server)
	for offset: Vector3i in [Vector3i.UP, Vector3i.LEFT, Vector3i(3, 1, 2), Vector3i(0, -2, 0)]:
		_check(vt.get_voxel_light(above + offset) == server_vt.get_voxel_light(above + offset),
				"client light at %s: %s, server: %s" % [
					offset, vt.get_voxel_light(above + offset), server_vt.get_voxel_light(above + offset)])
		_check(vt.get_voxel_light_color(above + offset) == server_vt.get_voxel_light_color(above + offset),
				"client light color at %s: %s, server: %s" % [
					offset, vt.get_voxel_light_color(above + offset), server_vt.get_voxel_light_color(above + offset)])
	var side := vt.get_voxel_light_color(above + Vector3i.UP) * 15
	_check(side.is_equal_approx(Color(13, 0, 0, 15) if colored else Color(13, 13, 13, 15)), "client light color: %s" % side)
	server_root.queue_free()
	client_root.queue_free()
	await process_frame
	client_peer.close()
	server_peer.close()


## A room below the ground is hidden from a camera above it, but must keep casting shadows
func _test_culled_shadows() -> void:
	var terrain := _make_terrain(_make_library(14))
	terrain.occlusion_culling_enabled = true
	if not ("occlusion_culling_keep_shadows" in terrain):
		_check(false, "no occlusion_culling_keep_shadows")
		terrain.free()
		return
	root.add_child(terrain)
	var camera := Camera3D.new()
	root.add_child(camera)
	camera.position = Vector3(8, 6, 8)
	camera.current = true
	camera.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	await _settle(terrain)
	vt.value = AIR
	vt.do_box(Vector3i(4, -28, 4), Vector3i(10, -24, 10))
	await _settle(terrain)
	for i in 60:
		await process_frame
	var s := terrain.get_statistics()
	_check(s.occlusion_culled_blocks > 0, "the room is culled")
	_check(s.occlusion_culled_shadow_blocks == s.occlusion_culled_blocks, "culled blocks cast shadows: %s" % s)
	terrain.occlusion_culling_keep_shadows = false
	await process_frame
	s = terrain.get_statistics()
	_check(s.occlusion_culled_blocks > 0 and s.occlusion_culled_shadow_blocks == 0, "without keep_shadows: %s" % s)
	terrain.occlusion_culling_keep_shadows = true
	terrain.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	await process_frame
	s = terrain.get_statistics()
	_check(s.occlusion_culled_shadow_blocks == 0, "without cast_shadow: %s" % s)
	terrain.queue_free()
	camera.queue_free()
	await process_frame
