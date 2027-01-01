extends SceneTree
## Tests that VoxelVolume can be created, changed, moved and freed at any time, while its meshes are built (fork
## addition, see FORK.md): meshes are right afterwards, signals come, and no task and no object is left. Also tests that
## no meshes are built without a screen unless they are requested, and quitting while volumes are meshed.
## Exits with 1 if anything is wrong. Runs with and without `--headless`.
##   godot --headless --path project -s res://tests/volume_safety.gd [-- --only=<functions, see TESTS>]
##       [--seed=<number>] [--seconds=<time of the random test>]

const TESTS: Array[String] = ["screen", "tree", "random", "quitting"]
const TIMEOUT_MSEC := 30000
const TYPE := VoxelBuffer.CHANNEL_TYPE
const MAX_VOLUME_COUNT := 60
const ROUND_COUNT := 4

var _failed := false
var _finished_tests := 0
var _seed := 348
var _seconds := 20.0
var _random := RandomNumberGenerator.new()
var _has_screen := DisplayServer.get_name() != "headless"

# State of the random test
var _volumes: Array[VoxelVolume] = []
## Nodes that volumes are children of
var _parents: Array[Node3D] = []
## The last of the parents is in there, and has its own world
var _viewport: SubViewport
var _meshers: Array[VoxelMesher] = []
var _formats: Array[VoxelFormat] = []
## Arrays of a format and the bytes of a volume that had it
var _saved: Array[Array] = []
var _terrain: VoxelTerrain
## Nothing acts while the volumes are checked
var _is_quiet := false
var _counts := {}


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var only := PackedStringArray(TESTS)
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--only="):
			only = arg.trim_prefix("--only=").split(",")
		elif arg.begins_with("--seed="):
			_seed = arg.trim_prefix("--seed=").to_int()
		elif arg.begins_with("--seconds="):
			_seconds = arg.trim_prefix("--seconds=").to_float()
	print("Seed: %d, with a screen: %s" % [_seed, _has_screen])
	_random.seed = _seed
	# For `pick_random`
	seed(_seed)
	var viewer := VoxelViewer.new()
	root.add_child(viewer)
	for test_name in only:
		var begin := Time.get_ticks_msec()
		await call("_test_" + test_name)
		print("%s: %d ms" % [test_name, Time.get_ticks_msec() - begin])
	# A script error stops a function without failing the test
	_check(_finished_tests == only.size(), "only %d of %d tests came to their end" % [_finished_tests, only.size()])
	print("Volume safety test ", "FAILED" if _failed else "passed")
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


func _wait_frames(count: int) -> void:
	for i in count:
		await process_frame


func _is_engine_idle() -> bool:
	var stats := VoxelEngine.get_stats()
	if stats.thread_pools.general.tasks > 0:
		return false
	for count: int in stats.tasks.values():
		if count > 0:
			return false
	return true


func _make_mesher() -> VoxelMesherBlocky:
	var cube := VoxelBlockyModelCube.new()
	cube.set_material_override(0, StandardMaterial3D.new())
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), cube]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	return mesher


func _make_volume(mesher: VoxelMesher) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = mesher
	volume.build_meshes_when_headless = true
	return volume


func _do_sphere(volume: VoxelVolume, center: Vector3, radius: float, value := 1) -> void:
	var tool := volume.get_voxel_tool()
	tool.channel = TYPE
	tool.value = value
	tool.do_sphere(center, radius)


## Everything that is shown, by position of the chunk
func _get_meshes(volume: VoxelVolume) -> Dictionary:
	var meshes := {}
	var converted := volume.convert_to_nodes(0)
	for instance: MeshInstance3D in converted.get_children():
		var surfaces := []
		for surface in instance.mesh.get_surface_count():
			surfaces.append(instance.mesh.surface_get_arrays(surface))
			surfaces.append(instance.mesh.surface_get_material(surface))
		meshes[instance.position] = surfaces
	converted.free()
	return meshes


