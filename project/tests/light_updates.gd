extends SceneTree
## Lighting regression tests (fork addition, see FORK.md): light follows library and mesher changes, edits are never
## meshed with light that is not computed yet and get it soon while blocks around them load, blocks beside constant
## edits get theirs too, the region nearest to a viewer is lit first, edits that change no
## visible light mesh nothing else, light is not sent to multiplayer clients, and mesh blocks hidden by
## occlusion culling keep casting shadows. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/light_updates.gd [-- --only=library,edit,loading,unchanged,colored,multiplayer,shadows --threads=<count>]
## `--threads` sets the number of voxel threads, for parts that do not need a certain number.

const AIR := 0
const STONE := 1
const LAMP := 2
const RED_LAMP := 3
const BLUE_LAMP := 4
## No wait depends on the number of frames: how many there are while voxel threads work differs between computers
const TIME_LIMIT_MSEC := 60000
## After this long, edits are meshed even if their light is not computed yet
const EDIT_MESH_DELAY_MSEC := 100

var _failed := false
# Another one for each process, as this test can run several times at once
var _region_dir := "user://light_updates_regions_%d" % OS.get_process_id()


class FlatStone extends VoxelGeneratorScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		if origin.y < 0:
			out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)


## Holds lighting tasks and the generation of chosen blocks until told to go on, so tests decide what happens during
## what instead of depending on the speed of the computer. Each one that is held keeps a voxel thread busy.
class HeldStone extends FlatStone:
	var _mutex := Mutex.new()
	# By origin
	var _held_blocks := {}
	var _hold_light := false
	# Lighting tasks waiting, from the oldest: [thread, semaphore]. A task stays on one thread.
	var _waiting_light: Array[Array] = []
	# Thread of the lighting task that was told to go on: it asks for the heights of many columns
	var _released_thread := -1

	func hold_block(origin: Vector3i) -> void:
		_mutex.lock()
		_held_blocks[origin] = Semaphore.new()
		_mutex.unlock()

	func release_block(origin: Vector3i) -> void:
		_held_blocks[origin].post()

	func hold_light() -> void:
		_mutex.lock()
		_hold_light = true
		_mutex.unlock()

	func get_held_light_count() -> int:
		_mutex.lock()
		var count := _waiting_light.size()
		_mutex.unlock()
		return count

	## Lets the oldest held lighting task run to its end
	func release_light_task() -> void:
		_mutex.lock()
		var waiting: Array = _waiting_light.pop_front()
		_released_thread = waiting[0]
		_mutex.unlock()
		waiting[1].post()

	## To be called when the released task ended, so the next one on its thread is held
	func end_light_task() -> void:
		_mutex.lock()
		_released_thread = -1
		_mutex.unlock()

	func release_all() -> void:
		_mutex.lock()
		_hold_light = false
		for waiting in _waiting_light:
			waiting[1].post()
		_waiting_light.clear()
		for origin: Vector3i in _held_blocks:
			_held_blocks[origin].post()
		_mutex.unlock()

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		_mutex.lock()
		var semaphore: Semaphore = _held_blocks.get(origin)
		_mutex.unlock()
		if semaphore != null:
			semaphore.wait()
		super(out_buffer, origin, lod)

	# Lighting tasks call this for the columns of blocks at the top of the terrain
	func _get_surface_heights(_origin: Vector2i, size: Vector2i) -> PackedInt32Array:
		var thread := OS.get_thread_caller_id()
		var semaphore: Semaphore = null
		_mutex.lock()
		if _hold_light and thread != _released_thread:
			semaphore = Semaphore.new()
			_waiting_light.append([thread, semaphore])
		_mutex.unlock()
		if semaphore != null:
			semaphore.wait()
		var heights := PackedInt32Array()
		heights.resize(size.x * size.y)
		return heights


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
	var only := PackedStringArray(["library", "edit", "loading", "unchanged", "colored", "multiplayer", "shadows"])
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--only="):
			only = arg.trim_prefix("--only=").split(",")
		elif arg.begins_with("--threads="):
			Engine.get_singleton("VoxelEngine").set_thread_count(arg.trim_prefix("--threads=").to_int())
	if only.has("library"):
		await _test_library_change()
	if only.has("edit"):
		await _test_edit_mesh_light()
	if only.has("loading"):
		await _test_edits_while_loading()
		await _test_edits_beside_constant_edits()
		await _test_blocks_beside_constant_edits()
		await _test_nearest_region_first()
	if only.has("unchanged"):
		await _test_unchanged_light()
	if only.has("colored"):
		await _test_colored_light()
		await _test_colored_mesh()
	if only.has("multiplayer"):
		await _test_multiplayer(false)
		await _test_multiplayer(true)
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


## Lighting statistics for failures: `light_tasks` counts those that ended
func _get_light_state(terrain: VoxelTerrain) -> String:
	var s := terrain.get_statistics()
	return "light_unlit_blocks: %d, light_queued_blocks: %d, light_tasks_running: %d, light_tasks: %d, all tasks: %s" % [
		s.light_unlit_blocks, s.light_queued_blocks, s.light_tasks_running, s.light_tasks,
		Engine.get_singleton("VoxelEngine").get_stats().tasks]


