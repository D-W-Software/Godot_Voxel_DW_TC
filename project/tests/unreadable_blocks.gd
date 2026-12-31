extends SceneTree
## Test of blocks that a VoxelStreamScript can not read (fork addition, see FORK.md): they stay unloaded and can not be
## edited, the statistics tell how many there are, multiplayer clients get them once they are read, and streams that do
## not implement reading let the generator make them. Errors about unreadable blocks are expected, and a script error
## in `_load_voxel_block`. Exits with 1 if anything is wrong. Needs Godot 4.5 or newer (Logger).
##   godot --headless --path project -s res://tests/unreadable_blocks.gd

const AIR := 0
const STONE := 1
const GOLD := 2
const PORT := 29605
const TIME_LIMIT_MSEC := 60000
const BLOCK_SIZE := 16
const UNREADABLE_BLOCK := Vector3i(0, -1, 0)
const EDIT_POSITION := Vector3i(3, -5, 7)

enum FailureType { RETURN_ERROR, RETURN_INVALID_RESULT, SCRIPT_ERROR }

var _failed := false
# A script error stops the function it happens in, but not its caller
var _finished_tests := 0


class FlatStone extends VoxelGeneratorScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		if origin.y < 0:
			out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)


## Has a single block, full of gold, and fails to read it for some time
class UnreliableStream extends VoxelStreamScript:
	var failure_type := FailureType.RETURN_ERROR
	var _failing := true
	var _attempt_count := 0
	var _mutex := Mutex.new()

	func repair() -> void:
		_mutex.lock()
		_failing = false
		_mutex.unlock()

	func get_attempt_count() -> int:
		_mutex.lock()
		var count := _attempt_count
		_mutex.unlock()
		return count

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _load_voxel_block(out_buffer: VoxelBuffer, position_in_blocks: Vector3i, _lod: int) -> int:
		if position_in_blocks != UNREADABLE_BLOCK:
			return VoxelStream.RESULT_BLOCK_NOT_FOUND
		_mutex.lock()
		_attempt_count += 1
		var failing := _failing
		_mutex.unlock()
		if failing:
			match failure_type:
				FailureType.RETURN_ERROR:
					return VoxelStream.RESULT_ERROR
				FailureType.RETURN_INVALID_RESULT:
					return 99
				FailureType.SCRIPT_ERROR:
					var nothing: Array = []
					return nothing[_attempt_count]
		out_buffer.fill(GOLD, VoxelBuffer.CHANNEL_TYPE)
		return VoxelStream.RESULT_BLOCK_FOUND

	func _save_voxel_block(_buffer: VoxelBuffer, _position_in_blocks: Vector3i, _lod: int) -> void:
		pass


