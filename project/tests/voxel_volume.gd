extends SceneTree
## Tests VoxelVolume and VoxelToolVolume from a script (fork addition, see FORK.md): settings, signals, edits in signal
## handlers, freeing volumes at any time, functions that volumes don't support, raycasts, and other nodes that use
## volumes. Exits with 1 if anything is wrong. It prints some errors on purpose.
##   godot --headless --path project -s res://tests/voxel_volume.gd

const TOO_LARGE := "The edit would make the volume larger than its maximum size"
const SMOOTH := "VoxelVolume does not support smooth voxels"


class ErrorLogger extends Logger:
	var _mutex := Mutex.new()
	var _messages: Array[String] = []

	func _log_error(_function: String, _file: String, _line: int, code: String, rationale: String, _editor: bool,
			type: int, _backtraces: Array[ScriptBacktrace]) -> void:
		_mutex.lock()
		_messages.append(("WARNING: " if type == ERROR_TYPE_WARNING else "") + code + " " + rationale)
		_mutex.unlock()

	func take_messages() -> Array[String]:
		_mutex.lock()
		var messages := _messages
		_messages = []
		_mutex.unlock()
		return messages


## Notes the signals of a volume
class Listener:
	var events: Array = []

	func listen(volume: VoxelVolume) -> void:
		volume.changed.connect(func(box: AABB) -> void: events.append(box))
		volume.emptied.connect(func() -> void: events.append("emptied"))

	func take() -> Array:
		var result := events
		events = []
		return result


var _failed := false
var _errors := ErrorLogger.new()


func _initialize() -> void:
	OS.add_logger(_errors)
	_run.call_deferred()


func _run() -> void:
	_test_settings()
	_test_format_change()
	_test_unsupported()
	await _test_signals(false)
	await _test_signals(true)
	await _test_edits_in_handlers()
	await _test_freeing()
	await _test_raycast()
	await _test_other_nodes()
	_check_errors([], "at the end")
	if _failed:
		print("Voxel volume test FAILED")
	else:
		print("Voxel volume test passed")
	quit(1 if _failed else 0)


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", what)


## All errors and warnings since the last call, by a part of their text
func _check_errors(expected: Array[String], what: String) -> void:
	var messages := _errors.take_messages()
	var same := messages.size() == expected.size()
	for i in mini(messages.size(), expected.size()):
		same = same and messages[i].contains(expected[i])
	_check(same, "expected the errors %s but got %s: %s" % [expected, messages, what])


func _check_events(listener: Listener, expected: Array, what: String) -> void:
	var events := listener.take()
	_check(events == expected, "expected the signals %s but got %s: %s" % [expected, events, what])


func _make_mesher() -> VoxelMesherBlocky:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


