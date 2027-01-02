extends SceneTree
## Tests VoxelToolTerrain.find_connected_voxels from a script (fork addition, see FORK.md): results compared with a
## search made in the script, the examples of the class reference, callbacks that edit or free things, saving rules, and
## calls that can't work. Exits with 1 if anything is wrong. It prints some errors on purpose.
##   godot --headless --path project -s res://tests/connected_voxels.gd

const TIMEOUT_FRAMES := 3000
const NO_SIZE := Vector3i(-1, -1, -1)
const SIDES: Array[Vector3i] = [
	Vector3i(-1, 0, 0), Vector3i(1, 0, 0), Vector3i(0, -1, 0), Vector3i(0, 1, 0), Vector3i(0, 0, -1), Vector3i(0, 0, 1)
]
const TRUNK := 1
const LEAVES := 300
const OTHER_LEAVES := 44
const GROUND := 2


class CallbackOwner extends Object:
	# A lambda, because an object can't be freed while one of its methods runs
	func get_callback() -> Callable:
		var this := self
		return func(_from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> bool:
			_unused = true
			this.free()
			return true

	var _unused := false


var _failed := false
var _terrain: VoxelTerrain
var _tool: VoxelToolTerrain
var _change_count := 0
var _call_count := 0


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


func _create_terrain(format: VoxelFormat = null) -> VoxelTerrain:
	var models: Array[VoxelBlockyModel] = [VoxelBlockyModelEmpty.new()]
	while models.size() <= LEAVES:
		models.append(VoxelBlockyModelCube.new())
	var library := VoxelBlockyLibrary.new()
	library.models = models
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = GROUND
	generator.height = 0.0
	var terrain := VoxelTerrain.new()
	if format != null:
		terrain.format = format
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 64
	terrain.bounds = AABB(Vector3(-64, -32, -64), Vector3(128, 64, 128))
	root.add_child(terrain)
	return terrain


func _load(terrain: VoxelTerrain, box: AABB) -> bool:
	var vt := terrain.get_voxel_tool()
	for i in TIMEOUT_FRAMES:
		if vt.is_area_editable(box):
			return true
		await process_frame
	_check(false, "the terrain did not load")
	return false


## A tree on the ground, over the borders of blocks, beside another one that touches it
func _plant_trees() -> void:
	_tool.value = LEAVES
	_tool.do_box(Vector3i(-3, 4, -3), Vector3i(3, 8, 3))
	_tool.value = TRUNK
	_tool.do_box(Vector3i(0, 0, 0), Vector3i(0, 6, 0))
	_tool.value = OTHER_LEAVES
	_tool.do_box(Vector3i(4, 4, -3), Vector3i(8, 8, 3))


func _make_tree_rules() -> VoxelConnectionRules:
	var rules := VoxelConnectionRules.new()
	rules.set_voxel(TRUNK)
	rules.set_voxel(LEAVES, VoxelConnectionRules.SIDE_ALL, 1)
	rules.set_groups_connected(0, 1, true)
	return rules


## Everything that hangs together and has one of the IDs, with distances
func _find_simple(start: Vector3i, ids: Array[int]) -> Dictionary:
	var distances := {start: 0}
	var queue: Array[Vector3i] = [start]
	while not queue.is_empty():
		var position: Vector3i = queue.pop_front()
		for side in SIDES:
			var next := position + side
			if not distances.has(next) and ids.has(_tool.get_voxel(next)):
				distances[next] = distances[position] + 1
				queue.append(next)
	return distances


func _check_same(result: VoxelConnectionResult, expected: Dictionary, what: String) -> void:
	_check(result.is_finished() and result.get_status() == VoxelConnectionResult.STATUS_FINISHED, what + ": status")
	_check(result.get_voxel_count() == expected.size(), what + ": number of voxels")
	var positions := result.get_positions()
	var distances := result.get_distances()
	var ids := result.get_ids()
	_check(positions.size() == expected.size() and distances.size() == expected.size()
		and ids.size() == expected.size(), what + ": sizes of arrays")
	var box := AABB(positions[0], Vector3.ONE)
	for i in result.get_voxel_count():
		var position := Vector3i(positions[i])
		box = box.merge(AABB(position, Vector3.ONE))
		if (
			expected.get(position, -1) != distances[i] or ids[i] != _tool.get_voxel(position)
			or result.get_position(i) != position or result.get_distance(i) != distances[i]
			or result.get_id(i) != ids[i]
		):
			_check(false, "%s: voxel %d" % [what, i])
			return
	_check(AABB(result.get_box_position(), result.get_box_size()) == box, what + ": box")


## Gets the first code block after a text in a page of the class reference, as an object
func _get_example(page_name: String, after: String) -> Object:
	var path := ProjectSettings.globalize_path("res://../doc/classes/%s.xml" % page_name)
	var page := FileAccess.get_file_as_string(path).replace("\r\n", "\n").get_slice(after, 1)
	var script := GDScript.new()
	script.source_code = page.get_slice("[codeblock]\n", 1).get_slice("[/codeblock]", 0).xml_unescape().dedent()
	if script.source_code.is_empty() or script.reload() != OK:
		_check(false, "the example of %s was not found or has errors" % page_name)
		return null
	return script.new()


func _check_results() -> void:
	var rules := _make_tree_rules()
	var start := Vector3i(0, 0, 0)
	var tree := _find_simple(start, [TRUNK, LEAVES])
	_check(tree.size() > 200, "the tree is too small for a test")
	var result := _tool.find_connected_voxels(start, rules, 1000)
	_check_same(result, tree, "tree")
	_check(result.get_channel() == VoxelBuffer.CHANNEL_TYPE, "wrong channel")

	var near_tree := {}
	for position: Vector3i in tree:
		if tree[position] <= 6:
			near_tree[position] = tree[position]
	_check_same(_tool.find_connected_voxels(start, rules, 1000, NO_SIZE, 6), near_tree, "near part of the tree")

	for distance: int in [1 << 31, 1 << 32, 9223372036854775807, -(1 << 32)]:
		_check_same(_tool.find_connected_voxels(start, rules, 1000, NO_SIZE, distance), tree, "distance %d" % distance)

	result = _tool.find_connected_voxels(start, rules, 100)
	_check(result.get_status() == VoxelConnectionResult.STATUS_LIMIT_VOXEL_COUNT and not result.is_finished()
		and result.get_voxel_count() == 100, "wrong result with too many voxels")
	result = _tool.find_connected_voxels(start, rules, 1000, Vector3i(-1, 8, -1))
	_check(result.get_status() == VoxelConnectionResult.STATUS_LIMIT_SIZE and result.get_box_size().y == 8,
		"wrong result with a small size")
	_check(_tool.find_connected_voxels(start, rules, 1000, Vector3i(7, 9, 7)).is_finished(), "a size that fits failed")
	result = _tool.find_connected_voxels(Vector3i(0, 20, 0), rules, 1000)
	_check(result.get_status() == VoxelConnectionResult.STATUS_START_DOES_NOT_BELONG
		and result.get_voxel_count() == 0 and result.get_positions().is_empty() and result.get_distances().is_empty()
		and result.get_ids().is_empty() and result.get_box_size() == Vector3i(), "wrong result when starting in air")

	# The ground goes on where nothing is loaded
	rules.set_voxel(GROUND)
	result = _tool.find_connected_voxels(Vector3i(0, -1, 0), rules, 10000000)
	_check(result.get_status() == VoxelConnectionResult.STATUS_NOT_LOADED and result.get_voxel_count() > 0,
		"wrong result where the terrain is not loaded")

	# The channel of the tool is used
	_tool.channel = VoxelBuffer.CHANNEL_DATA6
	result = _tool.find_connected_voxels(start, rules, 1000)
	_check(result.get_status() == VoxelConnectionResult.STATUS_START_DOES_NOT_BELONG, "another channel was searched")
	_tool.channel = VoxelBuffer.CHANNEL_TYPE


func _check_examples() -> void:
	var tree := _find_simple(Vector3i(), [TRUNK, LEAVES])
	var example := _get_example("VoxelConnectionRules", "<description>")
	if example != null:
		var rules: VoxelConnectionRules = example.make_tree_rules(TRUNK, LEAVES, OTHER_LEAVES)
		_check_same(_tool.find_connected_voxels(Vector3i(), rules, 1000), tree, "example of the rules")
	example = _get_example("VoxelToolTerrain", '<method name="find_connected_voxels"')
	if example != null:
		var found: Array[Vector3i] = example.find_tree(_terrain, Vector3i(), _make_tree_rules())
		_check(found.size() == tree.size(), "the example found a wrong number of voxels")
		for i in found.size():
			_check(tree.has(found[i]) and (i == 0 or tree[found[i]] >= tree[found[i - 1]]), "wrong voxel in the example")
		_check(example.find_tree(_terrain, Vector3i(0, 20, 0), _make_tree_rules()).is_empty(), "found a tree in the air")


func _check_callbacks() -> void:
	var rules := _make_tree_rules()
	var tree := _find_simple(Vector3i(), [TRUNK, LEAVES])

	# Arguments are right, and only the trunk is left if leaves are refused
	var only_trunk := func(from: Vector3i, from_id: int, to: Vector3i, to_id: int) -> bool:
		_call_count += 1
		_check((to - from).length_squared() == 1 and _tool.get_voxel(from) == from_id and _tool.get_voxel(to) == to_id,
			"wrong arguments of the callback")
		return to_id == TRUNK
	_call_count = 0
	_check_same(_tool.find_connected_voxels(Vector3i(), rules, 1000, NO_SIZE, -1, only_trunk),
		_find_simple(Vector3i(), [TRUNK]), "trunk")
	_check(_call_count > 7, "the callback was not called")

	# Changes the rules, and searches again
	var changes_rules := func(_from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> bool:
		rules.clear()
		_tool.find_connected_voxels(Vector3i(), _make_tree_rules(), 1000)
		return true
	_check_same(_tool.find_connected_voxels(Vector3i(), rules, 1000, NO_SIZE, -1, changes_rules), tree, "changed rules")
	_check(not rules.has_voxel(TRUNK), "the rules were not cleared")
	rules = _make_tree_rules()

	# Removes each voxel as soon as it is found. Blocks are only read once, and not all before the first edit.
	_call_count = 0
	var edits := func(from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> bool:
		_call_count += 1
		_tool.value = 0
		_tool.do_point(from)
		return true
	var result := _tool.find_connected_voxels(Vector3i(), rules, 1000, NO_SIZE, -1, edits)
	_check(result.is_finished() and result.get_voxel_count() > 1 and result.get_voxel_count() <= tree.size(),
		"wrong result with a callback that edits")
	_check(_tool.get_voxel(Vector3i()) == 0, "the callback did not edit")
	_plant_trees()
	_check_same(_tool.find_connected_voxels(Vector3i(), rules, 1000), tree, "tree after edits")


func _check_failed_callbacks() -> void:
	var rules := _make_tree_rules()
	var failing: Array[Callable] = [
		func(_from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> void: pass,
		func(_from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> int: return 1,
		# Wrong number of arguments. With "-> bool", Godot would give `false` instead of nothing.
		func(): return true,
	]
	for i in failing.size():
		var result := _tool.find_connected_voxels(Vector3i(), rules, 1000, NO_SIZE, -1, failing[i])
		_check(result.get_status() == VoxelConnectionResult.STATUS_CALLBACK_FAILED and result.get_voxel_count() == 1,
			"callback %d did not fail" % i)


## The object of the callback is gone at the second call
func _check_freed_callback() -> void:
	var owner := CallbackOwner.new()
	var result := _tool.find_connected_voxels(Vector3i(), _make_tree_rules(), 1000, NO_SIZE, -1, owner.get_callback())
	_check(not is_instance_valid(owner), "the callback did not free its object")
	_check(result.get_status() == VoxelConnectionResult.STATUS_CALLBACK_FAILED and result.get_voxel_count() == 2,
		"wrong result with a callback whose object is freed")


func _check_freed_terrain() -> void:
	var terrain := _create_terrain()
	if not await _load(terrain, AABB(Vector3(-16, -16, -16), Vector3(32, 32, 32))):
		return
	# Only the variable holds the tool, so the callback frees it while its function runs
	var state := {"tool": terrain.get_voxel_tool(), "terrain": terrain, "rules": VoxelConnectionRules.new()}
	state.tool.channel = VoxelBuffer.CHANNEL_TYPE
	state.tool.value = TRUNK
	state.tool.do_box(Vector3i(3, 3, 3), Vector3i(7, 7, 7))
	state.rules.set_voxel(TRUNK)
	var tool_ref: WeakRef = weakref(state.tool)
	var frees := func(_from: Vector3i, _from_id: int, _to: Vector3i, _to_id: int) -> bool:
		if is_instance_valid(state.terrain):
			state.erase("tool")
			state.erase("rules")
			state.terrain.free()
		return true
	var result: VoxelConnectionResult = state.tool.find_connected_voxels(
		Vector3i(5, 5, 5), state.rules, 1000, NO_SIZE, -1, frees)
	_check(not is_instance_valid(terrain), "the callback did not free the terrain")
	_check(tool_ref.get_ref() == null, "the callback did not free the tool")
	_check(result.is_finished() and result.get_voxel_count() == 125, "wrong result with a freed terrain")


func _check_changes(expected_count: int, what: String) -> void:
	_check(_change_count == expected_count,
		"`changed` was emitted %d times instead of %d: %s" % [_change_count, expected_count, what])
	_change_count = 0


func _check_rules() -> void:
	var rules := VoxelConnectionRules.new()
	rules.changed.connect(func() -> void: _change_count += 1)
	_check(not rules.has_voxel(0) and rules.get_voxel_sides(0) == 0 and rules.get_voxel_group(0) == 0,
		"new rules have a voxel")
	_check(rules.are_groups_connected(31, 31) and not rules.are_groups_connected(0, 31), "wrong groups at first")
	rules.clear()
	rules.remove_voxel(5)
	rules.set_voxels([])
	rules.set_groups_connected(3, 3, true)
	rules.set_groups_connected(3, 4, false)
	_check_changes(0, "nothing")
	var sides := VoxelConnectionRules.SIDE_NEGATIVE_Y | VoxelConnectionRules.SIDE_POSITIVE_Y
	for i in 2:
		rules.set_voxel(65535, sides, 31)
		_check_changes(1 - i, "a voxel")
		rules.set_voxels([7, 300, 7, 0])
		_check_changes(1 - i, "several voxels")
		rules.set_groups_connected(31, 0, true)
		_check_changes(1 - i, "connecting groups")
		rules.set_groups_connected(2, 2, false)
		_check_changes(1 - i, "disconnecting a group")
	var path := "user://connection_rules_test.tres"
	_check(ResourceSaver.save(rules, path) == OK, "the rules could not be saved")
	var loaded: VoxelConnectionRules = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	DirAccess.remove_absolute(path)
	for r: VoxelConnectionRules in [rules, loaded, rules.duplicate()]:
		_check(r.has_voxel(65535) and r.get_voxel_sides(65535) == sides and r.get_voxel_group(65535) == 31,
			"the highest ID is wrong")
		for id: int in [0, 7, 300]:
			_check(r.has_voxel(id) and r.get_voxel_sides(id) == VoxelConnectionRules.SIDE_ALL
				and r.get_voxel_group(id) == 0, "ID %d is wrong" % id)
		_check(not r.has_voxel(1) and not r.has_voxel(65534), "there is an ID too much")
		_check(r.are_groups_connected(0, 31) and r.are_groups_connected(31, 0) and not r.are_groups_connected(2, 2)
			and r.are_groups_connected(1, 1) and not r.are_groups_connected(0, 1), "groups are wrong")
	rules.remove_voxel(7)
	_check_changes(1, "removing a voxel")
	_check(not rules.has_voxel(7) and rules.has_voxel(300) and loaded.has_voxel(7), "a voxel was not removed")

	print("Errors from here are expected")
	for id: int in [-1, 65536, 1 << 32]:
		rules.set_voxel(id)
		rules.remove_voxel(id)
		_check(not rules.has_voxel(id), "an ID that is not valid belongs")
	rules.set_voxels([1, 2, 65536])
	rules.set_voxels([1, -1])
	rules.call("set_voxel", 1, 64)
	rules.call("set_voxel", 1, -1)
	rules.set_voxel(1, VoxelConnectionRules.SIDE_ALL, 32)
	rules.set_voxel(1, VoxelConnectionRules.SIDE_ALL, -1)
	rules.set_groups_connected(0, 32, true)
	rules.set_groups_connected(-1, 0, true)
	_check_changes(0, "values that are not valid")
	_check(not rules.has_voxel(1), "values that are not valid changed something")

	for data: Array in [[2, 1, 63, 0], [1, 1, 63], [1, 1, 64, 0], [1, 1, 63, 32], [1, 65536, 63, 0], [1, -1, 63, 0],
			[1, 5, 63, 0, 5, 63, 0]]:
		var damaged := VoxelConnectionRules.new()
		damaged.set("_voxel_data", PackedInt32Array(data))
		_check(damaged.get("_voxel_data").is_empty(), "damaged data was loaded: %s" % [data])
	var one_direction := PackedInt32Array()
	for group in 32:
		one_direction.append(1 << group)
	one_direction[3] |= 1
	for data: PackedInt32Array in [PackedInt32Array([1]), one_direction]:
		var damaged := VoxelConnectionRules.new()
		damaged.set("_group_data", data)
		_check(damaged.get("_group_data").is_empty(), "damaged groups were loaded")
	rules.clear()
	_check_changes(1, "clearing")
	_check(not rules.has_voxel(300) and not rules.are_groups_connected(0, 31) and rules.are_groups_connected(2, 2),
		"the rules were not cleared")


func _check_wrong_calls() -> void:
	var rules := _make_tree_rules()
	var start := Vector3i()
	_check(_tool.find_connected_voxels(start, null, 10) == null, "no rules")
	_check(_tool.find_connected_voxels(start, rules, 0) == null, "no voxels")
	_check(_tool.find_connected_voxels(start, rules, -1) == null, "negative number of voxels")
	_check(_tool.find_connected_voxels(start, rules, 16777217) == null, "too many voxels")
	_check(_tool.find_connected_voxels(start, rules, (1 << 32) + 10) == null, "more voxels than 32 bits can tell")
	for axis in 3:
		var size := NO_SIZE
		size[axis] = 0
		_check(_tool.find_connected_voxels(start, rules, 10, size) == null, "size of 0")
	_check(_tool.find_connected_voxels(start, rules, 10, NO_SIZE, -1, Callable(self, "not_there")) == null,
		"a callback that does not exist")
	var result := _tool.find_connected_voxels(start, rules, 10)
	_check(result.get_position(10) == Vector3i() and result.get_distance(-1) == 0 and result.get_id(10) == 0,
		"wrong values for an index out of range")

	var format := VoxelFormat.new()
	format.set_channel_depth(VoxelBuffer.CHANNEL_COLOR, VoxelBuffer.DEPTH_32_BIT)
	var deep_tool: VoxelToolTerrain = _create_terrain(format).get_voxel_tool()
	deep_tool.channel = VoxelBuffer.CHANNEL_COLOR
	_check(deep_tool.find_connected_voxels(start, rules, 10) == null, "32 bit channel")


func _run() -> void:
	_terrain = _create_terrain()
	_tool = _terrain.get_voxel_tool()
	_tool.channel = VoxelBuffer.CHANNEL_TYPE
	# Nothing is loaded without a viewer
	_check(_tool.find_connected_voxels(Vector3i(), _make_tree_rules(), 10).get_status()
		== VoxelConnectionResult.STATUS_NOT_LOADED, "wrong result before loading")
	var viewer := VoxelViewer.new()
	viewer.view_distance = 32
	root.add_child(viewer)
	if await _load(_terrain, AABB(Vector3(-16, -16, -16), Vector3(32, 32, 32))):
		_plant_trees()
		_check_results()
		_check_examples()
		_check_callbacks()
		await _check_freed_terrain()
		_check_rules()
		_check_failed_callbacks()
		_check_freed_callback()
		_check_wrong_calls()

	if _failed:
		quit(1)
		return
	print("Connected voxels test passed")
	quit(0)
