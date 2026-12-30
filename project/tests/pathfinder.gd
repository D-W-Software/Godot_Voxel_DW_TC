extends SceneTree
## Tests VoxelPathfinder, VoxelPathAgent and VoxelPathResult from a script (fork addition, see FORK.md): settings and
## saving, everything that can be missing, each status, changes between searches, several threads, a generator that
## searches, and the example of the class reference, which walks along whole paths. Exits with 1 if anything is wrong. It
## prints some errors on purpose, for searches that can't work and values that are not valid.
##   godot --headless --path project -s res://tests/pathfinder.gd

const DOC_PATH := "res://../doc/classes/%s.xml"
const TIMEOUT_FRAMES := 3000

const AIR := 0
const CUBE := 1
const HALF := 2
const LADDER := 3
const DOOR := 4
const WATER := 5

const GROUP_DOORS := 1

## Searches while it generates blocks, which happens in threads of the engine
class SearchingGenerator extends VoxelGeneratorScript:
	var inner: VoxelGenerator
	var pathfinder: VoxelPathfinder
	var agent: VoxelPathAgent
	var mutex := Mutex.new()
	var statuses: Array[VoxelPathResult.Status] = []
	var is_called_by_main_thread := false

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(buffer: VoxelBuffer, origin: Vector3i, lod: int) -> void:
		inner.generate_block(buffer, origin, lod)
		var result := pathfinder.find_path(Vector3(0.5, 0.0, 0.5), Vector3(origin), agent)
		mutex.lock()
		statuses.append(result.get_status())
		if OS.get_thread_caller_id() == OS.get_main_thread_id():
			is_called_by_main_thread = true
		mutex.unlock()


var _failed := false
var _terrain: VoxelTerrain
var _library: VoxelBlockyLibrary
var _pathfinder := VoxelPathfinder.new()
var _table := VoxelPathTable.new()
var _agent := VoxelPathAgent.new()
var _change_count := 0


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _wait(condition: Callable) -> bool:
	for i in TIMEOUT_FRAMES:
		if condition.call():
			return true
		await physics_frame
	return false


## Makes a script from the first code block of a class reference
func _get_example(name_of_class: String) -> GDScript:
	var path := ProjectSettings.globalize_path(DOC_PATH % name_of_class)
	var page := FileAccess.get_file_as_string(path).replace("\r\n", "\n")
	var script := GDScript.new()
	if page.contains("[codeblock]\n"):
		script.source_code = (
			page.get_slice("[codeblock]\n", 1).get_slice("[/codeblock]", 0).xml_unescape().dedent())
	# The function of the project that the example calls
	if script.source_code.contains("open_door("):
		script.source_code += "\nvar doors := []\n\nfunc open_door(from: Vector3, to: Vector3) -> void:\n"
		script.source_code += "\tdoors.append([from, to])\n"
	if script.source_code.is_empty() or script.reload() != OK:
		_check(false, "the example of %s was not found or has errors" % name_of_class)
		return null
	return script


func _check_changes(expected_count: int, what: String) -> void:
	_check(_change_count == expected_count,
		"`changed` was emitted %d times instead of %d: %s" % [_change_count, expected_count, what])
	_change_count = 0