## Waits until `condition` returns true, or fails after the time limit. `what` tells where and for what.
func _wait_until(terrain: VoxelTerrain, what: String, condition: Callable) -> bool:
	var start := Time.get_ticks_msec()
	var last_change := start
	var tasks: int = terrain.get_statistics().light_tasks
	while not condition.call():
		var now := Time.get_ticks_msec()
		var new_tasks: int = terrain.get_statistics().light_tasks
		if new_tasks != tasks:
			tasks = new_tasks
			last_change = now
		if now - start > TIME_LIMIT_MSEC:
			# If lighting tasks still end it is only slow. If they don't while blocks are unlit, lighting is stuck.
			_check(false, "%s: timed out after %d ms, the last lighting task ended %d ms ago. %s" % [
				what, now - start, now - last_change, _get_light_state(terrain)])
			return false
		await process_frame
	return true


## Waits until loading, lighting and meshing had nothing to do for a while
func _settle(terrain: VoxelTerrain, what: String) -> void:
	var engine := Engine.get_singleton("VoxelEngine")
	# In an array because lambdas get copies of local variables
	var quiet := [0]
	await _wait_until(terrain, what + ": waiting for light to settle", func() -> bool:
		var s := terrain.get_statistics()
		var tasks: Dictionary = engine.get_stats().tasks
		var idle: bool = s.light_blocks_lit > 0 and s.light_unlit_blocks == 0 and s.light_queued_blocks == 0 \
				and s.light_tasks_running == 0 and tasks.streaming == 0 and tasks.generation == 0 \
				and tasks.meshing == 0 and tasks.main_thread == 0
		quiet[0] = quiet[0] + 1 if idle else 0
		return quiet[0] >= 40)


func _test_library_change() -> void:
	var library := _make_library(14)
	var terrain := _make_terrain(library)
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	var vt := _get_tool(terrain)
	await _settle(terrain, "library: loaded")
	var beside := Vector3i(5, 6, 4)
	vt.set_voxel(Vector3i(4, 6, 4), LAMP)
	await _settle(terrain, "library: lamp placed")
	_check(vt.get_voxel_light(beside) == Vector2i(15, 13), "lamp placed: %s" % vt.get_voxel_light(beside))

	library.models[LAMP].light_emission = 4
	library.bake()
	await _settle(terrain, "library: baked again")
	_check(vt.get_voxel_light(beside) == Vector2i(15, 3), "library baked again: %s" % vt.get_voxel_light(beside))

	# Baking without changing light must not light everything again
	var lit_before: int = terrain.get_statistics().light_blocks_lit
	library.bake()
	await _settle(terrain, "library: baked with the same light")
	_check(terrain.get_statistics().light_blocks_lit == lit_before, "baking with the same light relights nothing")

	terrain.mesher = _make_mesher(_make_library(9))
	await _settle(terrain, "library: mesher replaced")
	_check(vt.get_voxel_light(beside) == Vector2i(15, 8), "mesher replaced: %s" % vt.get_voxel_light(beside))

	# Off and on again at once, while tasks may still run
	for i in 5:
		terrain.light_enabled = false
		terrain.light_enabled = true
		await process_frame
	await _settle(terrain, "library: light toggled")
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
	await _settle(terrain, "edit: loaded")
	var dark := 0
	var late := 0
	var worst_msec := 0
	for i in 20:
		var pos := Vector3i(1 + (i % 7) * 2, -1, 1 + (i / 7) * 2)
		# In an array because lambdas get copies of local variables
		var light := [-1.0]
		var start := Time.get_ticks_msec()
		vt.set_voxel(pos, AIR)
		await _wait_until(terrain, "hole %s is meshed" % pos, func() -> bool:
			light[0] = _get_floor_light(terrain, pos)
			return light[0] >= 0.0)
		var msec := Time.get_ticks_msec() - start
		worst_msec = maxi(worst_msec, msec)
		if light[0] >= 0.0 and light[0] < 0.99:
			if msec < EDIT_MESH_DELAY_MSEC:
				dark += 1
			else:
				# The computer was too slow to light it in time, so it is meshed again when it is lit
				late += 1
				await _wait_until(terrain, "hole %s is meshed again with its light" % pos, func() -> bool:
					return _get_floor_light(terrain, pos) >= 0.99)
	print("Edits first meshed with wrong light: %d of 20, and %d that waited %d ms, time until meshed: %d ms at most" % [
		dark, late, EDIT_MESH_DELAY_MSEC, worst_msec])
	_check(dark == 0, "%d edits were first meshed with wrong light" % dark)
	terrain.queue_free()
	await process_frame