func _test_settings() -> void:
	var volume := VoxelVolume.new()
	_check(volume.max_size == 256 and volume.chunk_size == 16, "wrong defaults")
	_check(volume.is_empty() and volume.get_voxel_count() == 0 and volume.get_used_box() == AABB(), "not empty at first")
	_check(volume.get_voxel_tool() is VoxelToolVolume, "wrong tool")

	var usages := {}
	for property: Dictionary in volume.get_property_list():
		usages[property.name] = property.usage
	for name: String in ["stream", "generator"]:
		_check(usages.get(name, 0) & (PROPERTY_USAGE_EDITOR | PROPERTY_USAGE_STORAGE) == 0, "%s is not hidden" % name)
	for name: String in ["mesher", "format", "max_size", "chunk_size"]:
		_check(usages.get(name, 0) & PROPERTY_USAGE_DEFAULT == PROPERTY_USAGE_DEFAULT, "%s is hidden" % name)
	_check_errors([], "properties")

	volume.stream = VoxelStreamMemory.new()
	_check(volume.stream == null, "has a stream")
	_check_errors(["VoxelVolume can't have a stream"], "stream")
	volume.generator = VoxelGeneratorFlat.new()
	_check(volume.generator == null, "has a generator")
	_check_errors(["VoxelVolume can't have a generator"], "generator")
	volume.stream = null
	volume.generator = null
	_check_errors([], "no stream and no generator")

	for size: int in [-8, 0, 1, 12, 32]:
		volume.chunk_size = size
		_check(volume.chunk_size == 16, "took chunk size %d" % size)
		_check_errors(["The chunk size must be 8 or 16"], "chunk size")
	volume.chunk_size = 8
	_check(volume.chunk_size == 8, "did not take chunk size 8")
	for size: int in [-1, 0, 1025]:
		volume.max_size = size
		_check(volume.max_size == 256, "took maximum size %d" % size)
		_check_errors(["The maximum size must be between 1 and 1024"], "maximum size")
	volume.max_size = 10
	var tool := volume.get_voxel_tool()
	tool.set_voxel(Vector3i(-2, 0, 0), 1)
	tool.set_voxel(Vector3i(7, 0, 0), 1)
	tool.set_voxel(Vector3i(8, 0, 0), 1)
	_check_errors([TOO_LARGE], "voxel beyond the maximum size")
	volume.max_size = 9
	_check_errors(["The volume is already larger than this maximum size"], "maximum size below the used size")
	_check(volume.get_used_box() == AABB(Vector3(-2, 0, 0), Vector3(10, 1, 1)), "wrong used box")
	_check(volume.get_voxel_count() == 2 and volume.max_size == 10, "changed by refused values")

	# The voxels are not part of scenes, but the settings are
	var scene := PackedScene.new()
	scene.pack(volume)
	var copy: VoxelVolume = scene.instantiate()
	_check(copy.max_size == 10 and copy.chunk_size == 8 and copy.is_empty(), "wrong copy from a scene")
	copy.free()

	# Starts with the channel that the mesher uses
	_check(tool.channel == VoxelBuffer.CHANNEL_TYPE, "wrong channel without a mesher")
	volume.mesher = VoxelMesherCubes.new()
	_check(volume.get_voxel_tool().channel == VoxelBuffer.CHANNEL_COLOR, "wrong channel with colored cubes")
	volume.mesher = _make_mesher()
	_check(volume.get_voxel_tool().channel == VoxelBuffer.CHANNEL_TYPE, "wrong channel with models")
	volume.free()
	_check_errors([], "settings")


func _test_format_change() -> void:
	var volume := VoxelVolume.new()
	var format := VoxelFormat.new()
	format.set_channel_depth(VoxelBuffer.CHANNEL_TYPE, VoxelBuffer.DEPTH_8_BIT)
	volume.format = format
	_check_errors([], "format of an empty volume")
	volume.get_voxel_tool().set_voxel(Vector3i.ZERO, 1)
	volume.format = VoxelFormat.new()
	_check(volume.is_empty(), "has voxels after the format changed")
	_check_errors(["WARNING: Changing the format of a VoxelVolume removes its voxels"], "format change")
	volume.free()