func _check_agent_settings() -> void:
	var agent := VoxelPathAgent.new()
	agent.changed.connect(func() -> void: _change_count += 1)
	# Default, another value, lowest and highest one
	var numbers := {
		"width": [0.6, 1.5, 0.1, 8.0],
		"height": [1.8, 2.5, 0.1, 16.0],
		"max_step_up": [0.5, 1.25, 0.0, 8.0],
		"max_drop": [3.0, 2.5, 0.0, 64.0],
		"max_visited_cells": [20000, 100, 1, 1000000],
		"max_distance": [32, 100, 1, 256],
		"max_vertical_distance": [16, 100, 1, 256],
	}
	for property: String in numbers:
		var values: Array = numbers[property]
		_check(is_equal_approx(agent.get(property), values[0]), "wrong default of " + property)
		agent.set(property, agent.get(property))
		_check_changes(0, "setting the default of " + property)
		for i in 2:
			agent.set(property, values[1])
			_check(agent.get(property) == values[1], property + " was not set")
			_check_changes(1 - i, property)
		agent.set(property, -5)
		_check(is_equal_approx(agent.get(property), values[2]), "wrong lowest value of " + property)
		agent.set(property, 1 << 40)
		_check(is_equal_approx(agent.get(property), values[3]), "wrong highest value of " + property)
		_check_changes(2, "limits of " + property)
		if values[0] is float:
			agent.set(property, INF)
			_check_changes(0, "infinite " + property)
			# Prints an error
			agent.set(property, NAN)
			_check_changes(0, "NaN as " + property)
			_check(is_equal_approx(agent.get(property), values[3]), "NaN changed " + property)
			agent.set(property, -INF)
			_check(is_equal_approx(agent.get(property), values[2]), "-INF was not limited for " + property)
		agent.set(property, values[1])
		_change_count = 0
	for property: String in ["can_climb", "can_swim", "can_pass_closed"]:
		_check(agent.get(property) == false, property + " is on by default")
		for i in 2:
			agent.set(property, true)
			_check(agent.get(property) == true, property + " was not set")
			_check_changes(1 - i, property)

	for group in 32:
		_check(agent.get_group_cost(group) == 1.0 and agent.is_group_allowed(group), "wrong default of a group")
	for i in 2:
		agent.set_group_cost(31, 0.3)
		agent.set_group_cost(0, 100.0)
		_check_changes(2 - 2 * i, "group costs")
		agent.set_group_allowed(31, false)
		agent.set_group_allowed(3, false)
		_check_changes(2 - 2 * i, "allowed groups")
	# Prints errors
	for group: int in [-1, 32, 1 << 32]:
		agent.set_group_cost(group, 2.0)
		agent.set_group_allowed(group, false)
		_check(agent.get_group_cost(group) == 1.0 and not agent.is_group_allowed(group), "wrong value without a group")
	for cost: float in [-1.0, 0.0, 0.09, 100.01, NAN, INF]:
		agent.set_group_cost(0, cost)
	_check_changes(0, "groups and costs that are not valid")
	_check_groups(agent, "values that are not valid changed something")

	# Saving
	var path := "user://pathfinder_test.tres"
	_check(ResourceSaver.save(agent, path) == OK, "the agent could not be saved")
	var loaded: VoxelPathAgent = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	DirAccess.remove_absolute(ProjectSettings.globalize_path(path))
	for copy: VoxelPathAgent in [loaded, agent.duplicate()]:
		_check(copy != null and copy != agent, "the agent could not be copied or loaded")
		if copy == null:
			continue
		_check_groups(copy, "a copied or loaded agent has other groups")
		for property: String in numbers:
			_check(copy.get(property) == numbers[property][1], "a copied or loaded agent has another " + property)
		_check(copy.can_climb and copy.can_swim and copy.can_pass_closed, "a copied or loaded agent can't do the same")

	# Damaged files. Prints errors.
	for costs: Array in [[1000], range(1000, 1033), range(99, 131), range(99970, 100002)]:
		agent.set("_group_costs", PackedInt32Array(costs))
		_check(agent.get_group_cost(0) == 1.0 and agent.get_group_cost(31) == 1.0, "damaged costs were used")
	for property in agent.get_property_list():
		if property.name in ["_group_costs", "_refused_groups"]:
			_check(property.usage == PROPERTY_USAGE_STORAGE, "wrong usage of `%s`" % property.name)

	var example := _get_example("VoxelPathAgent")
	if example != null:
		var villager: VoxelPathAgent = example.new().create_villager()
		_check(villager.can_climb and villager.can_pass_closed and villager.get_group_cost(1) == 5.0,
			"the example made another agent")


func _check_groups(agent: VoxelPathAgent, what: String) -> void:
	for group in 32:
		var cost: float = { 0: 100.0, 31: 0.3 }.get(group, 1.0)
		_check(agent.get_group_cost(group) == cost and agent.is_group_allowed(group) == (group not in [3, 31]), what)


func _create_terrain() -> void:
	var half_block := VoxelBlockyModelEmpty.new()
	half_block.collision_aabbs = [AABB(Vector3.ZERO, Vector3(1.0, 0.5, 1.0))]
	_library = VoxelBlockyLibrary.new()
	_library.models = [
		VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new(), half_block, VoxelBlockyModelEmpty.new(),
		VoxelBlockyModelEmpty.new(), VoxelBlockyModelEmpty.new()]
	_library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = _library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = CUBE
	generator.height = 0.0
	_terrain = VoxelTerrain.new()
	_terrain.name = "Terrain"
	_terrain.mesher = mesher
	_terrain.generator = generator
	_terrain.max_view_distance = 32
	_terrain.bounds = AABB(Vector3(-32, -16, -32), Vector3(64, 32, 64))
	# Paths are in the space of the terrain, so this must only matter for the example
	_terrain.position = Vector3(3.0, 2.0, -5.0)

	_table.set_voxel_kind(LADDER, VoxelPathTable.KIND_CLIMBABLE)
	_table.set_voxel_kind(DOOR, VoxelPathTable.KIND_CLOSED)
	_table.set_voxel_group(DOOR, GROUP_DOORS)
	_table.set_voxel_kind(WATER, VoxelPathTable.KIND_LIQUID)