## Edits get their light once the lighting tasks running around them end, not after everything around them is loaded.
## The terrain has 3 by 3 lighting regions (8 by 8 data blocks), so each task overlaps the one of the edited region.
## Lighting tasks and the last blocks to load are held and released one at a time, so each edit is done while several
## tasks run and blocks load, on any computer. Which task ends when is decided here, so counting them is exact.
func _test_edits_while_loading() -> void:
	const EDIT_COUNT := 6
	var engine := Engine.get_singleton("VoxelEngine")
	var previous_thread_count: int = engine.get_thread_count()
	# For the blocks held, at most 4 lighting tasks held (more would overlap), and some for everything else
	engine.set_thread_count(EDIT_COUNT + 4 + 2)
	Engine.max_fps = 0
	var generator := HeldStone.new()
	# At the top, so the blocks below wait too: in the 4 regions beside the middle one, and in 2 at the corners
	var held_blocks: Array[Vector3i] = []
	for region: Vector2i in [Vector2i(-1, 0), Vector2i(1, 0), Vector2i(0, -1), Vector2i(0, 1), Vector2i(-1, -1),
			Vector2i(1, 1)]:
		held_blocks.append(Vector3i(region.x * 128 + 64, 48, region.y * 128 + 64))
	_check(held_blocks.size() == EDIT_COUNT, "loading: one block arrives during each edit")
	for origin in held_blocks:
		generator.hold_block(origin)
	var terrain := _make_terrain(_make_library(14))
	terrain.generator = generator
	terrain.max_view_distance = 256
	terrain.bounds = AABB(Vector3(-128, -64, -128), Vector3(384, 128, 384))
	terrain.light_enabled = false
	root.add_child(terrain)
	var viewer := _make_viewer()
	viewer.view_distance = 256
	viewer.position = Vector3(64, 8, 64)
	terrain.add_child(viewer)
	var vt := _get_tool(terrain)

	var ok: bool = await _wait_until(terrain, "loading: all blocks but the held ones are loaded", func() -> bool:
		for z in range(-128, 256, 16):
			for x in range(-128, 256, 16):
				var height := 112 if held_blocks.has(Vector3i(x, 48, z)) else 128
				if not vt.is_area_editable(AABB(Vector3(x, -64, z), Vector3(16, height, 16))):
					return false
		return true)
	generator.hold_light()
	terrain.light_enabled = true

	var lamp := Vector3i(64, 8, 64)
	var beside := lamp + Vector3i(1, 0, 0)
	var edits := 0
	var late_edits := 0
	var most_tasks := 0
	var lamp_on := false
	while ok and edits < EDIT_COUNT:
		# The middle region is the nearest, so its tasks run first, alone
		ok = await _wait_for_held_light(terrain, generator, "loading: lighting tasks are held before edit %d" % edits)
		if not ok:
			break
		var before := terrain.get_statistics()
		if before.light_tasks_running < 2:
			if before.light_unlit_blocks == 0:
				break
			ok = await _run_held_light_task(terrain, generator, "loading: the middle is lit")
			continue
		var arriving := held_blocks[edits]
		_check(vt.get_voxel_light(beside).x == 15, "loading: the middle of the terrain is lit before edit %d" % edits)
		_check(not vt.is_area_editable(AABB(arriving, Vector3.ONE)), "loading: blocks still load at edit %d" % edits)
		lamp_on = not lamp_on
		vt.value = LAMP if lamp_on else AIR
		vt.do_point(lamp)
		generator.release_block(arriving)
		ok = await _wait_until(terrain, "loading: a block arrives after edit %d" % edits, func() -> bool:
			return vt.is_area_editable(AABB(arriving, Vector3.ONE)))
		# Those running when the edit was done, and its own. All others are held, so if one of them started before the
		# edit's, the edit is not lit after these.
		var allowed_tasks: int = before.light_tasks_running + 1
		while ok and terrain.get_statistics().light_tasks - before.light_tasks < allowed_tasks:
			ok = await _run_held_light_task(terrain, generator, "loading: edit %d is lit" % edits)
		edits += 1
		most_tasks = maxi(most_tasks, allowed_tasks)
		if (vt.get_voxel_light(beside).y > 0) != lamp_on:
			late_edits += 1
	print("Edits while loading: ", edits, ", late: ", late_edits, ", lighting tasks run for each: ", most_tasks,
			" at most")
	_check(edits == EDIT_COUNT, "loading: edits were done while blocks around them waited for light: %d. %s" % [
		edits, _get_light_state(terrain)])
	_check(late_edits == 0, "loading: edits get their light before less important blocks around them, but %d did not" %
			late_edits)

	generator.release_all()
	if ok:
		await _settle(terrain, "loading: everything is released")
	terrain.queue_free()
	Engine.max_fps = 60
	engine.set_thread_count(previous_thread_count)
	await process_frame


## Waits until all lighting tasks that run are held. Tasks that need no surface heights are not held, they just end.
func _wait_for_held_light(terrain: VoxelTerrain, generator: HeldStone, what: String) -> bool:
	return await _wait_until(terrain, what, func() -> bool:
		var running: int = terrain.get_statistics().light_tasks_running
		return generator.get_held_light_count() == running and (
				running > 0 or terrain.get_statistics().light_unlit_blocks == 0))