## Compares it with a volume that got the same voxels at once
func _check_meshes(volume: VoxelVolume, what: String) -> void:
	if not await _wait_for(volume.is_meshed, what):
		return
	var expected := _make_volume(volume.mesher)
	expected.chunk_size = volume.chunk_size
	expected.format = volume.format
	_check(expected.load_from_bytes(volume.save_to_bytes()) == OK, "could not copy the volume: " + what)
	_check(expected.get_voxel_count() == volume.get_voxel_count(), "wrong number of voxels: " + what)
	await _wait_for(expected.is_meshed, "expected meshes: " + what)
	_check(_get_meshes(volume) == _get_meshes(expected), "wrong meshes: " + what)
	expected.free()
	if volume.is_inside_tree():
		_check(
			volume._test_get_shown_transform().is_equal_approx(volume.global_transform),
			"shown at the wrong place: " + what)


# Screen ---------------------------------------------------------------------------------------------------------------

## Without a screen there are no meshes, but the signals are the same
func _test_screen() -> void:
	var volume := VoxelVolume.new()
	root.add_child(volume)
	_check(not volume.build_meshes_when_headless, "meshes are built without a screen by default")
	var signal_count := [0]
	volume.meshed.connect(func() -> void: signal_count[0] += 1)
	var mesher := _make_mesher()
	var bytes := PackedByteArray()
	for change: String in ["edit", "mesher", "chunk size", "library", "other library", "remesh", "load", "screen"]:
		signal_count[0] = 0
		match change:
			"edit":
				_do_sphere(volume, Vector3.ZERO, 10.0)
				bytes = volume.save_to_bytes()
			"mesher": volume.mesher = mesher
			"chunk size": volume.chunk_size = 8
			"library": mesher.library.bake()
			"other library": mesher.library = _make_mesher().library
			"remesh": volume.remesh_all_blocks()
			"load": volume.load_from_bytes(bytes)
			"screen": volume.build_meshes_when_headless = true
		if change == "screen" and _has_screen:
			_check(volume.is_meshed(), "meshed again although there is a screen")
			continue
		await _wait_for(func() -> bool: return signal_count[0] > 0, "no signal after: " + change)
		_check(volume.is_meshed() and signal_count[0] == 1, "%d signals after: %s" % [signal_count[0], change])
		if change == "edit":
			continue
		if _has_screen or change == "screen":
			await _check_meshes(volume, change)
			_check(not _get_meshes(volume).is_empty(), "no meshes after: " + change)
		else:
			_check(_is_engine_idle(), "tasks without a screen after: " + change)
			_check(_get_meshes(volume).is_empty(), "meshes without a screen after: " + change)
	volume.free()
	_finished_tests += 1


# Tree -----------------------------------------------------------------------------------------------------------------

## Volumes leave the tree and enter it again somewhere else, before, while and after their meshes are built
func _test_tree() -> void:
	_add_parents()
	var mesher := _make_mesher()
	for frames_before in 5:
		for frames_outside in 3:
			for with_edits: bool in [false, true]:
				var volume := _make_volume(mesher)
				_parents[0].add_child(volume)
				for parent: Node3D in [_parents[0], _parents[2], _parents[1]]:
					var what := "%d frames before, %d outside, edits: %s, parent %d" % [
						frames_before, frames_outside, with_edits, _parents.find(parent)]
					_do_sphere(volume, _random_position(20), 9.0)
					await _wait_frames(frames_before)
					volume.get_parent().remove_child(volume)
					if with_edits:
						_do_sphere(volume, _random_position(20), 5.0, _random.randi_range(0, 1))
						volume.position = _random_position(50)
					await _wait_frames(frames_outside)
					parent.add_child(volume)
					await _check_meshes(volume, what)
				volume.free()
	_remove_parents()
	_finished_tests += 1


## One that is moved, one that is hidden, and one in another world
func _add_parents() -> void:
	for i in 3:
		_parents.append(Node3D.new())
	_parents[0].position = Vector3(5, 6, 7)
	_parents[1].visible = false
	_viewport = SubViewport.new()
	_viewport.own_world_3d = true
	root.add_child(_parents[0])
	root.add_child(_parents[1])
	root.add_child(_viewport)
	_viewport.add_child(_parents[2])


func _remove_parents() -> void:
	_parents[0].free()
	_parents[1].free()
	_viewport.free()
	_parents.clear()


# Random actions -------------------------------------------------------------------------------------------------------

func _random_position(extent: int) -> Vector3:
	return Vector3(
		_random.randi_range(-extent, extent), _random.randi_range(-extent, extent), _random.randi_range(-extent, extent))


func _count(what: String) -> void:
	_counts[what] = _counts.get(what, 0) + 1


