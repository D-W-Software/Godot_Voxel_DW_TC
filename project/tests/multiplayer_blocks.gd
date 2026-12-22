extends SceneTree
## Multiplayer replication test (fork addition, see FORK.md), with two peers in one process: an edit done between the
## moment blocks are queued for a client and the moment they are sent must reach the client, and queued blocks the
## client no longer needs are not sent. Viewers removed since the terrain last processed are skipped. Exits with 1 if
## anything is wrong. Needs Godot 4.5 or newer (Logger).
##   godot --headless --path project -s res://tests/multiplayer_blocks.gd

const AIR := 0
const STONE := 1
const PORT := 29572
const TIMEOUT_FRAMES := 1500
# Edited voxels, over several blocks, below and above the ground
const EDIT_BEGIN := Vector3i(-3, -3, -3)
const EDIT_END := Vector3i(18, 2, 2)

var _failed := false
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


func _get_peers_at(pos: Vector3i) -> Array:
	var peers := Array(_server.get_viewer_network_peer_ids_in_area(pos, Vector3i.ONE))
	peers.sort()
	return peers