## Lets one held lighting task run, and waits until it ended. If none is held, waits for one that ends by itself.
## The terrain starts no other tasks before the released one ended: one on the same thread would not be held.
func _run_held_light_task(terrain: VoxelTerrain, generator: HeldStone, what: String) -> bool:
	var tasks: int = terrain.get_statistics().light_tasks
	var ok := await _wait_until(terrain, what + ": a lighting task is held", func() -> bool:
		return generator.get_held_light_count() > 0 or terrain.get_statistics().light_tasks > tasks)
	if not ok or terrain.get_statistics().light_tasks > tasks:
		return ok
	terrain.set_process(false)
	generator.release_light_task()
	ok = await _wait_until(terrain, what + ": the released lighting task ends", func() -> bool:
		var names: PackedStringArray = Engine.get_singleton("VoxelEngine").get_stats().thread_pools.general.task_names
		return names.count("VoxelTerrainLight") == generator.get_held_light_count())
	generator.end_light_task()
	terrain.set_process(true)
	return ok and await _wait_until(terrain, what + ": the terrain gets its result", func() -> bool:
		return terrain.get_statistics().light_tasks > tasks)


## Edits near a voxel edited every frame get their light too, and so do the blocks beyond them.
func _test_edits_beside_constant_edits() -> void:
	var engine := Engine.get_singleton("VoxelEngine")
	var previous_thread_count: int = engine.get_thread_count()
	engine.set_thread_count(maxi(previous_thread_count, 8))
	Engine.max_fps = 0
	# Two regions, both ways: whatever order regions are visited in, one way visits the constantly edited one first
	await _test_beside_constant_edits(2, 0, 1)
	await _test_beside_constant_edits(2, 1, 0)
	# With a region beyond, which overlaps only the middle one
	await _test_beside_constant_edits(3, 0, 1)
	await _test_beside_constant_edits(3, 2, 1)
	Engine.max_fps = 60
	engine.set_thread_count(previous_thread_count)


## A row of lighting regions (8 by 8 data blocks). One is edited every frame, and one beside it once.
func _test_beside_constant_edits(region_count: int, constant_region: int, edited_region: int) -> void:
	var what := "constant edits (%d regions, %d beside %d)" % [region_count, edited_region, constant_region]
	var terrain := _make_terrain(_make_library(14))
	terrain.max_view_distance = 512
	terrain.bounds = AABB(Vector3(0, -128, 0), Vector3(128 * region_count, 256, 128))
	root.add_child(terrain)
	var constant_lamp := Vector3i(128 * constant_region + 64, 8, 64)
	var lamp := Vector3i(128 * edited_region + 64, 8, 64)
	var beside := lamp + Vector3i(1, 0, 0)
	# Tasks light the blocks nearest to the viewer first, so the edited block is lit by the first task of its region
	var viewer := _make_viewer()
	viewer.view_distance = 512
	viewer.position = Vector3(lamp)
	terrain.add_child(viewer)
	await _settle(terrain, what + ": loaded")

	# Light everything again, which takes many tasks in each region
	terrain.light_surface_heights_enabled = not terrain.light_surface_heights_enabled
	var vt := _get_tool(terrain)
	var deadline := Time.get_ticks_msec() + TIME_LIMIT_MSEC
	var edit_constantly := func() -> void:
		vt.value = AIR if vt.get_voxel(constant_lamp) == LAMP else LAMP
		vt.do_point(constant_lamp)
	# Each region that can run beside the constantly edited one does
	while Time.get_ticks_msec() < deadline:
		edit_constantly.call()
		await process_frame
		if terrain.get_statistics().light_tasks_running == region_count - 1:
			break

	var before := terrain.get_statistics()
	vt.value = LAMP
	vt.do_point(lamp)
	var after := before
	# Those running when the edit was done, one with the constant edits done before it, and its own
	var allowed_tasks: int = before.light_tasks_running + 2
	while vt.get_voxel_light(beside).y == 0 and after.light_tasks - before.light_tasks <= allowed_tasks \
			and Time.get_ticks_msec() < deadline:
		edit_constantly.call()
		await process_frame
		after = terrain.get_statistics()
	_check(vt.get_voxel_light(beside).y > 0, "%s: the other edit gets its light" % what)
	_check(after.light_tasks - before.light_tasks <= allowed_tasks, "%s: it does soon" % what)

	if region_count == 3:
		# The edited region has no edits anymore, so the one beyond runs beside the constantly edited one again
		before = after
		while after.light_tasks_running < 2 and after.light_tasks - before.light_tasks <= 3 \
				and Time.get_ticks_msec() < deadline:
			edit_constantly.call()
			await process_frame
			after = terrain.get_statistics()
		_check(after.light_tasks_running == 2, "%s: the region beyond is lit meanwhile" % what)
	_check(Time.get_ticks_msec() < deadline, "%s: timed out. %s" % [what, _get_light_state(terrain)])
	terrain.queue_free()
	await process_frame