## Functions that make no sense give one clear error and change nothing
func _test_unsupported() -> void:
	var volume := VoxelVolume.new()
	var tool := volume.get_voxel_tool()
	var origin := Vector3i.ZERO
	tool.value = 1
	tool.do_box(Vector3i(-3, -3, -3), Vector3i(3, 3, 3))
	var before := VoxelBuffer.new()
	before.create(20, 20, 20)
	tool.copy(Vector3i(-10, -10, -10), before, 0xff, true)
	_check_errors([], "before unsupported functions")

	var stamp := VoxelBuffer.new()
	stamp.create(4, 4, 4)
	stamp.fill_f(-1.0, VoxelBuffer.CHANNEL_SDF)
	var calls := {
		"set_voxel_f": func() -> void: tool.set_voxel_f(origin, -1.0),
		"get_voxel_f": func() -> void: tool.get_voxel_f(origin),
		"smooth_sphere": func() -> void: tool.smooth_sphere(Vector3.ZERO, 3.0, 2),
		"grow_sphere": func() -> void: tool.grow_sphere(Vector3.ZERO, 3.0, 1.0),
		"do_mesh": func() -> void: tool.do_mesh(VoxelMeshSDF.new(), Transform3D(), 0.0),
	}
	var sdf_calls := {
		"set_voxel": func() -> void: tool.set_voxel(origin, 5),
		"get_voxel": func() -> void: tool.get_voxel(origin),
		"do_point": func() -> void: tool.do_point(origin),
		"do_box": func() -> void: tool.do_box(origin, Vector3i(5, 5, 5)),
		"do_sphere": func() -> void: tool.do_sphere(Vector3.ZERO, 5.0),
		"do_path": func() -> void: tool.do_path([Vector3.ZERO, Vector3(5, 5, 5)], [1.0, 1.0]),
		"paste": func() -> void: tool.paste(origin, stamp, 0),
		"paste_masked": func() -> void: tool.paste_masked(origin, stamp, 0, VoxelBuffer.CHANNEL_TYPE, 1),
		"copy": func() -> void: tool.copy(origin, stamp, 0, false),
	}
	for channel: VoxelBuffer.ChannelId in [VoxelBuffer.CHANNEL_TYPE, VoxelBuffer.CHANNEL_SDF]:
		tool.channel = channel
		for what: String in calls:
			calls[what].call()
			_check_errors([SMOOTH], "%s with channel %d" % [what, channel])
	for what: String in sdf_calls:
		sdf_calls[what].call()
		_check_errors([SMOOTH], "%s with the SDF channel" % what)

	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.mode = VoxelTool.MODE_TEXTURE_PAINT
	tool.value = 2
	for what: String in ["do_point", "do_box", "do_sphere", "do_path"]:
		sdf_calls[what].call()
		_check_errors([SMOOTH], "%s with texture painting" % what)

	tool.mode = VoxelTool.MODE_ADD
	_check(tool.raycast(Vector3(0, 10, 0), Vector3.DOWN, 20.0) == null, "hit without a mesher")
	_check_errors(["Raycasts need the mesher of the volume"], "raycast without a mesher")

	var after := VoxelBuffer.new()
	after.create(20, 20, 20)
	tool.copy(Vector3i(-10, -10, -10), after, 0xff, true)
	for channel in VoxelBuffer.MAX_CHANNELS:
		_check(after.get_channel_as_byte_array(channel) == before.get_channel_as_byte_array(channel),
			"channel %d was changed by functions that are not supported" % channel)
	_check(volume.get_voxel_count() == 7 * 7 * 7, "wrong count after functions that are not supported")

	# The SDF channel of a buffer with everything is left out
	stamp.fill(3, VoxelBuffer.CHANNEL_TYPE)
	stamp.fill_f(-1.0, VoxelBuffer.CHANNEL_SDF)
	tool.paste(Vector3i(0, 0, 0), stamp, 0xff)
	_check(tool.get_voxel(Vector3i(1, 1, 1)) == 3, "did not paste")
	tool.copy(Vector3i(0, 0, 0), after, 0xff, false)
	_check(after.get_voxel_f(1, 1, 1, VoxelBuffer.CHANNEL_SDF) > 0.5, "pasted the SDF channel")
	volume.free()
	_check_errors([], "after unsupported functions")


func _test_signals(in_tree: bool) -> void:
	var where := " in the tree" if in_tree else " outside of the tree"
	var volume := VoxelVolume.new()
	if in_tree:
		root.add_child(volume)
	var listener := Listener.new()
	listener.listen(volume)
	var tool := volume.get_voxel_tool()
	await process_frame
	_check_events(listener, [], "no edit" + where)

	tool.set_voxel(Vector3i(1, 2, 3), 1)
	_check_events(listener, [], "before the next frame" + where)
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3(1, 2, 3), Vector3.ONE)], "one edit" + where)

	# One signal with the box around all edits
	tool.set_voxel(Vector3i(-5, 0, 0), 1)
	tool.value = 1
	tool.do_box(Vector3i(3, 3, 3), Vector3i(4, 4, 30))
	tool.set_voxel_metadata(Vector3i(0, -20, 0), "a")
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3(-5, -20, 0), Vector3(10, 25, 31))], "several edits" + where)

	# Nothing changes
	tool.set_voxel(Vector3i(100, 0, 0), 0)
	tool.set_voxel(Vector3i(1000, 0, 0), 1)
	tool.set_voxel_metadata(Vector3i(100, 0, 0), null)
	await process_frame
	await process_frame
	_check_events(listener, [], "edits that change nothing" + where)
	_check_errors([TOO_LARGE], "one refused edit" + where)

	# Without voxels, metadata can still be there
	tool.mode = VoxelTool.MODE_REMOVE
	tool.do_box(Vector3i(-1000, -1000, -1000), Vector3i(1000, 1000, 1000))
	_check(volume.is_empty() and volume.get_voxel_count() == 0, "not empty after erasing" + where)
	_check(volume.get_used_box() == AABB(Vector3(0, -20, 0), Vector3.ONE), "metadata is not in the used box" + where)
	_check(tool.get_voxel_metadata(Vector3i(0, -20, 0)) == "a", "metadata was lost" + where)
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3(-5, -20, 0), Vector3(10, 25, 31)), "emptied"], "erased everything" + where)
	volume.clear()
	_check(volume.get_used_box() == AABB(), "has a used box after clearing" + where)
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3(0, -20, 0), Vector3.ONE)], "cleared metadata" + where)
	volume.clear()
	await process_frame
	await process_frame
	_check_events(listener, [], "cleared an empty volume" + where)

	# Filled and emptied in the same frame, or emptied and filled again
	tool.set_voxel(Vector3i.ZERO, 1)
	tool.set_voxel(Vector3i.ZERO, 0)
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3.ZERO, Vector3.ONE), "emptied"], "filled and emptied" + where)
	tool.set_voxel(Vector3i.ZERO, 1)
	await process_frame
	await process_frame
	listener.take()
	volume.clear()
	tool.set_voxel(Vector3i.ONE, 1)
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3.ZERO, Vector3(2, 2, 2))], "emptied and filled again" + where)
	volume.clear()
	await process_frame
	await process_frame
	_check_events(listener, [AABB(Vector3.ONE, Vector3.ONE), "emptied"], "cleared voxels" + where)
	volume.free()
	_check_errors([], "signals" + where)