func _check_no_path(result: VoxelPathResult, status: VoxelPathResult.Status, what: String) -> void:
	_check(result != null, "no result: " + what)
	if result == null:
		return
	_check(result.get_status() == status, "wrong status %d: %s" % [result.get_status(), what])
	_check(result.get_points().is_empty() and result.get_actions().is_empty() and result.get_cost() == 0.0
			and result.get_visited_cell_count() == 0 and not result.is_partial()
			and result.get_path_box() == AABB(), "a path without a start: " + what)


## Prints an error for each search
func _check_missing() -> void:
	var from := Vector3(0.5, 0.0, 0.5)
	var to := Vector3(5.5, 0.0, 0.5)
	var cancelled := VoxelPathResult.STATUS_CANCELLED
	_check_no_path(VoxelPathResult.new(), cancelled, "a new result")
	_check(_pathfinder.terrain == null and _pathfinder.table == null, "wrong defaults of the pathfinder")
	_check_no_path(_pathfinder.find_path(from, to, _agent), cancelled, "no terrain")

	_pathfinder.terrain = _terrain
	_check(_pathfinder.terrain == _terrain, "the terrain was not set")
	_check_no_path(_pathfinder.find_path(from, to, null), cancelled, "no agent")
	for position: Vector3 in [Vector3(NAN, 0, 0), Vector3(0, INF, 0), Vector3(0, 0, -INF)]:
		_check_no_path(_pathfinder.find_path(position, to, _agent), cancelled, "start is not finite")
		_check_no_path(_pathfinder.find_path(from, position, _agent), cancelled, "target is not finite")
	# Nothing is loaded, which is no error
	_check_no_path(_pathfinder.find_path(from, to, _agent), VoxelPathResult.STATUS_NO_START, "not loaded")

	var mesher: VoxelMesherBlocky = _terrain.mesher
	_terrain.mesher = null
	_check_no_path(_pathfinder.find_path(from, to, _agent), cancelled, "no mesher")
	_terrain.mesher = VoxelMesherTransvoxel.new()
	_check_no_path(_pathfinder.find_path(from, to, _agent), cancelled, "a mesher that is not supported")
	_terrain.mesher = VoxelMesherBlocky.new()
	_check_no_path(_pathfinder.find_path(from, to, _agent), cancelled, "no library")
	_terrain.mesher = mesher

	# Another node is refused
	var other := VoxelLodTerrain.new()
	_pathfinder.set("terrain", other)
	_check(_pathfinder.terrain == _terrain, "a node that is no VoxelTerrain changed the terrain")
	other.free()
	_pathfinder.terrain = null
	_check(_pathfinder.terrain == null, "the terrain was not removed")

	# Freed ones
	for i in 30:
		var freed := VoxelTerrain.new()
		_pathfinder.terrain = freed
		freed.free()
		_check(_pathfinder.terrain == null, "a freed terrain is still there")
		_check_no_path(_pathfinder.find_path(from, to, _agent), cancelled, "freed terrain")
		_pathfinder.terrain = _terrain
		_pathfinder.set("terrain", freed)
		_check(_pathfinder.terrain == null, "a freed terrain was set")
	_pathfinder.terrain = _terrain
	_pathfinder.table = VoxelPathTable.new()
	_pathfinder.table = null
	_check(_pathfinder.table == null, "the table was not removed")