## Blocks waiting for light near a voxel edited every frame get it within a fixed number of lighting tasks.
func _test_blocks_beside_constant_edits() -> void:
	var engine := Engine.get_singleton("VoxelEngine")
	var previous_thread_count: int = engine.get_thread_count()
	# Several lighting tasks at once, then one at a time: edits can also take the only task there is
	for thread_count: int in [8, 1]:
		engine.set_thread_count(thread_count)
		await _test_blocks_beside_constant_edits_in(1, thread_count)
		await _test_blocks_beside_constant_edits_in(0, thread_count)
	engine.set_thread_count(previous_thread_count)


## A row of 3 lighting regions (8 by 8 data blocks), of which one is edited every frame.
func _test_blocks_beside_constant_edits_in(constant_region: int, thread_count: int) -> void:
	var what := "blocks beside constant edits (region %d, %d threads)" % [constant_region, thread_count]
	var terrain := _make_terrain(_make_library(14))
	terrain.max_view_distance = 512
	terrain.bounds = AABB(Vector3(0, -32, 0), Vector3(128 * 3, 64, 128))
	root.add_child(terrain)
	var lamp := Vector3i(128 * constant_region + 64, 8, 64)
	var viewer := _make_viewer()
	viewer.view_distance = 512
	viewer.position = Vector3(lamp)
	terrain.add_child(viewer)
	await _settle(terrain, what + ": loaded")

	# Light everything again. All blocks are loaded, so from here only lighting tasks count, not the speed of loading.
	terrain.light_surface_heights_enabled = not terrain.light_surface_heights_enabled
	var before := terrain.get_statistics()
	_check(before.light_unlit_blocks == 3 * 8 * 8 * 4, "%s: all blocks wait: %d" % [what, before.light_unlit_blocks])
	# Tasks light 64 blocks, and at most 4 tasks with edits go before each. A few more may be running at the end.
	var allowed_tasks: int = before.light_unlit_blocks / 64 * 5 + 5
	var vt := _get_tool(terrain)
	var deadline := Time.get_ticks_msec() + TIME_LIMIT_MSEC
	var after := before
	while after.light_unlit_blocks > 0 and after.light_tasks - before.light_tasks <= allowed_tasks \
			and Time.get_ticks_msec() < deadline:
		vt.value = AIR if vt.get_voxel(lamp) == LAMP else LAMP
		vt.do_point(lamp)
		await process_frame
		after = terrain.get_statistics()
	var tasks: int = after.light_tasks - before.light_tasks
	print("Blocks beside constant edits: region ", constant_region, ", threads: ", thread_count, ", lighting tasks: ",
			tasks, " (", allowed_tasks, " allowed), blocks left: ", after.light_unlit_blocks)
	_check(after.light_unlit_blocks == 0, "%s: all are lit after %d tasks" % [what, tasks])
	_check(tasks <= allowed_tasks, "%s: they are lit soon, not after %d tasks" % [what, tasks])
	_check(Time.get_ticks_msec() < deadline, "%s: timed out. %s" % [what, _get_light_state(terrain)])
	terrain.queue_free()
	await process_frame


## Blocks near a viewer are lit before those further away, also when it moves while lighting tasks run around it.
## Tasks are held and released one at a time, so they end at different times on any computer.
func _test_nearest_region_first() -> void:
	var engine := Engine.get_singleton("VoxelEngine")
	var previous_thread_count: int = engine.get_thread_count()
	# Half of them can run lighting tasks: more than there is room for in these terrains
	engine.set_thread_count(12)
	Engine.max_fps = 0
	# The tasks that run first are in the 4 corners, all beside the middle, so no other task can start before its own
	await _test_nearest_region_first_in(Vector2i(3, 3), [Vector2i(0, 0)], [Vector2i(1, 1)], 4, 5)
	# Every second region runs first, so two run beside the new region of each viewer. The region in the middle is beside
	# neither, so depending on which tasks end first, it can get one task before both are lit.
	await _test_nearest_region_first_in(Vector2i(7, 1), [Vector2i(0, 0), Vector2i(6, 0)],
			[Vector2i(1, 0), Vector2i(5, 0)], 4, 7)
	# Tall terrain, with the viewer at the bottom and at the top: how high the waiting blocks of a region are must not
	# matter. The region in the middle waits for the two others.
	for viewer_height: int in [-248, 248]:
		await _test_nearest_region_first_in(Vector2i(3, 1), [Vector2i(0, 0)], [Vector2i(1, 0)], 2, 3,
				AABB(Vector3(0, -256, 64), Vector3(384, 512, 16)), viewer_height)
	await _test_nearest_region_not_ready()
	Engine.max_fps = 60
	engine.set_thread_count(previous_thread_count)