class StreamWithoutReading extends VoxelStreamScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	for failure_type: FailureType in FailureType.values():
		await _test_failure(failure_type)
	await _test_stream_without_reading()
	await _test_multiplayer()
	_check(_finished_tests == FailureType.size() + 2, "a test stopped before its end")
	print("Unreadable blocks test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _wait_until(condition: Callable, what: String) -> void:
	var end := Time.get_ticks_msec() + TIME_LIMIT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > end:
			_check(false, "timed out: " + what)
			return
		await process_frame


func _make_viewer() -> VoxelViewer:
	var viewer := VoxelViewer.new()
	viewer.view_distance = 32
	return viewer


func _make_terrain(stream: VoxelStream) -> VoxelTerrain:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var terrain := VoxelTerrain.new()
	terrain.name = "Terrain"
	terrain.mesher = mesher
	terrain.stream = stream
	terrain.max_view_distance = 32
	terrain.generate_collisions = false
	return terrain


func _get_tool(terrain: VoxelTerrain) -> VoxelTool:
	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	return vt


## Blocks around the one that can't be read, all in view
func _are_neighbors_loaded(terrain: VoxelTerrain) -> bool:
	for z in range(-1, 2):
		for y in range(-1, 2):
			for x in range(-1, 2):
				var bpos := UNREADABLE_BLOCK + Vector3i(x, y, z)
				if bpos != UNREADABLE_BLOCK and not terrain.has_data_block(bpos):
					return false
	return true


func _test_failure(failure_type: FailureType) -> void:
	var what: String = FailureType.keys()[failure_type]
	var stream := UnreliableStream.new()
	stream.failure_type = failure_type
	var terrain := _make_terrain(stream)
	terrain.generator = FlatStone.new()
	terrain.add_child(_make_viewer())
	root.add_child(terrain)
	await _wait_until(func() -> bool: return _are_neighbors_loaded(terrain), what + ": blocks around")
	await _wait_until(func() -> bool: return stream.get_attempt_count() >= 2, what + ": second attempt")
	_check(terrain.get_statistics().unreadable_blocks == 1, what + ": one block in the statistics")
	_check(not terrain.has_data_block(UNREADABLE_BLOCK), what + ": block is not loaded")
	var vt := _get_tool(terrain)
	_check(not vt.is_area_editable(AABB(EDIT_POSITION, Vector3.ONE)), what + ": block is not editable")
	vt.set_voxel(EDIT_POSITION, AIR)

	stream.repair()
	await _wait_until(func() -> bool: return terrain.has_data_block(UNREADABLE_BLOCK), what + ": block is read")
	_check(vt.get_voxel(EDIT_POSITION) == GOLD, what + ": block has its saved voxels")
	_check(terrain.get_statistics().unreadable_blocks == 0, what + ": no block in the statistics")
	vt.set_voxel(EDIT_POSITION, AIR)
	_check(vt.get_voxel(EDIT_POSITION) == AIR, what + ": block is editable")
	terrain.free()
	_finished_tests += 1


## Nothing can be lost there, and the generator is used as with an empty stream
func _test_stream_without_reading() -> void:
	var terrain := _make_terrain(StreamWithoutReading.new())
	terrain.generator = FlatStone.new()
	terrain.add_child(_make_viewer())
	root.add_child(terrain)
	await _wait_until(func() -> bool: return terrain.has_data_block(UNREADABLE_BLOCK), "stream without reading")
	_check(_get_tool(terrain).get_voxel(EDIT_POSITION) == STONE, "stream without reading: blocks are generated")
	_check(terrain.get_statistics().unreadable_blocks == 0, "stream without reading: blocks are not unreadable")
	terrain.free()
	_finished_tests += 1


## A server and a client in the same process
func _test_multiplayer() -> void:
	var server_root := Node.new()
	server_root.name = "ServerRoot"
	var client_root := Node.new()
	client_root.name = "ClientRoot"
	root.add_child(server_root)
	root.add_child(client_root)
	set_multiplayer(MultiplayerAPI.create_default_interface(), server_root.get_path())
	set_multiplayer(MultiplayerAPI.create_default_interface(), client_root.get_path())
	var server_peer := ENetMultiplayerPeer.new()
	var client_peer := ENetMultiplayerPeer.new()
	server_peer.set_bind_ip("127.0.0.1")
	_check(server_peer.create_server(PORT) == OK, "create server")
	_check(client_peer.create_client("127.0.0.1", PORT) == OK, "create client")
	server_root.multiplayer.multiplayer_peer = server_peer
	client_root.multiplayer.multiplayer_peer = client_peer
	var client_id := client_root.multiplayer.get_unique_id()
	await _wait_until(func() -> bool: return server_root.multiplayer.get_peers().has(client_id), "connection")

	var stream := UnreliableStream.new()
	var server := _make_terrain(stream)
	server.generator = FlatStone.new()
	var client := _make_terrain(null)
	client.automatic_loading_enabled = false
	for terrain: VoxelTerrain in [server, client]:
		var synchronizer := VoxelTerrainMultiplayerSynchronizer.new()
		synchronizer.name = "Synchronizer"
		terrain.add_child(synchronizer)
	client.add_child(_make_viewer())
	var remote_viewer := _make_viewer()
	remote_viewer.requires_data_block_notifications = true
	remote_viewer.set_network_peer_id(client_id)
	server.add_child(remote_viewer)
	server_root.add_child(server)
	client_root.add_child(client)

	await _wait_until(func() -> bool: return _are_neighbors_loaded(client), "client gets the other blocks")
	await _wait_until(func() -> bool: return stream.get_attempt_count() >= 2, "second attempt on the server")
	_check(not server.has_data_block(UNREADABLE_BLOCK), "block is not loaded on the server")
	_check(not client.has_data_block(UNREADABLE_BLOCK), "block is not sent to the client")
	stream.repair()
	await _wait_until(func() -> bool: return client.has_data_block(UNREADABLE_BLOCK), "client gets the block")
	_check(_get_tool(client).get_voxel(EDIT_POSITION) == GOLD, "client has the saved voxels")

	# Closed in the same frame, so no peer receives messages for nodes that are gone
	server_root.free()
	client_root.free()
	client_peer.close()
	server_peer.close()
	await process_frame
	_finished_tests += 1