## Terrain and table are saved in scenes
func _check_scene() -> void:
	var scene_root := Node.new()
	var terrain := VoxelTerrain.new()
	terrain.name = "Terrain"
	var pathfinder := VoxelPathfinder.new()
	pathfinder.name = "Pathfinder"
	# The pathfinder is first, so its terrain does not exist yet when it is loaded
	for node: Node in [pathfinder, terrain]:
		scene_root.add_child(node)
		node.owner = scene_root
	pathfinder.terrain = terrain
	pathfinder.table = _table
	var scene := PackedScene.new()
	_check(scene.pack(scene_root) == OK, "the scene could not be packed")
	var path := "user://pathfinder_test.tscn"
	_check(ResourceSaver.save(scene, path) == OK, "the scene could not be saved")
	var loaded_scene: PackedScene = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	DirAccess.remove_absolute(ProjectSettings.globalize_path(path))
	_check(loaded_scene != null, "the scene could not be loaded")
	for copy: Node in [scene.instantiate(), loaded_scene.instantiate(), scene_root.duplicate()]:
		var copied_pathfinder: VoxelPathfinder = copy.get_node("Pathfinder")
		_check(copied_pathfinder.terrain != null and copied_pathfinder.terrain == copy.get_node("Terrain"),
			"the terrain of a copied or loaded scene is missing or wrong")
		_check(copied_pathfinder.table != null and copied_pathfinder.table.get_voxel_kind(DOOR) == VoxelPathTable.KIND_CLOSED,
			"the table of a copied or loaded scene is missing or wrong")
		copy.free()
	scene_root.free()


## A room with walls on all sides, 3 high. X from -8 to 8, Z from -8 to 8. A wall at X = 0 has one gap at Z = 0.
func _build_room() -> void:
	var vt := _terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	for i in range(-8, 9):
		for y in 3:
			for pos: Vector3i in [Vector3i(-8, y, i), Vector3i(8, y, i), Vector3i(i, y, -8), Vector3i(i, y, 8)]:
				vt.set_voxel(pos, CUBE)
			if i != 0:
				vt.set_voxel(Vector3i(0, y, i), CUBE)


func _find(from: Vector3, to: Vector3) -> VoxelPathResult:
	return _pathfinder.find_path(from, to, _agent)


func _check_path(result: VoxelPathResult, status: VoxelPathResult.Status, from: Vector3, to: Vector3, what: String) -> void:
	_check(result.get_status() == status, "wrong status %d: %s" % [result.get_status(), what])
	var points := result.get_points()
	_check(points.size() > 0 and points.size() == result.get_actions().size(), "wrong number of points: " + what)
	if points.is_empty():
		return
	_check(points[0] == from, "wrong start %s: %s" % [points[0], what])
	_check(points[-1] == to, "wrong end %s: %s" % [points[-1], what])
	_check(result.is_partial() == (status != VoxelPathResult.STATUS_FOUND), "wrong is_partial: " + what)
	for point in points:
		_check(result.get_path_box().has_point(point), "a point outside of the path box: " + what)
	_check(result.get_searched_box().encloses(result.get_path_box()), "the path was not searched: " + what)