## Viewers move from the lighting regions (8 by 8 data blocks) `from` to `to` while `first_tasks` tasks run. No edits are
## done. The new regions must be lit after `allowed_tasks` tasks, while each region has blocks for 4 tasks or more.
func _test_nearest_region_first_in(region_count: Vector2i, from: Array[Vector2i], to: Array[Vector2i], first_tasks: int,
		allowed_tasks: int, bounds := AABB(), viewer_height := 8) -> void:
	var what := "nearest region first (%s regions, %d viewers at height %d)" % [region_count, from.size(), viewer_height]
	var get_center := func(region: Vector2i) -> Vector3i:
		return Vector3i(region.x * 128 + 64, 8, region.y * 128 + 64)
	var get_viewer_position := func(region: Vector2i) -> Vector3:
		return Vector3(region.x * 128 + 64, viewer_height, region.y * 128 + 64)
	if not bounds.has_volume():
		bounds = AABB(Vector3(0, -64, 0), Vector3(128 * region_count.x, 128, 128 * region_count.y))
	var generator := HeldStone.new()
	var terrain := _make_terrain(_make_library(14))
	terrain.generator = generator
	terrain.max_view_distance = 512
	terrain.bounds = bounds
	terrain.light_enabled = false
	root.add_child(terrain)
	var viewers: Array[VoxelViewer] = []
	for region in from:
		var viewer := _make_viewer()
		viewer.view_distance = 512
		viewer.position = get_viewer_position.call(region)
		terrain.add_child(viewer)
		viewers.append(viewer)
	var vt := _get_tool(terrain)
	# All blocks are loaded first, so from here only lighting tasks count, not the speed of loading
	var ok := await _wait_until(terrain, what + ": loaded", func() -> bool:
		return vt.is_area_editable(terrain.bounds))
	generator.hold_light()
	terrain.light_enabled = true
	ok = ok and await _wait_for_held_light(terrain, generator, what + ": lighting tasks are held")
	for i in viewers.size():
		viewers[i].position = get_viewer_position.call(to[i])
	for i in 10:
		await process_frame

	var before := terrain.get_statistics()
	_check(before.light_tasks_running == first_tasks, "%s: %d tasks run first, not %d" % [
		what, before.light_tasks_running, first_tasks])
	var is_lit := func(region: Vector2i) -> bool:
		return vt.get_voxel_light(get_center.call(region)).x == 15
	_check(not to.any(is_lit), "%s: the new regions of the viewers are not lit yet" % what)
	var tasks := 0
	while ok and not to.all(is_lit) and tasks < allowed_tasks:
		# The next one is released when all that run are held, so they are released in the order they started. Only the
		# order of those that started at the same time can differ.
		ok = await _wait_for_held_light(terrain, generator, what + ": all lighting tasks are held") \
				and await _run_held_light_task(terrain, generator, what)
		tasks = terrain.get_statistics().light_tasks - before.light_tasks
	print("Nearest region first: ", region_count, " regions, ", viewers.size(), " viewers at height ", viewer_height,
			", lit: ", to.all(is_lit), ", lighting tasks: ", tasks, " (", allowed_tasks, " allowed)")
	_check(to.all(is_lit), "%s: they are lit after %d tasks. %s" % [what, tasks, _get_light_state(terrain)])

	generator.release_all()
	if ok:
		await _wait_until(terrain, what + ": everything is lit", func() -> bool:
			return terrain.get_statistics().light_unlit_blocks == 0)
	terrain.queue_free()
	await process_frame


