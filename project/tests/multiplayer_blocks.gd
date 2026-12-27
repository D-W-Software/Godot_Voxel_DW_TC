extends SceneTree
## Multiplayer replication test (fork addition, see FORK.md), with two peers in one process: an edit done between the
## moment blocks are queued for a client and the moment they are sent must reach the client, and queued blocks the
## client no longer needs are not sent. Viewers removed since the terrain last processed are skipped. Clients discard the
## edited blocks they unload, even with a stream. Exits with 1 if anything is wrong. Needs Godot 4.5 or newer (Logger).
##   godot --headless --path project -s res://tests/multiplayer_blocks.gd

const AIR := 0
const STONE := 1
const PORT := 29572
const TIMEOUT_FRAMES := 1500
const DATABASE_PATH := "user://multiplayer_blocks_test.sqlite"
# Edited voxels, over several blocks, below and above the ground
const EDIT_BEGIN := Vector3i(-3, -3, -3)
const EDIT_END := Vector3i(18, 2, 2)

var _failed := false
# A script error stops the function it happens in, but not its caller
var _finished_tests := 0
var _server_root: Node
var _client_root: Node
var _server: VoxelTerrain
var _client: VoxelTerrain
var _client_id := 0


class FlatStone extends VoxelGeneratorScript:
	# While true, no block finishes generating
	var paused := false

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		while paused:
			OS.delay_msec(1)
		if origin.y < 0:
			out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)


## Child of the terrain placed before the synchronizer, so it processes between the two: once, in the frame where the
## terrain queues blocks for the client.
class EditBeforeSend extends Node:
	var client_id := 0
	var done := false

	func _process(_delta: float) -> void:
		var terrain: VoxelTerrain = get_parent()
		if done or not terrain.get_viewer_network_peer_ids_in_area(EDIT_BEGIN, Vector3i.ONE).has(client_id):
			return
		done = true
		var vt := terrain.get_voxel_tool()
		vt.channel = VoxelBuffer.CHANNEL_TYPE
		vt.value = AIR
		vt.do_box(EDIT_BEGIN, Vector3i(EDIT_END.x, -1, EDIT_END.z))
		vt.value = STONE
		vt.do_box(Vector3i(EDIT_BEGIN.x, 0, EDIT_BEGIN.z), EDIT_END)


