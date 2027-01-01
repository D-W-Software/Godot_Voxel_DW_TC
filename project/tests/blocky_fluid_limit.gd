extends SceneTree
## Tests that a blocky library with more than 255 fluids prints an error for each model that can't be used, draws nothing
## for them, and still draws the other fluids (fork addition, see FORK.md). Exits with 1 if anything is wrong. It prints
## errors on purpose.
##   godot --headless --path project -s res://tests/blocky_fluid_limit.gd

const MAX_FLUIDS := 255
const LEVELS: Array[int] = [0, 3]
const TOP_HEIGHT := 0.9375


class ErrorLogger extends Logger:
	var _mutex := Mutex.new()
	var _messages: Array[String] = []

	func _log_error(_function: String, _file: String, _line: int, code: String, rationale: String, _editor: bool,
			type: int, _backtraces: Array[ScriptBacktrace]) -> void:
		if type == ERROR_TYPE_WARNING:
			return
		_mutex.lock()
		_messages.append(code + rationale)
		_mutex.unlock()

	func take_messages() -> Array[String]:
		_mutex.lock()
		var messages := _messages
		_messages = []
		_mutex.unlock()
		return messages


var _failed := false
var _errors := ErrorLogger.new()


func _initialize() -> void:
	OS.add_logger(_errors)
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", what)


## Makes a library where models 2 * i and 2 * i + 1 are the levels of fluid i
func _make_library(fluid_count: int, with_types: bool) -> VoxelBlockyLibraryBase:
	var models: Array[VoxelBlockyModel] = []
	for i in fluid_count:
		var fluid := VoxelBlockyFluid.new()
		for level in LEVELS:
			var model := VoxelBlockyModelFluid.new()
			model.fluid = fluid
			model.level = level
			models.append(model)
	if not with_types:
		var library := VoxelBlockyLibrary.new()
		library.models = models
		return library
	var types: Array[VoxelBlockyType] = []
	for i in models.size():
		var type := VoxelBlockyType.new()
		type.unique_name = "type_%d" % i
		type.base_model = models[i]
		types.append(type)
	var type_library := VoxelBlockyTypeLibrary.new()
	type_library.types = types
	return type_library


## Gets the height of what is drawn for one voxel, or 0 if there is nothing
func _get_height(library: VoxelBlockyLibraryBase, id: int) -> float:
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var voxels := VoxelBuffer.new()
	voxels.create(3, 3, 3)
	voxels.fill(65535, VoxelBuffer.CHANNEL_TYPE) # Not in the library, so it is like air
	voxels.set_voxel(id, 1, 1, 1, VoxelBuffer.CHANNEL_TYPE)
	var mesh := mesher.build_mesh(voxels, [])
	return mesh.get_aabb().end.y if mesh != null and mesh.get_surface_count() > 0 else 0.0


func _check_library(with_types: bool) -> void:
	var kind := "types" if with_types else "models"
	var library := _make_library(MAX_FLUIDS, with_types)
	library.bake()
	var messages := _errors.take_messages()
	_check(messages.is_empty(), "%d fluids with %s cause errors: %s" % [MAX_FLUIDS, kind, messages])

	library = _make_library(MAX_FLUIDS + 1, with_types)
	library.bake()
	messages = _errors.take_messages()
	_check(messages.size() == LEVELS.size(), "%d errors with %s: %s" % [messages.size(), kind, messages])
	for message in messages:
		_check(message.contains("maximum") and message.contains("fluids") and message.contains(str(MAX_FLUIDS)),
			"wrong error with %s: %s" % [kind, message])

	for fluid_index: int in [0, MAX_FLUIDS - 1]:
		var height := _get_height(library, 2 * fluid_index + 1)
		_check(is_equal_approx(height, TOP_HEIGHT), "fluid %d with %s has height %f" % [fluid_index, kind, height])
	for id: int in [2 * MAX_FLUIDS, 2 * MAX_FLUIDS + 1]:
		_check(_get_height(library, id) == 0.0, "model %d with %s is drawn" % [id, kind])
	messages = _errors.take_messages()
	_check(messages.is_empty(), "drawing with %s causes errors: %s" % [kind, messages])


func _run() -> void:
	_check_library(false)
	_check_library(true)
	if _failed:
		print("Blocky fluid limit test failed")
	else:
		print("Blocky fluid limit test passed")
	quit(1 if _failed else 0)