## While no block of the nearest region can be lit, because the top one still loads, the other regions are lit.
func _test_nearest_region_not_ready() -> void:
	var what := "nearest region not ready"
	var generator := HeldStone.new()
	var top := Vector3i(-16, 48, 0)
	generator.hold_block(top)
	var terrain := _make_terrain(_make_library(14))
	terrain.generator = generator
	terrain.max_view_distance = 512
	# The nearest region has one column of 8 blocks. There are 3 more regions.
	terrain.bounds = AABB(Vector3(-16, -64, 0), Vector3(16 + 128 * 3, 128, 16))
	root.add_child(terrain)
	var viewer := _make_viewer()
	viewer.view_distance = 512
	viewer.position = Vector3(-8, 8, 8)
	terrain.add_child(viewer)
	var vt := _get_tool(terrain)
	var ok := await _wait_until(terrain, what + ": the others are lit", func() -> bool:
		var s := terrain.get_statistics()
		return vt.is_area_editable(AABB(Vector3(0, -64, 0), Vector3(128 * 3, 128, 16))) \
				and vt.is_area_editable(AABB(Vector3(-16, -64, 0), Vector3(16, 112, 16))) \
				and s.light_unlit_blocks == 7 and s.light_tasks_running == 0)
	_check(vt.get_voxel_light(Vector3i(-8, 8, 8)).x == 0, "%s: it waits for the block above" % what)
	generator.release_all()
	if ok:
		await _wait_until(terrain, what + ": it is lit when the block above arrives", func() -> bool:
			return vt.get_voxel_light(Vector3i(-8, 8, 8)).x == 15 and terrain.get_statistics().light_unlit_blocks == 0)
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
	await _settle(terrain, "unchanged: loaded")
	var lamp := Vector3i(8, 2, 8)
	var meshes := _get_meshes(terrain)
	vt.set_voxel(lamp, LAMP)
	await _settle(terrain, "unchanged: lamp placed")
	var remeshed := _get_remeshed(terrain, meshes)
	_check(remeshed.size() > 1, "a lamp meshes the blocks around it again: %s" % [remeshed])

	# Metadata: no lighting task and no mesh update
	meshes = _get_meshes(terrain)
	var tasks: int = terrain.get_statistics().light_tasks
	vt.set_voxel_metadata(lamp, "test")
	_check(terrain.get_statistics().light_queued_blocks == 0, "metadata queues no lighting")
	await _settle(terrain, "unchanged: metadata set")
	_check(vt.get_voxel_metadata(lamp) == "test", "metadata is set")
	_check(terrain.get_statistics().light_tasks == tasks, "metadata starts no lighting task")
	remeshed = _get_remeshed(terrain, meshes)
	_check(remeshed.is_empty(), "metadata meshes nothing again: %s" % [remeshed])

	# The same voxel again: its light is removed and added again, only the edited block is meshed
	vt.set_voxel(lamp, LAMP)
	await _settle(terrain, "unchanged: same voxel set")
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
	await _settle(terrain, "unchanged: loaded, mesher without light")
	meshes = _get_meshes(terrain)
	_check(meshes.size() >= 4, "blocks are meshed after their light: %d" % meshes.size())
	vt.set_voxel(lamp, LAMP)
	await _settle(terrain, "unchanged: lamp placed, mesher without light")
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


func _save(terrain: VoxelTerrain, what: String) -> void:
	var tracker := terrain.save_modified_blocks()
	await _wait_until(terrain, what + ": blocks are saved", func() -> bool: return tracker.is_complete())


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
	stream.directory = _region_dir
	return stream


func _test_colored_light() -> void:
	_remove_dir(_region_dir)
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
	await _settle(terrain, "colored: loaded")
	# On both sides of x = 0, where blocks, region files and the regions of lighting tasks end
	var red := Vector3i(-3, 6, 4)
	var blue := Vector3i(3, 6, 4)
	_check(vt.get_voxel_light(red) == Vector2i(15, 0), "open sky: %s" % vt.get_voxel_light(red))
	vt.set_voxel(red, RED_LAMP)
	vt.set_voxel(blue, BLUE_LAMP)
	await _settle(terrain, "colored: lamps placed")
	_check_lamps(vt, red, blue, true, "lamps placed")

	terrain.colored_light_enabled = false
	await _settle(terrain, "colored: turned off")
	_check_lamps(vt, red, blue, false, "colored light off")
	await _save(terrain, "colored: turned off")

	# Region files were made with the default format: blocks that have or had colored light must still fit in
	terrain.colored_light_enabled = true
	await _settle(terrain, "colored: turned on again")
	_check_lamps(vt, red, blue, true, "colored light on again")
	vt.set_voxel(Vector3i(4, 8, 5), STONE)
	vt.set_voxel(Vector3i(-4, 8, 5), STONE)
	await _save(terrain, "colored: turned on again")
	await _settle(terrain, "colored: saved")
	terrain.light_enabled = false
	vt.set_voxel(Vector3i(6, 8, 5), STONE)
	await _save(terrain, "colored: light turned off")

	# Pasting voxels with their light must not bring the light with it
	terrain.light_enabled = true
	await _settle(terrain, "colored: light turned on again")
	var buffer := VoxelBuffer.new()
	buffer.create(3, 3, 3)
	var mask := (1 << VoxelBuffer.CHANNEL_TYPE) | (1 << VoxelBuffer.CHANNEL_DATA5)
	vt.copy(red - Vector3i.ONE, buffer, mask)
	_check(buffer.get_channel_depth(VoxelBuffer.CHANNEL_DATA5) == VoxelBuffer.DEPTH_16_BIT, "colored light is copied")
	var far := Vector3i(-3, 6, -20)
	vt.paste(far - Vector3i.ONE, buffer, mask)
	vt.set_voxel(far, AIR)
	await _settle(terrain, "colored: pasted")
	_check(vt.get_voxel_light(far) == Vector2i(15, 0), "light is not pasted: %s" % vt.get_voxel_light(far))
	terrain.queue_free()
	await process_frame

	terrain = _make_terrain(library)
	terrain.stream = _make_region_stream()
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	vt = _get_tool(terrain)
	await _settle(terrain, "colored: loaded from files")
	for pos: Vector3i in [Vector3i(4, 8, 5), Vector3i(-4, 8, 5), Vector3i(6, 8, 5)]:
		_check(vt.get_voxel(pos) == STONE, "the edit at %s was saved" % pos)
	_check(vt.get_voxel(red) == RED_LAMP and vt.get_voxel(blue) == BLUE_LAMP, "the lamps were saved")
	_check(vt.get_voxel_light(red + Vector3i.UP) == Vector2i(15, 13), "loaded blocks are lit again")
	terrain.queue_free()
	await process_frame
	_remove_dir(_region_dir)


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
	await _settle(terrain, "colored meshes: loaded")
	vt.set_voxel(Vector3i(-5, 0, 4), RED_LAMP)
	vt.set_voxel(Vector3i(5, 0, 4), BLUE_LAMP)
	await _settle(terrain, "colored meshes: lamps placed")
	_check_ground_light(terrain, "colored meshes")
	_check(counter.count == 0, "no warning if the options agree: %d" % counter.count)

	# Either way around, for as long as it lasts: one warning per terrain
	terrain.colored_light_enabled = false
	await _settle(terrain, "colored meshes: only the mesher has colored light")
	_check(counter.count == 1, "one warning if only the mesher has colored light: %d" % counter.count)
	terrain.colored_light_enabled = true
	terrain.mesher.colored_light_enabled = false
	await _settle(terrain, "colored meshes: only the terrain has colored light")
	_check(counter.count == 1, "the warning is not repeated: %d" % counter.count)
	terrain.queue_free()
	await process_frame

	terrain = _make_terrain(_make_colored_library())
	terrain.colored_light_enabled = true
	root.add_child(terrain)
	terrain.add_child(_make_viewer())
	await _settle(terrain, "colored meshes: terrain with colored light, mesher without")
	_check(counter.count == 2, "one warning if only the terrain has colored light: %d" % counter.count)
	terrain.queue_free()
	await process_frame
	OS.remove_logger(counter)