class ErrorCounter extends Logger:
	var count := 0

	func _log_error(
			_function: String, _file: String, _line: int, _code: String, _rationale: String, _editor_notify: bool,
			_error_type: int, _script_backtraces: Array[ScriptBacktrace]
	) -> void:
		count += 1


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	Engine.max_fps = 60
	await _test_edit_before_send()
	await _test_drop_unneeded_blocks()
	await _test_removed_viewer()
	await _test_client_does_not_save_unloaded_blocks(PORT + 3, false)
	await _test_client_does_not_save_unloaded_blocks(PORT + 4, true)
	await _test_server_saves_after_closing(PORT + 5, false)
	await _test_server_saves_after_closing(PORT + 6, true)
	await _test_client_changes_role(PORT + 7)
	# Hosts on the next port
	await _test_client_becomes_owner(PORT + 8, _host.bind(PORT + 9))
	await _test_client_becomes_owner(PORT + 10, func() -> void: _client.get_node("Synchronizer").free())
	await _test_reload_after_losing_connection(PORT + 11)
	await _test_failed_saves_after_changing_role(PORT + 12)
	_check(_finished_tests == 12, "a test stopped before its end")
	print("Multiplayer blocks test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _wait_until(condition: Callable, what: String) -> void:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return
		await process_frame
	_check(false, "timed out: " + what)


func _make_viewer() -> VoxelViewer:
	var viewer := VoxelViewer.new()
	viewer.view_distance = 32
	return viewer


func _make_terrain(generator: VoxelGenerator) -> VoxelTerrain:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var terrain := VoxelTerrain.new()
	terrain.name = "Terrain"
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 32
	terrain.generate_collisions = false
	return terrain


func _add_synchronizer(terrain: VoxelTerrain) -> void:
	var synchronizer := VoxelTerrainMultiplayerSynchronizer.new()
	synchronizer.name = "Synchronizer"
	terrain.add_child(synchronizer)


## Connects two peers. Each has a terrain with a local viewer at the origin.
func _start(generator: VoxelGenerator, port: int, before_synchronizer: Node = null) -> void:
	_server_root = Node.new()
	_server_root.name = "ServerRoot"
	_client_root = Node.new()
	_client_root.name = "ClientRoot"
	root.add_child(_server_root)
	root.add_child(_client_root)
	set_multiplayer(MultiplayerAPI.create_default_interface(), _server_root.get_path())
	set_multiplayer(MultiplayerAPI.create_default_interface(), _client_root.get_path())
	var server_peer := ENetMultiplayerPeer.new()
	var client_peer := ENetMultiplayerPeer.new()
	server_peer.set_bind_ip("127.0.0.1")
	_check(server_peer.create_server(port) == OK, "create server")
	_check(client_peer.create_client("127.0.0.1", port) == OK, "create client")
	_server_root.multiplayer.multiplayer_peer = server_peer
	_client_root.multiplayer.multiplayer_peer = client_peer
	_client_id = _client_root.multiplayer.get_unique_id()
	await _wait_until(func() -> bool: return _server_root.multiplayer.get_peers().has(_client_id), "connection")

	_server = _make_terrain(generator)
	_client = _make_terrain(null)
	_client.automatic_loading_enabled = false
	if before_synchronizer != null:
		_server.add_child(before_synchronizer)
	for terrain: VoxelTerrain in [_server, _client]:
		_add_synchronizer(terrain)
		terrain.add_child(_make_viewer())
	_server_root.add_child(_server)
	_client_root.add_child(_client)
	# Let the terrains find their viewers
	for i in 2:
		await process_frame


func _stop() -> void:
	var server_peer := _server_root.multiplayer.multiplayer_peer
	var client_peer := _client_root.multiplayer.multiplayer_peer
	# Closed in the same frame, so no peer receives messages for nodes that are gone
	_server_root.free()
	_client_root.free()
	client_peer.close()
	if server_peer != null:
		server_peer.close()
	await process_frame


## The viewer of the client on the server
func _make_remote_viewer() -> VoxelViewer:
	var viewer := _make_viewer()
	viewer.requires_data_block_notifications = true
	viewer.set_network_peer_id(_client_id)
	return viewer


func _is_loaded(terrain: VoxelTerrain) -> bool:
	var area := AABB(EDIT_BEGIN, EDIT_END - EDIT_BEGIN + Vector3i.ONE)
	return terrain.get_voxel_tool().is_area_editable(area)


func _count_differences() -> int:
	var server_vt := _server.get_voxel_tool()
	var client_vt := _client.get_voxel_tool()
	server_vt.channel = VoxelBuffer.CHANNEL_TYPE
	client_vt.channel = VoxelBuffer.CHANNEL_TYPE
	var count := 0
	for z in range(EDIT_BEGIN.z - 1, EDIT_END.z + 2):
		for y in range(EDIT_BEGIN.y - 1, EDIT_END.y + 2):
			for x in range(EDIT_BEGIN.x - 1, EDIT_END.x + 2):
				var pos := Vector3i(x, y, z)
				if server_vt.get_voxel(pos) != client_vt.get_voxel(pos):
					count += 1
	return count


func _test_edit_before_send() -> void:
	var edit := EditBeforeSend.new()
	await _start(FlatStone.new(), PORT, edit)
	edit.client_id = _client_id
	await _wait_until(func() -> bool: return _is_loaded(_server), "server terrain")
	_check(not _is_loaded(_client), "the client has no blocks before it has a viewer on the server")

	_server.add_child(_make_remote_viewer())
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain")
	for i in 30:
		await process_frame
	_check(edit.done, "the edit was done")
	var server_vt := _server.get_voxel_tool()
	server_vt.channel = VoxelBuffer.CHANNEL_TYPE
	_check(server_vt.get_voxel(EDIT_BEGIN) == AIR and server_vt.get_voxel(EDIT_END) == STONE, "the server is edited")
	var differences := _count_differences()
	_check(differences == 0, "%d voxels differ after an edit between queueing and sending" % differences)
	await _stop()
	_finished_tests += 1


func _test_drop_unneeded_blocks() -> void:
	var generator := FlatStone.new()
	generator.paused = true
	await _start(generator, PORT + 1)
	var remote_viewer := _make_remote_viewer()
	_server.add_child(remote_viewer)
	var is_client_near := func() -> bool:
		return _server.get_viewer_network_peer_ids_in_area(EDIT_BEGIN, Vector3i.ONE).has(_client_id)
	await _wait_until(is_client_near, "client viewer on the server")

	# The client leaves while the blocks it asked for are loading. The server's own viewer still needs them.
	remote_viewer.position = Vector3(1000, 0, 0)
	await _wait_until(func() -> bool: return not is_client_near.call(), "client viewer moving away")
	generator.paused = false
	await _wait_until(func() -> bool: return _is_loaded(_server), "server terrain")
	for i in 30:
		await process_frame
	_check(not _client.has_data_block(Vector3i.ZERO), "blocks the client no longer needs are not sent")

	# They are sent when it comes back
	remote_viewer.position = Vector3.ZERO
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain after coming back")
	var differences := _count_differences()
	_check(differences == 0, "%d voxels differ after coming back" % differences)
	await _stop()
	_finished_tests += 1


## A removed viewer stays paired with the terrain until the terrain processes again. Areas sent and queried before that
## must skip it.
func _test_removed_viewer() -> void:
	await _start(FlatStone.new(), PORT + 2)
	var remote_viewer := _make_remote_viewer()
	_server.add_child(remote_viewer)
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain")
	var peers := _get_peers_at(EDIT_BEGIN)
	# Both local viewers are in this process, so the server terrain sees them both
	_check(peers == [-1, -1, _client_id], "all viewers are found, got %s" % [peers])

	var result := { "done": false }
	var edit := func() -> void:
		var vt := _server.get_voxel_tool()
		vt.channel = VoxelBuffer.CHANNEL_TYPE
		vt.value = AIR
		vt.do_box(EDIT_BEGIN, Vector3i(EDIT_END.x, -1, EDIT_END.z))
		result.peers = _get_peers_at(EDIT_BEGIN)
		result.done = true
	# The viewer unregisters in a deferred call, so this one runs right after it. As this function resumes from
	# `process_frame`, both run before the terrain processes.
	remote_viewer.free()
	edit.call_deferred()
	await _wait_until(func() -> bool: return result.done, "edit after removing the viewer")
	_check(result.get("peers") == [-1, -1], "only the remaining viewers are found, got %s" % [result.get("peers")])
	for i in 30:
		await process_frame
	var server_vt := _server.get_voxel_tool()
	var client_vt := _client.get_voxel_tool()
	server_vt.channel = VoxelBuffer.CHANNEL_TYPE
	client_vt.channel = VoxelBuffer.CHANNEL_TYPE
	_check(server_vt.get_voxel(EDIT_BEGIN) == AIR, "the server is edited after removing the viewer")
	_check(client_vt.get_voxel(EDIT_BEGIN) == STONE, "the edit is not sent to a client without a viewer")

	var error_counter := ErrorCounter.new()
	OS.add_logger(error_counter)
	var far_peers := _get_peers_at(Vector3i(5000, 0, 0))
	OS.remove_logger(error_counter)
	_check(far_peers.is_empty(), "no peers where there is no viewer")
	_check(error_counter.count == 0, "no error is printed where there is no viewer")
	await _stop()
	_finished_tests += 1


func _get_peers_at(pos: Vector3i) -> Array:
	var peers := Array(_server.get_viewer_network_peer_ids_in_area(pos, Vector3i.ONE))
	peers.sort()
	return peers


## The server owns the blocks: a client only saves them when asked to, also after it lost its connection.
func _test_client_does_not_save_unloaded_blocks(port: int, lose_connection: bool) -> void:
	await _start(FlatStone.new(), port)
	var stream := VoxelStreamMemory.new()
	_client.stream = stream
	_server.add_child(_make_remote_viewer())
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain")

	var unloaded_block := Vector3i.ZERO
	var saved_block := Vector3i(-1, 0, 0)
	_edit_block(_client, unloaded_block)
	_edit_block(_client, saved_block)
	_client.save_block(saved_block)
	await _wait_until(func() -> bool: return _is_saved(stream, saved_block), "block saved on request")

	if lose_connection:
		await _lose_connection()

	await _unload_all()
	# Unloaded edits are not included
	await _save_and_wait(_client)
	_check(not _is_saved(stream, unloaded_block), "the client does not save blocks it unloads")
	await _stop()
	_finished_tests += 1


## A closed or missing peer has no ID, but the terrain was a server.
func _test_server_saves_after_closing(port: int, set_to_null: bool) -> void:
	await _start(FlatStone.new(), port)
	var stream := VoxelStreamMemory.new()
	_server.stream = stream
	await _wait_until(func() -> bool: return _is_loaded(_server), "server terrain")
	_edit_block(_server, Vector3i.ZERO)
	_server_root.multiplayer.multiplayer_peer.close()
	if set_to_null:
		_server_root.multiplayer.multiplayer_peer = null
	await _unload_all()
	await _wait_until(func() -> bool: return _is_saved(stream, Vector3i.ZERO), "saving after the server closed")
	await _stop()
	_finished_tests += 1


## A client goes offline, then becomes a client again, with the same blocks loaded.
func _test_client_changes_role(port: int) -> void:
	await _start(FlatStone.new(), port)
	var stream := VoxelStreamMemory.new()
	_client.stream = stream
	_server.add_child(_make_remote_viewer())
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain")

	var client_block := Vector3i.ZERO
	var offline_block := Vector3i(-1, 0, 0)
	_edit_block(_client, client_block)
	_client_root.multiplayer.multiplayer_peer.close()
	_client_root.multiplayer.multiplayer_peer = OfflineMultiplayerPeer.new()
	for i in 2:
		await process_frame
	_edit_block(_client, offline_block)

	var client_peer := ENetMultiplayerPeer.new()
	_check(client_peer.create_client("127.0.0.1", port) == OK, "create client again")
	_client_root.multiplayer.multiplayer_peer = client_peer
	await _wait_until(func() -> bool: return _is_saved(stream, offline_block), "saving when becoming a client")
	_check(_client.has_data_block(offline_block), "the block edited offline is still loaded")

	await _unload_all()
	await _save_and_wait(_client)
	_check(not _is_saved(stream, client_block), "edits made as client are not saved after going offline")
	await _stop()
	_finished_tests += 1


## A client hosts or loses its synchronizer, with the same blocks loaded: only its next edits are saved.
func _test_client_becomes_owner(port: int, change_role: Callable) -> void:
	await _start(FlatStone.new(), port)
	var stream := VoxelStreamMemory.new()
	_client.stream = stream
	_server.add_child(_make_remote_viewer())
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain")

	var client_block := Vector3i.ZERO
	var owner_block := Vector3i(-1, 0, 0)
	_edit_block(_client, client_block)
	change_role.call()
	for i in 2:
		await process_frame
	_check(_client.has_data_block(owner_block), "blocks stay loaded when the role changes")
	_edit_block(_client, owner_block)

	await _unload_all()
	await _save_and_wait(_client)
	_check(_is_saved(stream, owner_block), "edits are saved after the client became an owner")
	_check(not _is_saved(stream, client_block), "edits made as client are not saved after it became an owner")
	await _stop()
	_finished_tests += 1


func _host(port: int) -> void:
	_client_root.multiplayer.multiplayer_peer.close()
	var peer := ENetMultiplayerPeer.new()
	peer.set_bind_ip("127.0.0.1")
	_check(peer.create_server(port) == OK, "client becoming a server")
	_client_root.multiplayer.multiplayer_peer = peer


## Reloading drops the blocks of the server, so the terrain is no longer a client.
func _test_reload_after_losing_connection(port: int) -> void:
	await _start(FlatStone.new(), port)
	var old_stream := VoxelStreamMemory.new()
	_client.stream = old_stream
	for i in 2:
		await process_frame
	_add_block(_client, Vector3i.ZERO)
	_edit_block(_client, Vector3i.ZERO)
	await _lose_connection()
	for new_stream: VoxelStreamMemory in [old_stream, VoxelStreamMemory.new()]:
		_check(_client.has_data_block(Vector3i.ZERO), "block loaded before reloading")
		_client.stream = null
		_client.stream = new_stream
		_check(not _client.has_data_block(Vector3i.ZERO), "blocks are dropped when reloading")
		# Let the terrain find its viewers again
		for i in 2:
			await process_frame
		_add_block(_client, Vector3i.ZERO)

	_edit_block(_client, Vector3i.ZERO)
	await _unload_all()
	await _save_and_wait(_client)
	_check(_is_saved(_client.stream, Vector3i.ZERO), "edits are saved after reloading")
	_check(not _is_saved(old_stream, Vector3i.ZERO), "edits from before reloading are not saved")
	await _stop()
	_finished_tests += 1


## What was requested to be saved is tried again in any role, but edits discarded by a change of role stay discarded.
## Prints errors about blocks that could not be saved.
func _test_failed_saves_after_changing_role(port: int) -> void:
	# It can still be open for a moment after a previous run
	var is_database_removed := func() -> bool:
		return not FileAccess.file_exists(DATABASE_PATH) or DirAccess.remove_absolute(DATABASE_PATH) == OK
	await _wait_until(is_database_removed, "removing the previous database")
	await _start(FlatStone.new(), port)
	# Every save fails while there is no database to write to
	var stream := VoxelStreamSQLite.new()
	_client.stream = stream
	_server.add_child(_make_remote_viewer())
	await _wait_until(func() -> bool: return _is_loaded(_client), "client terrain")

	var requested := Vector3i(1, 1, 1)
	var discarded := Vector3i(2, 1, 1)
	var offline := Vector3i(3, 1, 1)
	var vt := _client.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	vt.set_voxel(requested, STONE)
	await _save_and_wait(_client, true)
	vt.set_voxel(discarded, STONE)

	_client_root.multiplayer.multiplayer_peer.close()
	_client_root.multiplayer.multiplayer_peer = OfflineMultiplayerPeer.new()
	for i in 2:
		await process_frame
	stream.database_path = DATABASE_PATH
	await _save_and_wait(_client)
	_check(_get_saved_voxel(stream, requested) == STONE, "a failed save of a client is tried again offline")
	_check(_get_saved_voxel(stream, discarded) == AIR, "trying again does not save discarded edits")

	stream.database_path = ""
	vt.set_voxel(offline, STONE)
	await _save_and_wait(_client, true)
	var client_peer := ENetMultiplayerPeer.new()
	_check(client_peer.create_client("127.0.0.1", port) == OK, "create client again")
	_client_root.multiplayer.multiplayer_peer = client_peer
	var is_connected := func() -> bool:
		return client_peer.get_connection_status() == MultiplayerPeer.CONNECTION_CONNECTED
	await _wait_until(is_connected, "client connecting again")
	for i in 2:
		await process_frame
	var client_edit := Vector3i(4, 1, 1)
	vt.set_voxel(client_edit, STONE)
	await _unload_all()
	stream.database_path = DATABASE_PATH
	await _save_and_wait(_client)
	_check(_get_saved_voxel(stream, offline) == STONE, "a failed save from offline is tried again by the client")
	_check(_get_saved_voxel(stream, client_edit) == AIR, "trying again does not save edits a client unloaded")
	await _stop()
	_finished_tests += 1


func _add_block(terrain: VoxelTerrain, block: Vector3i) -> void:
	var buffer := VoxelBuffer.new()
	var size := terrain.get_data_block_size()
	buffer.create(size, size, size)
	_check(terrain.try_set_block_data(block, buffer), "adding a block")


func _lose_connection() -> void:
	var client_peer := _client_root.multiplayer.multiplayer_peer
	_server_root.multiplayer.multiplayer_peer.close()
	var is_disconnected := func() -> bool:
		return client_peer.get_connection_status() == MultiplayerPeer.CONNECTION_DISCONNECTED
	await _wait_until(is_disconnected, "client losing its connection")


func _edit_block(terrain: VoxelTerrain, block: Vector3i) -> void:
	var vt := terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	vt.set_voxel(terrain.data_block_to_voxel(block), STONE)


func _unload_all() -> void:
	# Each viewer applies to both terrains
	for viewer: VoxelViewer in root.find_children("*", "VoxelViewer", true, false):
		viewer.position = Vector3(1000, 0, 0)
	var is_unloaded := func() -> bool:
		return not _client.has_data_block(Vector3i.ZERO) and not _server.has_data_block(Vector3i.ZERO)
	await _wait_until(is_unloaded, "unloading")


## Also waits for saves requested earlier, which the tracker does not include.
func _save_and_wait(terrain: VoxelTerrain, expect_failure := false) -> void:
	var tracker := terrain.save_modified_blocks()
	await _wait_until(func() -> bool: return tracker.is_complete(), "saving")
	await _wait_until(func() -> bool: return VoxelEngine.get_stats().tasks.streaming == 0, "streaming tasks")
	if expect_failure:
		_check(tracker.has_failed(), "the save fails")
	else:
		_check(not tracker.has_failed(), "discarded edits do not count as failed saves")


## In the block at the origin
func _get_saved_voxel(stream: VoxelStream, voxel: Vector3i) -> int:
	var buffer := VoxelBuffer.new()
	buffer.create(16, 16, 16)
	_check(stream.load_voxel_block(buffer, Vector3i.ZERO, 0) == VoxelStream.RESULT_BLOCK_FOUND, "the block is saved")
	return buffer.get_voxel(voxel.x, voxel.y, voxel.z, VoxelBuffer.CHANNEL_TYPE)


func _is_saved(stream: VoxelStream, block: Vector3i) -> bool:
	var buffer := VoxelBuffer.new()
	var size := _client.get_data_block_size()
	buffer.create(size, size, size)
	return stream.load_voxel_block(buffer, block, 0) == VoxelStream.RESULT_BLOCK_FOUND