func _check_searches() -> void:
	var vt := _terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var from := Vector3(-5.5, 0.0, 0.5)
	var to := Vector3(5.5, 0.0, 0.5)
	var gap := Vector3i(0, 0, 0)
	_pathfinder.table = _table

	var result := _find(Vector3(-5.3, 0.4, 0.2), to)
	_check_path(result, VoxelPathResult.STATUS_FOUND, from, to, "through the gap")
	_check(result.get_cost() == 11.0 and result.get_visited_cell_count() == 11, "wrong cost or number of cells")
	_check(result.get_actions().count(VoxelPathResult.ACTION_WALK) == 12, "wrong actions on flat ground")
	_check(result.get_path_box() == AABB(Vector3(-6, -1, 0), Vector3(12, 3, 1)), "wrong path box")

	# The arrays belong to the script
	var points := result.get_points()
	points.clear()
	_check(result.get_points().size() == 12, "a script changed the result")

	# With an even width, it stands between voxels
	_agent.width = 2.0
	_check_path(_find(Vector3(-5.2, 0, 3.1), Vector3(-2.9, 0, 2.8)), VoxelPathResult.STATUS_FOUND,
		Vector3(-5, 0, 3), Vector3(-3, 0, 3), "2 voxels wide")
	_check_path(_find(Vector3(-5, 0, 3), Vector3(3, 0, 3)), VoxelPathResult.STATUS_PARTIAL,
		Vector3(-5, 0, 3), Vector3(-1, 0, 3), "2 voxels wide, and the gap is too narrow")
	_agent.width = 0.6

	# Limits
	_agent.max_visited_cells = 10
	_check_path(_find(from, to), VoxelPathResult.STATUS_LIMIT, from, Vector3(3.5, 0, 0.5), "visited cells")
	_agent.max_visited_cells = 20000
	_agent.max_distance = 7
	_check_path(_find(from, to), VoxelPathResult.STATUS_LIMIT, from, Vector3(1.5, 0, 0.5), "distance")
	_agent.max_distance = 32
	_check_no_path(_find(Vector3(0.5, 10, 0.5), to), VoxelPathResult.STATUS_NO_START, "in the air")

	# A door
	vt.set_voxel(gap, DOOR)
	vt.set_voxel(gap + Vector3i.UP, DOOR)
	var beside_door := Vector3(-0.5, 0.0, 0.5)
	_check_path(_find(from, to), VoxelPathResult.STATUS_PARTIAL, from, beside_door, "a door")
	_agent.can_pass_closed = true
	result = _find(from, to)
	_check_path(result, VoxelPathResult.STATUS_FOUND, from, to, "through a door")
	for i in result.get_actions().size():
		var action := result.get_actions()[i]
		_check(action & VoxelPathResult.ACTION_MASK == VoxelPathResult.ACTION_WALK, "wrong action at a door")
		_check((action & VoxelPathResult.FLAG_PASSES_CLOSED != 0) == (result.get_points()[i].x == 0.5),
			"wrong flag at a door")
	var example := _get_example("VoxelPathResult")
	if example != null:
		var opener: RefCounted = example.new()
		opener.open_doors(result)
		_check(opener.doors == [[beside_door, Vector3(0.5, 0, 0.5)]], "the example opened %s" % [opener.doors])
	_agent.set_group_cost(GROUP_DOORS, 4.0)
	_check(_find(from, to).get_cost() == 14.0, "the cost of the group was not used")
	_agent.set_group_allowed(GROUP_DOORS, false)
	_check_path(_find(from, to), VoxelPathResult.STATUS_PARTIAL, from, beside_door, "a group that is not allowed")
	_agent.set_group_allowed(GROUP_DOORS, true)
	_agent.set_group_cost(GROUP_DOORS, 1.0)
	_agent.can_pass_closed = false

	# Air is in group 0
	_agent.set_group_allowed(0, false)
	_check_no_path(_find(from, to), VoxelPathResult.STATUS_NO_START, "group 0 is not allowed")
	_agent.set_group_allowed(0, true)

	# The table and the library change between searches
	_table.set_voxel_kind(DOOR, VoxelPathTable.KIND_OPEN)
	_check_path(_find(from, to), VoxelPathResult.STATUS_FOUND, from, to, "the door became open")
	_table.set_voxel_kind(DOOR, VoxelPathTable.KIND_CLOSED)
	_check_path(_find(from, to), VoxelPathResult.STATUS_PARTIAL, from, beside_door, "the door became closed")
	_pathfinder.table = null
	_check_path(_find(from, to), VoxelPathResult.STATUS_FOUND, from, to, "without a table")
	_library.get_model(DOOR).collision_aabbs = [AABB(Vector3.ZERO, Vector3.ONE)]
	_library.bake()
	_check_path(_find(from, to), VoxelPathResult.STATUS_PARTIAL, from, beside_door, "the model got a box")
	_library.get_model(DOOR).collision_aabbs = []
	_library.bake()
	_check_path(_find(from, to), VoxelPathResult.STATUS_FOUND, from, to, "the model has no box anymore")
	_pathfinder.table = _table
	_check_path(_find(from, to), VoxelPathResult.STATUS_PARTIAL, from, beside_door, "with the table again")

	# A ladder over the wall, and down on the other side
	for y in 3:
		vt.set_voxel(Vector3i(-1, y, 3), LADDER)
	_agent.can_climb = true
	result = _find(from, to)
	_check_path(result, VoxelPathResult.STATUS_FOUND, from, to, "over the wall")
	_check(result.get_actions().has(VoxelPathResult.ACTION_CLIMB) and result.get_actions().has(VoxelPathResult.ACTION_DROP),
		"wrong actions over the wall: %s" % result.get_actions())
	_agent.can_climb = false
	for y in 3:
		vt.set_voxel(Vector3i(-1, y, 3), AIR)
	vt.set_voxel(gap, AIR)
	vt.set_voxel(gap + Vector3i.UP, AIR)


