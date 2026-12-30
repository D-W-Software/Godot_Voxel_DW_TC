extends SceneTree
## Tests VoxelPathTable from a script (fork addition, see FORK.md): the example of the class reference, that `changed`
## is only emitted when something changed, and saving. Exits with 1 if anything is wrong. It prints some errors on
## purpose, for values that are not valid.
##   godot --headless --path project -s res://tests/path_table.gd

const DOC_PATH := "res://../doc/classes/VoxelPathTable.xml"

var _failed := false
var _table := VoxelPathTable.new()
var _change_count := 0


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL: ", what)


## Gets the first code block of the class reference
func _get_example() -> String:
	var page := FileAccess.get_file_as_string(ProjectSettings.globalize_path(DOC_PATH)).replace("\r\n", "\n")
	if not page.contains("[codeblock]\n"):
		return ""
	return page.get_slice("[codeblock]\n", 1).get_slice("[/codeblock]", 0).xml_unescape().dedent()


func _check_example() -> void:
	var script := GDScript.new()
	script.source_code = _get_example()
	if script.source_code.is_empty() or script.reload() != OK:
		_check(false, "the example was not found or has errors")
		return
	var table: VoxelPathTable = script.new().create_path_table()
	var ids := script.get_script_constant_map()
	var kinds := {
		"DIRT_PATH": VoxelPathTable.KIND_AUTO,
		"LADDER": VoxelPathTable.KIND_CLIMBABLE,
		"FENCE": VoxelPathTable.KIND_CLOSED,
		"DOOR": VoxelPathTable.KIND_CLOSED,
		"CACTUS": VoxelPathTable.KIND_AUTO,
		"LAVA": VoxelPathTable.KIND_FORBIDDEN,
	}
	for voxel_name: String in kinds:
		var id: int = ids[voxel_name]
		_check(table.get_voxel_kind(id) == kinds[voxel_name], "wrong kind in the example: " + voxel_name)
		_check(table.get_voxel_cost(id) == (0.5 if voxel_name == "DIRT_PATH" else 1.0),
			"wrong cost in the example: " + voxel_name)
		_check(table.get_voxel_group(id) == (1 if voxel_name == "DOOR" else 0),
			"wrong group in the example: " + voxel_name)
		_check(table.get_voxel_nearby_cost(id) == (4.0 if voxel_name == "CACTUS" else 0.0),
			"wrong nearby cost in the example: " + voxel_name)


## Checks how many times `changed` was emitted since the last call
func _check_changes(expected_count: int, what: String) -> void:
	_check(_change_count == expected_count,
		"`changed` was emitted %d times instead of %d: %s" % [_change_count, expected_count, what])
	_change_count = 0


func _check_signal() -> void:
	_table.changed.connect(func() -> void: _change_count += 1)
	_table.clear()
	_check_changes(0, "clearing an empty table")
	_table.set_voxel_kind(3, VoxelPathTable.KIND_AUTO)
	_table.set_voxel_cost(3, 1.0)
	_table.set_voxel_group(3, 0)
	_table.set_voxel_nearby_cost(3, 0.0)
	_table.collision_mask = 0xffffffff
	_table.set("_voxel_data", PackedInt32Array())
	_check_changes(0, "setting the default values")

	# Once for a new value, and not again for the same
	for i in 2:
		var count := 1 if i == 0 else 0
		_table.set_voxel_kind(3, VoxelPathTable.KIND_SOLID)
		_check_changes(count, "kind")
		_table.set_voxel_cost(3, 0.3)
		_check_changes(count, "cost")
		_table.set_voxel_group(3, 31)
		_check_changes(count, "group")
		_table.set_voxel_nearby_cost(3, 0.7)
		_check_changes(count, "nearby cost")
		_table.collision_mask = 6
		_check_changes(count, "collision mask")
	_table.set_voxel_cost(3, 0.30001)
	_check_changes(0, "a cost that is rounded to the same value")
	_table.set("_voxel_data", _table.get("_voxel_data"))
	_check_changes(0, "setting the same data")

	# Prints errors
	for id: int in [-1, 65536, 1 << 32]:
		_table.set_voxel_kind(id, VoxelPathTable.KIND_SOLID)
		_table.set_voxel_cost(id, 2.0)
		_table.set_voxel_group(id, 2)
		_table.set_voxel_nearby_cost(id, 2.0)
	_table.call("set_voxel_kind", 3, 7)
	for cost: float in [-1.0, 100.01, NAN, INF]:
		_table.set_voxel_cost(3, cost)
		_table.set_voxel_nearby_cost(3, cost)
	_table.set_voxel_cost(3, 0.0)
	_table.set_voxel_group(3, 32)
	_check_changes(0, "values that are not valid")
	_check(
		_table.get_voxel_kind(3) == VoxelPathTable.KIND_SOLID and _table.get_voxel_cost(3) == 0.3
			and _table.get_voxel_group(3) == 31 and _table.get_voxel_nearby_cost(3) == 0.7,
		"values that are not valid changed something")


func _check_saving() -> void:
	var path := "user://path_table_test.tres"
	_check(ResourceSaver.save(_table, path) == OK, "the table could not be saved")
	var loaded: VoxelPathTable = ResourceLoader.load(path, "", ResourceLoader.CACHE_MODE_IGNORE)
	_check(loaded != null and loaded != _table, "the table could not be loaded")
	if loaded != null:
		_check(loaded.collision_mask == 6 and loaded.get("_voxel_data") == _table.get("_voxel_data"),
			"the loaded table is not the same")
		_check(loaded.get_voxel_kind(3) == VoxelPathTable.KIND_SOLID and loaded.get_voxel_cost(3) == 0.3,
			"the loaded table has other values")
	DirAccess.remove_absolute(ProjectSettings.globalize_path(path))


func _run() -> void:
	_check_example()
	_check_signal()
	_check_saving()

	_table.clear()
	_check_changes(1, "clearing")
	_check(_table.get_voxel_kind(3) == VoxelPathTable.KIND_AUTO, "the table was not cleared")
	_check(_table.collision_mask == 6, "clearing changed the collision mask")

	# Only in files, not shown in the inspector
	for property in _table.get_property_list():
		if property.name == "_voxel_data":
			_check(property.usage == PROPERTY_USAGE_STORAGE, "wrong usage of `_voxel_data`")

	if _failed:
		quit(1)
		return
	print("Path table test passed")
	quit(0)