## What must be the same before and after
func _get_usage() -> Dictionary:
	return {
		"objects": Performance.get_monitor(Performance.OBJECT_COUNT),
		"resources": Performance.get_monitor(Performance.OBJECT_RESOURCE_COUNT),
		"nodes": Performance.get_monitor(Performance.OBJECT_NODE_COUNT),
		"orphans": Performance.get_monitor(Performance.OBJECT_ORPHAN_NODE_COUNT),
		"voxel memory": VoxelEngine.get_stats().memory_pools.voxel_used,
		"frame handlers": process_frame.get_connections().size(),
	}


func _test_random() -> void:
	# The first time, things are created that remain. Some objects are only freed a few frames later.
	await _run_random(0.5)
	await _wait_frames(10)
	var before := _get_usage()
	_counts.clear()
	await _run_random(_seconds)
	await _wait_for(func() -> bool: return _get_usage() == before, "something is left")
	_check(_get_usage() == before, "before: %s, after: %s" % [before, _get_usage()])
	print("Random actions: ", _counts)
	for what: String in ["freed while meshed", "freed in a handler", "left the tree while meshed"]:
		_check(_counts.get(what, 0) >= 20, "too rare: " + what)
	_check(_counts.get("create", 0) >= 300, "too few volumes")
	_finished_tests += 1


func _run_random(seconds: float) -> void:
	_add_parents()
	_formats = [null, VoxelFormat.new()]
	_formats[1].set_channel_depth(TYPE, VoxelBuffer.DEPTH_8_BIT)
	_meshers = [null, _make_mesher(), _make_mesher(), VoxelMesherCubes.new()]
	# Some moves are made in physics frames, which are interpolated
	physics_interpolation = true
	physics_frame.connect(_act.bind(null))
	for i in ROUND_COUNT:
		var end := Time.get_ticks_msec() + int(seconds * 1000.0 / ROUND_COUNT)
		while Time.get_ticks_msec() < end:
			for j in _random.randi_range(0, 12):
				_act(null)
			await process_frame
		await _check_random_volumes()
	physics_frame.disconnect(_act)
	physics_interpolation = false
	# Half of them are meshed while they are freed
	for volume in _volumes:
		volume.remesh_all_blocks()
		_free_volume(volume, null)
	_volumes.clear()
	_saved.clear()
	_meshers.clear()
	_formats.clear()
	if _terrain != null:
		_terrain.free()
	_remove_parents()
	await _wait_frames(2)
	await _wait_for(_is_engine_idle, "tasks are left")


func _check_random_volumes() -> void:
	physics_frame.disconnect(_act)
	# Handlers of signals still act until then
	_is_quiet = true
	for i in 3:
		await physics_frame
		await process_frame
	for i in _volumes.size():
		await _check_meshes_if_built(_volumes[i], "volume %d after random actions" % i)
	_is_quiet = false
	physics_frame.connect(_act.bind(null))


func _check_meshes_if_built(volume: VoxelVolume, what: String) -> void:
	if _has_screen or volume.build_meshes_when_headless:
		await _check_meshes(volume, what)
	else:
		await _wait_for(volume.is_meshed, what)


## Changes a random volume, or what it depends on. `emitting` is the volume of which a signal is handled.
func _act(emitting: VoxelVolume) -> void:
	if _is_quiet:
		return
	if _volumes.is_empty() or (_volumes.size() < MAX_VOLUME_COUNT and _random.randf() < 0.15):
		_create_volume()
		return
	var volume: VoxelVolume = _volumes.pick_random() if emitting == null or _random.randf() < 0.5 else emitting
	if not is_instance_valid(volume) or not _volumes.has(volume):
		return
	match _random.randi_range(0, 23):
		0, 1, 2: _do_sphere(volume, _random_position(20), _random.randf_range(2.0, 12.0))
		3, 4: _do_sphere(volume, _random_position(20), _random.randf_range(2.0, 12.0), 0)
		5: volume.get_voxel_tool().set_voxel_metadata(Vector3i(_random_position(20)), "a")
		6: volume.clear()
		7, 8, 9:
			_count("free")
			if not volume.is_meshed():
				_count("freed while meshed")
			if emitting != null:
				_count("freed in a handler")
			_volumes.erase(volume)
			_free_volume(volume, emitting)
		10, 11: volume.position = _random_position(50)
		12, 13: _change_parent(volume)
		14: volume.mesher = _meshers.pick_random()
		15: volume.chunk_size = 8 if volume.chunk_size == 16 else 16
		16: volume.build_meshes_when_headless = not volume.build_meshes_when_headless
		17:
			# Changing it while there are voxels prints a warning
			volume.clear()
			volume.format = _formats.pick_random()
			_do_sphere(volume, _random_position(20), 5.0)
		18:
			_saved.append([volume.format, volume.save_to_bytes()])
			if _saved.size() > 10:
				_saved.pop_front()
		19, 20:
			var saved: Array = [] if _saved.is_empty() else _saved.pick_random()
			if not saved.is_empty() and saved[0] == volume.format:
				_count("load")
				_check(volume.load_from_bytes(saved[1]) == OK, "could not load")
		21: volume.visible = not volume.visible
		22: volume.remesh_all_blocks()
		23: _change_environment(emitting)