func _test_edits_in_handlers() -> void:
	var volume := VoxelVolume.new()
	var tool := volume.get_voxel_tool()
	var listener := Listener.new()
	listener.listen(volume)
	var frames: Array[int] = []
	# Each signal makes the next edit
	volume.changed.connect(func(box: AABB) -> void:
		frames.append(Engine.get_process_frames())
		if frames.size() < 4:
			tool.set_voxel(Vector3i(box.position) + Vector3i.RIGHT, 1))
	tool.set_voxel(Vector3i.ZERO, 1)
	for i in 8:
		await process_frame
	var expected: Array = []
	for x in 4:
		expected.append(AABB(Vector3(x, 0, 0), Vector3.ONE))
	_check_events(listener, expected, "edits in a handler")
	_check(frames.size() == 4 and frames[3] - frames[0] == 3, "not one signal per frame: %s" % [frames])
	volume.free()

	# `emptied` would be wrong when a handler of `changed` fills the volume again
	volume = VoxelVolume.new()
	tool = volume.get_voxel_tool()
	tool.set_voxel(Vector3i.ZERO, 1)
	for i in 2:
		await process_frame
	listener.listen(volume)
	var volume_2 := volume
	volume.changed.connect(func(_box: AABB) -> void:
		if volume_2.is_empty():
			tool.set_voxel(Vector3i.ONE, 1))
	volume.clear()
	for i in 4:
		await process_frame
	_check_events(listener, [AABB(Vector3.ZERO, Vector3.ONE), AABB(Vector3.ONE, Vector3.ONE)], "filled by a handler")
	volume.free()
	_check_errors([], "edits in handlers")


func _test_freeing() -> void:
	# With signals that were not emitted yet
	var volume := VoxelVolume.new()
	var listener := Listener.new()
	listener.listen(volume)
	var tool := volume.get_voxel_tool()
	tool.set_voxel(Vector3i.ZERO, 1)
	volume.free()
	for i in 3:
		await process_frame
	_check_events(listener, [], "freed volume")
	_check_errors([], "freed with pending signals")

	# The tool remains
	tool.set_voxel(Vector3i.ZERO, 1)
	_check(tool.get_voxel(Vector3i.ZERO) == 0, "a freed volume has voxels")
	_check_errors(["volume == nullptr", "volume == nullptr"], "tool of a freed volume")

	# In handlers, when `emptied` would come next
	for with_queue: bool in [true, false]:
		volume = VoxelVolume.new()
		# Godot doesn't let handlers free the object that emits, but they can free its parent
		var parent := Node3D.new()
		root.add_child(parent)
		parent.add_child(volume)
		listener.listen(volume)
		var volume_2 := volume
		volume.changed.connect(func(_box: AABB) -> void:
			if with_queue:
				parent.queue_free()
			else:
				parent.free())
		tool = volume.get_voxel_tool()
		tool.set_voxel(Vector3i.ZERO, 1)
		tool.set_voxel(Vector3i.ZERO, 0)
		for i in 3:
			await process_frame
		_check(not is_instance_valid(volume_2), "the volume was not freed in a handler")
		var expected: Array = [AABB(Vector3.ZERO, Vector3.ONE)]
		if with_queue:
			expected.append("emptied")
		_check_events(listener, expected, "freed in a handler")
		# Godot itself reports this for every object
		if with_queue:
			_check_errors([], "queued for freeing in a handler")
		else:
			_check_errors(["was freed or unreferenced while a signal is being emitted from it"],
				"freed in a handler")