## `colored`: both sides have colored light, and the lamps are red.
func _test_multiplayer(colored: bool) -> void:
	var what := "multiplayer, colored" if colored else "multiplayer"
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
	# 0: a free port chosen by the system, so this test can run several times at once
	_check(server_peer.create_server(0) == OK, "create server")
	var port := server_peer.host.get_local_port()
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
	await _wait_until(client, what + ": connected", func() -> bool:
		return client_peer.get_connection_status() == MultiplayerPeer.CONNECTION_CONNECTED \
				and server_root.multiplayer.get_peers().has(client_root.multiplayer.get_unique_id()))
	await _settle(server, what + ": server loaded")

	# The client enters blocks that are already lit
	var remote_viewer := _make_viewer()
	remote_viewer.requires_data_block_notifications = true
	remote_viewer.set_network_peer_id(client_root.multiplayer.get_unique_id())
	server.add_child(remote_viewer)
	var above := Vector3i(4, 3, 4)
	var vt := _get_tool(client)
	var ground := Vector3i(4, -1, 4)
	# They are in different blocks, which arrive one after the other
	await _wait_until(client, what + ": client received blocks", func() -> bool:
		return vt.is_area_editable(AABB(above, Vector3.ONE)) and vt.is_area_editable(AABB(ground, Vector3.ONE)))
	var server_vt := _get_tool(server)
	_check(server_vt.get_voxel_light(above) == Vector2i(15, 0), "server is lit")
	_check(vt.get_voxel(ground) == STONE, "client received voxels")
	_check(vt.get_voxel_light(above) == Vector2i(0, 0), "blocks are sent without light: %s" % vt.get_voxel_light(above))

	# An edit next to lit voxels
	server_vt.value = lamp
	server_vt.do_box(above, above + Vector3i(2, 0, 0))
	await _wait_until(client, what + ": client received the edit", func() -> bool:
		return vt.get_voxel(above) == lamp)
	_check(vt.get_voxel(above) == lamp, "client received the edit")
	server_vt.value = AIR
	await _settle(server, what + ": second edit")
	server_vt.do_box(above, above + Vector3i(2, 2, 0))
	await _wait_until(client, what + ": client received the second edit", func() -> bool:
		return vt.get_voxel(above) == AIR)
	_check(vt.get_voxel(above) == AIR, "client received the second edit")
	_check(vt.get_voxel_light(above + Vector3i.UP) == Vector2i(0, 0),
			"edits are sent without light: %s" % vt.get_voxel_light(above + Vector3i.UP))

	# A client with light computes its own, edits included
	client.light_enabled = true
	await _settle(client, what + ": client light turned on")
	server_vt.set_voxel(above, lamp)
	await _wait_until(client, what + ": client received the last edit", func() -> bool:
		return vt.get_voxel(above) == lamp)
	await _settle(client, what + ": last edit, client")
	await _settle(server, what + ": last edit, server")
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
	await _settle(terrain, "shadows: loaded")
	vt.value = AIR
	vt.do_box(Vector3i(4, -28, 4), Vector3i(10, -24, 10))
	await _settle(terrain, "shadows: room dug")
	await _wait_until(terrain, "shadows: the room is culled", func() -> bool:
		return terrain.get_statistics().occlusion_culled_blocks > 0)
	var s := terrain.get_statistics()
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