func _create_volume() -> void:
	_count("create")
	var volume := _make_volume(_meshers.pick_random())
	volume.build_meshes_when_headless = _random.randf() < 0.8
	volume.chunk_size = [8, 16].pick_random()
	_volumes.append(volume)
	if _random.randf() < 0.9:
		_parents.pick_random().add_child(volume)
	if _random.randf() < 0.5:
		volume.changed.connect(func(_box: AABB) -> void: _handle_signal(volume))
		volume.emptied.connect(func() -> void: _handle_signal(volume))
		volume.meshed.connect(func() -> void: _handle_signal(volume))
	_do_sphere(volume, _random_position(20), _random.randf_range(2.0, 12.0))


func _handle_signal(volume: VoxelVolume) -> void:
	# Most signals do nothing, otherwise these volumes would never stop to change
	if _random.randf() < 0.5:
		_act(volume)


func _free_volume(volume: VoxelVolume, emitting: VoxelVolume) -> void:
	if volume == emitting or _random.randf() < 0.3:
		volume.queue_free()
	else:
		volume.free()


func _change_parent(volume: VoxelVolume) -> void:
	if not volume.is_meshed():
		_count("left the tree while meshed")
	if volume.get_parent() != null:
		if _random.randf() < 0.5:
			volume.reparent(_parents.pick_random())
			return
		volume.get_parent().remove_child(volume)
	if _random.randf() < 0.8:
		_parents.pick_random().add_child(volume)


## Things that several volumes depend on
func _change_environment(emitting: VoxelVolume) -> void:
	match _random.randi_range(0, 5):
		0:
			var mesher: VoxelMesherBlocky = _meshers[1]
			mesher.library.bake()
		1:
			var mesher: VoxelMesherBlocky = _meshers[2]
			mesher.library = _make_mesher().library
		2: _meshers[_random.randi_range(1, 2)] = _make_mesher()
		3:
			# Removing the last one also removes the tasks of volumes
			if _terrain == null:
				_terrain = VoxelTerrain.new()
				root.add_child(_terrain)
			else:
				_count("free the last terrain")
				_terrain.free()
				_terrain = null
		4:
			# With the volumes in it
			if emitting != null and _parents[2].is_ancestor_of(emitting):
				return
			_count("free a world")
			_volumes.assign(_volumes.filter(func(volume: VoxelVolume) -> bool: return volume.get_parent() != _parents[2]))
			_viewport.free()
			_viewport = SubViewport.new()
			_viewport.own_world_3d = true
			_parents[2] = Node3D.new()
			_viewport.add_child(_parents[2])
			root.add_child(_viewport)
		5:
			_parents[1].visible = not _parents[1].visible
			_parents[0].rotate_y(0.3)


# Quitting -------------------------------------------------------------------------------------------------------------

## Scripts can't be freed anymore when the engine is cleaned up, so no task may use this until then
class ScriptedMesher extends VoxelMesherBlocky:
	var something := [Resource.new()]


## Must be the last one. The test ends while volumes are meshed, so errors and leaks are printed by Godot.
func _test_quitting() -> void:
	var mesher := ScriptedMesher.new()
	mesher.library = _make_mesher().library
	for i in 30:
		var volume := _make_volume(mesher)
		root.add_child(volume)
		_do_sphere(volume, Vector3.ZERO, 30.0)
		volume.meshed.connect(func() -> void: volume.clear())
	await process_frame
	_check(not _is_engine_idle(), "nothing is meshed while quitting")
	for i in 5:
		root.get_child(-1 - i).queue_free()
	_finished_tests += 1