func _test_raycast() -> void:
	var volume := VoxelVolume.new()
	volume.mesher = _make_mesher()
	var tool := volume.get_voxel_tool()
	tool.value = 1
	tool.do_box(Vector3i(-3, 0, -1), Vector3i(3, 0, 1))
	var basis := Basis(Vector3.UP, 0.7) * Basis(Vector3.RIGHT, 0.17)
	var transform := Transform3D(basis, Vector3(100.25, -20.5, 3.75))
	var parent := Node3D.new()
	parent.position = Vector3(0, 50, 0)

	for in_tree: bool in [false, true]:
		for local_position: Vector3i in [Vector3i(-3, 0, 1), Vector3i(2, 0, -1)]:
			volume.transform = transform
			var to_world := transform
			if in_tree:
				if volume.get_parent() == null:
					root.add_child(parent)
					parent.add_child(volume)
				to_world = parent.transform * transform
			var from := to_world * (Vector3(local_position) + Vector3(0.4, 6.0, 0.6))
			var direction := -to_world.basis.y
			var hit := tool.raycast(from, direction, 50.0)
			if hit == null:
				_check(false, "the ray did not hit")
				continue
			_check(hit.position == local_position and hit.previous_position == local_position + Vector3i.UP,
				"wrong voxels: %s, %s" % [hit.position, hit.previous_position])
			_check(absf(hit.distance - 5.0) < 0.01, "wrong distance: %f" % hit.distance)
			_check(tool.raycast(from, direction, 4.9) == null, "hit too far away")
			_check(tool.raycast(from, -direction, 50.0) == null, "hit in the wrong direction")
			_check(tool.raycast(from + to_world.basis.x * 20.0, direction, 50.0) == null, "hit beside the volume")
	_check_errors([], "raycasts")

	# The same voxel after it was removed
	tool.set_voxel(Vector3i(2, 0, -1), 0)
	var from_removed := volume.global_transform * Vector3(2.4, 6.0, -0.4)
	_check(tool.raycast(from_removed, -volume.global_transform.basis.y, 50.0) == null, "hit a removed voxel")
	parent.free()
	await process_frame
	_check_errors([], "raycasts of a volume that is freed")


## Nodes and classes that take any VoxelNode
func _test_other_nodes() -> void:
	var volume := VoxelVolume.new()
	volume.mesher = _make_mesher()
	volume.position = Vector3(10, 20, 30)
	root.add_child(volume)
	var tool := volume.get_voxel_tool()
	tool.value = 1
	tool.do_box(Vector3i(-3, 0, -3), Vector3i(3, 0, 3))

	var mover := VoxelBoxMover.new()
	var result := VoxelBoxMoveResult.new()
	var box := AABB(Vector3(-0.3, -0.9, -0.3), Vector3(0.6, 1.8, 0.6))
	var motion := mover.get_motion(Vector3(10.5, 22.5, 30.5), Vector3(0, -3, 0), box, volume)
	_check(absf(motion.y + 0.6) < 0.01, "wrong motion above the volume: %s" % motion)
	mover.move_box(Vector3(10.5, 22.5, 30.5), Vector3(0, -3, 0), box, volume, result)
	_check(result.is_on_ground() and result.get_ground_voxel() == Vector3i.ZERO, "the box is not on the volume")
	motion = mover.get_motion(Vector3(16.5, 22.5, 30.5), Vector3(0, -3, 0), box, volume)
	_check(motion == Vector3(0, -3, 0), "stopped beside the volume: %s" % motion)
	_check_errors([], "box mover")

	var pathfinder := VoxelPathfinder.new()
	pathfinder.set("terrain", volume)
	if pathfinder.has_method("set_terrain"):
		_check(pathfinder.call("get_terrain") == null, "the pathfinder took a volume")
	_check_errors(["VoxelPathfinder only supports VoxelTerrain"], "pathfinder")

	var instancer := VoxelInstancer.new()
	var library := VoxelInstanceLibrary.new()
	var item := VoxelInstanceLibraryMultiMeshItem.new()
	item.set_mesh(BoxMesh.new(), 0)
	library.add_item(1, item)
	instancer.library = library
	volume.add_child(instancer)
	for i in 3:
		tool.set_voxel(Vector3i(i, 1, 0), 1)
		await process_frame
	volume.remove_child(instancer)
	volume.add_child(instancer)
	await process_frame
	volume.free()
	await process_frame
	_check_errors([], "instancer below a volume")