## The same agent, table and pathfinder are used by several threads at once
func _check_threads() -> void:
	var from := Vector3(-5.5, 0.0, 0.5)
	var targets: Array[Vector3] = [Vector3(5.5, 0, 0.5), Vector3(5.5, 0, -5.5), Vector3(6.5, 5, 6.5), Vector3(-3.5, 0, 7.5)]
	var expected: Array[PackedVector3Array] = []
	for target in targets:
		expected.append(_find(from, target).get_points())
	var search := func(first: int) -> int:
		var wrong_count := 0
		for i in 100:
			var index := (first + i) % targets.size()
			if _find(from, targets[index]).get_points() != expected[index]:
				wrong_count += 1
		return wrong_count
	var threads: Array[Thread] = []
	for i in 4:
		threads.append(Thread.new())
		threads[-1].start(search.bind(i))
	for thread in threads:
		_check(thread.wait_to_finish() == 0, "a thread got other results")


## The character of the example walks along whole paths
func _check_walking() -> void:
	var script := _get_example("VoxelPathfinder")
	if script == null:
		return
	var vt := _terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	# Stairs of half blocks up to a platform, from which it can drop
	for z in range(-6, -3):
		vt.set_voxel(Vector3i(2, 0, z), HALF)
		vt.set_voxel(Vector3i(3, 0, z), CUBE)
		vt.set_voxel(Vector3i(4, 0, z), CUBE)
		vt.set_voxel(Vector3i(4, 1, z), HALF)
		vt.set_voxel(Vector3i(5, 0, z), CUBE)
		vt.set_voxel(Vector3i(5, 1, z), CUBE)

	var character := Node3D.new()
	character.set_script(script)
	character.set("pathfinder", _pathfinder)
	character.position = _terrain.to_global(Vector3(-5.3, 0.0, 5.2))
	root.add_child(character)
	var stops: Array[Vector3] = [Vector3(5.5, 2.0, -5.5), Vector3(6.5, 0.0, -4.5), Vector3(-3.5, 0.0, -6.5)]
	for stop in stops:
		_check(character.call("go_to", _terrain.to_global(stop)), "the character found no path to %s" % stop)
		var points: PackedVector3Array = character.get("points")
		_check(points.size() > 1, "the path of the character is too short")
		_check(await _wait(func() -> bool: return character.get("next_point") == points.size()),
			"the character stopped at %s on its way to %s" % [_terrain.to_local(character.position), stop])
		_check(_terrain.to_local(character.position).distance_to(stop) < 0.02, "the character is not at %s" % stop)
	# Behind the wall
	_check(not character.call("go_to", _terrain.to_global(Vector3(12.5, 0.0, 0.5))), "found a path out of the room")
	_check(not character.get("points").is_empty(), "no partial path")
	character.free()


func _is_engine_idle() -> bool:
	for count: int in VoxelEngine.get_stats()["tasks"].values():
		if count > 0:
			return false
	return true


## A generator can search too. Its voxels are in memory when they are loaded, so searches never call it.
func _check_generator(area: AABB) -> void:
	var generator := SearchingGenerator.new()
	generator.inner = _terrain.generator
	generator.pathfinder = _pathfinder
	generator.agent = _agent
	# Everything is loaded again
	_terrain.generator = generator
	var vt := _terrain.get_voxel_tool()
	_check(await _wait(func() -> bool: return vt.is_area_editable(area) and _is_engine_idle()),
		"the terrain did not load with a generator that searches")
	_check(generator.statuses.size() >= 8, "the generator was not used")
	_check(not generator.statuses.has(VoxelPathResult.STATUS_CANCELLED), "a generator could not search")

	var from := Vector3(-5.5, 0.0, 0.5)
	var to := Vector3(5.5, 0.0, 0.5)
	_check_path(_find(from, to), VoxelPathResult.STATUS_FOUND, from, to, "after the generator searched")
	_check(not generator.is_called_by_main_thread, "a search called the generator")
	generator.pathfinder = null


func _run() -> void:
	_check_agent_settings()
	_create_terrain()
	_check_missing()
	_check_scene()

	root.add_child(_terrain)
	root.add_child(_pathfinder)
	var viewer := VoxelViewer.new()
	root.add_child(viewer)
	var vt := _terrain.get_voxel_tool()
	var area := AABB(Vector3(-16, -8, -16), Vector3(32, 16, 32))
	if await _wait(func() -> bool: return vt.is_area_editable(area)):
		_build_room()
		_check_searches()
		_check_threads()
		await _check_walking()
		await _check_generator(area)
	else:
		_check(false, "the terrain did not load")

	_terrain.free()
	_check_no_path(_find(Vector3.ZERO, Vector3.ONE), VoxelPathResult.STATUS_CANCELLED, "the terrain was freed")
	_pathfinder.free()
	viewer.free()
	await process_frame
	if _failed:
		quit(1)
		return
	print("Pathfinder test passed")
	quit(0)
