extends SceneTree
## Compares VoxelToolTerrain.get_top_voxels (fork addition, see FORK.md) with the fastest scripts that do the same with
## other functions: the highest matching voxel of each of 64 x 64 columns of 256 voxels, in hills with caves. Prints the
## median time of each way and how many times slower it is than the function. Checks no times. Exits with 1 if a result
## differs from the others. Also compares ways to read the light at many points.
##   godot --headless --path project -s res://tests/area_reads_bench.gd [-- --samples=N] [--uncompressed] [--offset=N]
##   [--part=top_voxels|lights]

const TIME_LIMIT_MSEC := 240000
const COLUMNS := 64
const HEIGHT := 256
const MIN_Y := -128
## The world is larger than the area, so the area can start inside of blocks
const WORLD_COLUMNS := 96

## The slow scripts are so far off that fewer samples are enough
const SLOW_SAMPLE_COUNT := 3

const GRASS := 1
const DIRT := 2
const STONE := 3
const ORE := 4
const FLOWER := 5
const TALL_GRASS := 6

const NOT_FOUND := -2147483647

## IDs that no voxel has are added to searches for more IDs, as in games with many kinds of blocks: this one and every
## third one after it
const FIRST_ABSENT_ID := 10
const ABSENT_ID_STEP := 3


class HillsGenerator extends VoxelGeneratorScript:
	var _hills := FastNoiseLite.new()
	var _caves := FastNoiseLite.new()
	var _ore := FastNoiseLite.new()
	var _compressed: bool

	func _init(compressed: bool) -> void:
		_compressed = compressed
		_hills.seed = 11
		_hills.frequency = 1.0 / 96.0
		_caves.seed = 12
		_caves.frequency = 1.0 / 48.0
		_caves.fractal_octaves = 2
		_ore.seed = 13
		_ore.frequency = 1.0 / 8.0
		_ore.fractal_octaves = 1

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		var size := buffer.get_size()
		for z in size.z:
			for x in size.x:
				var wx := origin.x + x
				var wz := origin.z + z
				var height := int(60.0 * _hills.get_noise_2d(wx, wz))
				for y in mini(size.y, height - origin.y + 2):
					var wy := origin.y + y
					if wy == height + 1:
						# Plants on some of the grass
						var plant := hash(Vector2i(wx, wz)) % 16
						if plant < 2 and absf(_caves.get_noise_3d(wx, height, wz)) >= 0.06:
							buffer.set_voxel(FLOWER + plant, x, y, z, VoxelBuffer.CHANNEL_TYPE)
						continue
					# Tunnels, some of them open to the sky
					if absf(_caves.get_noise_3d(wx, wy, wz)) < 0.06:
						continue
					var id := STONE
					if wy == height:
						id = GRASS
					elif wy > height - 4:
						id = DIRT
					elif _ore.get_noise_3d(wx, wy, wz) > 0.75:
						id = ORE
					buffer.set_voxel(id, x, y, z, VoxelBuffer.CHANNEL_TYPE)
		if _compressed:
			buffer.compress_uniform_channels()


var _sample_count := 15
var _compressed := true
var _offset := 0
## "top_voxels" or "lights" to run only that part
var _part := ""
var _failed := false

var _tool: VoxelTool
var _origin: Vector3i
var _size := Vector3i(COLUMNS, HEIGHT, COLUMNS)
## 0 with 8 bits per voxel, 1 with 16 bits
var _depth_shift := 0
## Made once, so scripts don't have to do it in each call
var _buffer := VoxelBuffer.new()
var _nothing_found := PackedInt32Array()
## 1 for each ID that is searched, 0 for others. Made once for each search and not measured, as if scripts kept it.
var _map := PackedInt32Array()


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--samples="):
			_sample_count = int(arg.get_slice("=", 1))
		elif arg == "--uncompressed":
			_compressed = false
		elif arg.begins_with("--offset="):
			_offset = clampi(int(arg.get_slice("=", 1)), 0, WORLD_COLUMNS - COLUMNS)
		elif arg.begins_with("--part="):
			_part = arg.get_slice("=", 1)
	_run.call_deferred()


## The simplest way: one call for each voxel
func _find_with_get_voxel(_ids: PackedInt32Array) -> PackedInt32Array:
	var vt := _tool
	var map := _map
	var result := _nothing_found.duplicate()
	var top := _origin.y + _size.y - 1
	var i := 0
	for z in range(_origin.z, _origin.z + _size.z):
		for x in range(_origin.x, _origin.x + _size.x):
			for y in range(top, _origin.y - 1, -1):
				var id := vt.get_voxel(Vector3i(x, y, z))
				if map[id]:
					result[i] = y
					result[i + 1] = id
					break
			i += 2
	return result


func _copy_bytes() -> PackedByteArray:
	_tool.copy(_origin, _buffer, 1 << VoxelBuffer.CHANNEL_TYPE, false)
	return _buffer.get_channel_as_byte_array(VoxelBuffer.CHANNEL_TYPE)


## A copy of the area, and a loop over its bytes. No voxel of the terrain has an ID above 255, so none of the scripts
## looks at the higher bytes. A script for any ID would be slower.
func _find_with_byte_loop(_ids: PackedInt32Array) -> PackedInt32Array:
	var result := _nothing_found.duplicate()
	var bytes := _copy_bytes()
	var map := _map
	var step := 1 << _depth_shift
	var stride := _size.y << _depth_shift
	var bottom := 0
	for i in range(0, result.size(), 2):
		var j := bottom + stride - step
		while j >= bottom:
			if map[bytes[j]]:
				result[i] = _origin.y + ((j - bottom) >> _depth_shift)
				result[i + 1] = bytes[j]
				break
			j -= step
		bottom += stride
	return result


## A copy of the area, searched by PackedByteArray.rfind, once for each ID. Each match gives the result of a column, and
## columns without a match are skipped without running a line of script. Works for IDs from 1 to 255: the higher byte of
## each voxel is always 0.
func _find_with_rfind(ids: PackedInt32Array) -> PackedInt32Array:
	var result := _nothing_found.duplicate()
	var bytes := _copy_bytes()
	var stride := _size.y << _depth_shift
	var bottom_y := _origin.y
	var depth_shift := _depth_shift
	for id in ids:
		var i := bytes.rfind(id)
		while i >= 0:
			@warning_ignore("integer_division")
			var column := i / stride
			var start := column * stride
			var y := bottom_y + ((i - start) >> depth_shift)
			if y > result[2 * column]:
				result[2 * column] = y
				result[2 * column + 1] = id
			if column == 0:
				break
			i = bytes.rfind(id, start - 1)
	return result


## The same, but VoxelBuffer.remap_values turns all IDs into one first, so it takes one search
func _find_with_remap(_ids: PackedInt32Array) -> PackedInt32Array:
	var result := _nothing_found.duplicate()
	var ids_bytes := _copy_bytes()
	_buffer.remap_values(VoxelBuffer.CHANNEL_TYPE, _map)
	var bytes := _buffer.get_channel_as_byte_array(VoxelBuffer.CHANNEL_TYPE)
	var stride := _size.y << _depth_shift
	var bottom_y := _origin.y
	var depth_shift := _depth_shift
	var i := bytes.rfind(1)
	while i >= 0:
		@warning_ignore("integer_division")
		var column := i / stride
		var start := column * stride
		result[2 * column] = bottom_y + ((i - start) >> depth_shift)
		result[2 * column + 1] = ids_bytes[i]
		if column == 0:
			break
		i = bytes.rfind(1, start - 1)
	return result


## The same in layers from the top down, so what is below the last result is not copied
func _find_in_layers(ids: PackedInt32Array, layer_height: int) -> PackedInt32Array:
	var result := _nothing_found.duplicate()
	var map := _map
	var remapped := ids.size() > 1
	var searched_id := 1 if remapped else ids[0]
	var buffer: VoxelBuffer = _layer_buffers[layer_height]
	var stride := layer_height << _depth_shift
	var depth_shift := _depth_shift
	var tool := _tool
	@warning_ignore("integer_division")
	var remaining := result.size() / 2
	var bottom_y := _origin.y + _size.y
	while remaining > 0 and bottom_y > _origin.y:
		bottom_y -= layer_height
		tool.copy(Vector3i(_origin.x, bottom_y, _origin.z), buffer, 1 << VoxelBuffer.CHANNEL_TYPE, false)
		var bytes := buffer.get_channel_as_byte_array(VoxelBuffer.CHANNEL_TYPE)
		var ids_bytes := bytes
		if remapped:
			buffer.remap_values(VoxelBuffer.CHANNEL_TYPE, map)
			bytes = buffer.get_channel_as_byte_array(VoxelBuffer.CHANNEL_TYPE)
		var i := bytes.rfind(searched_id)
		while i >= 0:
			@warning_ignore("integer_division")
			var column := i / stride
			var start := column * stride
			if result[2 * column] == NOT_FOUND:
				result[2 * column] = bottom_y + ((i - start) >> depth_shift)
				result[2 * column + 1] = ids_bytes[i]
				remaining -= 1
			if column == 0:
				break
			i = bytes.rfind(searched_id, start - 1)
	return result

var _layer_buffers := {}


func _find_in_layers_16(ids: PackedInt32Array) -> PackedInt32Array:
	return _find_in_layers(ids, 16)


func _find_in_layers_32(ids: PackedInt32Array) -> PackedInt32Array:
	return _find_in_layers(ids, 32)


func _find_in_layers_64(ids: PackedInt32Array) -> PackedInt32Array:
	return _find_in_layers(ids, 64)


func _find_in_layers_128(ids: PackedInt32Array) -> PackedInt32Array:
	return _find_in_layers(ids, 128)


func _find_with_function(ids: PackedInt32Array) -> PackedInt32Array:
	return _tool.get_top_voxels(_origin, _size, ids)


func _create_terrain(depth: int) -> VoxelTerrain:
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new()]
	for i in TALL_GRASS:
		library.add_model(VoxelBlockyModelCube.new())
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var format := VoxelFormat.new()
	format.set_channel_depth(VoxelBuffer.CHANNEL_TYPE, depth)
	var terrain := VoxelTerrain.new()
	terrain.format = format
	terrain.mesher = mesher
	terrain.generator = HillsGenerator.new(_compressed)
	terrain.generate_collisions = false
	terrain.max_view_distance = 256
	@warning_ignore("integer_division")
	terrain.bounds = AABB(
		Vector3(-WORLD_COLUMNS / 2, MIN_Y, -WORLD_COLUMNS / 2), Vector3(WORLD_COLUMNS, HEIGHT, WORLD_COLUMNS))
	return terrain


func _get_absent_ids(count: int) -> Array:
	return range(FIRST_ABSENT_ID, FIRST_ABSENT_ID + count * ABSENT_ID_STEP, ABSENT_ID_STEP)


## What is searched. In "solid" and "ground" every column has a match, far above the bottom. "ore" is only in the ground,
## and not in each column. "absent" is nowhere, so everything has to be read.
func _get_searches() -> Dictionary:
	# All but air and plants
	var solid := range(1, 200 if _depth_shift == 0 else 4000)
	solid.erase(FLOWER)
	solid.erase(TALL_GRASS)
	return {
		"solid": solid,
		"ground": [GRASS, DIRT, STONE, ORE],
		"ground and 4 absent": [GRASS, DIRT, STONE, ORE] + _get_absent_ids(4),
		"grass": [GRASS],
		"ore": [ORE],
		"ore and 7 absent": [ORE] + _get_absent_ids(7),
		"ore and 79 absent": [ORE] + _get_absent_ids(79),
		"absent": _get_absent_ids(1),
		"8 absent": _get_absent_ids(8),
		"80 absent": _get_absent_ids(80),
	}


func _get_median(times: PackedFloat64Array) -> float:
	var sorted := times.duplicate()
	sorted.sort()
	@warning_ignore("integer_division")
	return sorted[sorted.size() / 2]


func _run() -> void:
	var viewer := VoxelViewer.new()
	viewer.view_distance = 256
	root.add_child(viewer)

	_nothing_found.resize(2 * COLUMNS * COLUMNS)
	for i in range(0, _nothing_found.size(), 2):
		_nothing_found[i] = NOT_FOUND
		_nothing_found[i + 1] = -1
	_buffer.create(_size.x, _size.y, _size.z)
	for layer_height in [16, 32, 64, 128]:
		_layer_buffers[layer_height] = VoxelBuffer.new()
		_layer_buffers[layer_height].create(_size.x, layer_height, _size.z)

	var ways := {}
	if ClassDB.class_has_method("VoxelToolTerrain", "get_top_voxels"):
		ways["get_top_voxels"] = _find_with_function
	ways["get_voxel"] = _find_with_get_voxel
	ways["copy, byte loop"] = _find_with_byte_loop
	ways["copy, rfind"] = _find_with_rfind
	ways["copy, remap_values, rfind"] = _find_with_remap
	ways["layers of 16, rfind"] = _find_in_layers_16
	ways["layers of 32, rfind"] = _find_in_layers_32
	ways["layers of 64, rfind"] = _find_in_layers_64
	ways["layers of 128, rfind"] = _find_in_layers_128

	@warning_ignore("integer_division")
	_origin = Vector3i(-WORLD_COLUMNS / 2 + _offset, MIN_Y, -WORLD_COLUMNS / 2 + _offset)

	for depth: int in [VoxelBuffer.DEPTH_8_BIT, VoxelBuffer.DEPTH_16_BIT] if _part != "lights" else []:
		_depth_shift = 0 if depth == VoxelBuffer.DEPTH_8_BIT else 1
		var terrain := _create_terrain(depth)
		root.add_child(terrain)
		_tool = terrain.get_voxel_tool()
		_tool.channel = VoxelBuffer.CHANNEL_TYPE
		var start_msec := Time.get_ticks_msec()
		while (not _tool.is_area_editable(terrain.bounds)
				or VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"] > 0):
			if Time.get_ticks_msec() - start_msec > TIME_LIMIT_MSEC:
				printerr("FAIL: the terrain did not load")
				quit(1)
				return
			await process_frame
		var searches := _get_searches()
		for search_name: String in searches:
			_measure("%d bit, %s" % [8 << _depth_shift, search_name], searches[search_name], ways)
		_tool = null
		terrain.free()

	if _part != "top_voxels" and not _failed:
		await _run_lights()
	print("Area reads benchmark finished" if not _failed else "FAIL: results differ")
	quit(1 if _failed else 0)


func _measure(title: String, ids: PackedInt32Array, ways: Dictionary) -> void:
	# Only searching for each ID makes no sense with many
	ways = ways.duplicate()
	if ids.size() > 8:
		ways.erase("copy, rfind")

	_map.clear()
	_map.resize(256 if _depth_shift == 0 else 65536)
	for id in ids:
		_map[id] = 1

	# Results are compared first. This also warms up.
	var expected := _find_with_get_voxel(ids)
	for way: String in ways:
		if ways[way].call(ids) != expected:
			printerr("FAIL: %s: the result of \"%s\" differs" % [title, way])
			_failed = true

	# Ways take turns, so a disturbance affects all of them
	var times := {}
	for way: String in ways:
		times[way] = PackedFloat64Array()
	for sample in _sample_count:
		for way: String in ways:
			var is_slow := way == "get_voxel" or way == "copy, byte loop"
			if is_slow and sample >= SLOW_SAMPLE_COUNT:
				continue
			var function: Callable = ways[way]
			var repeat_count := 1
			if way == "get_top_voxels":
				repeat_count = 20
			elif not is_slow:
				repeat_count = 4
			var start := Time.get_ticks_usec()
			for i in repeat_count:
				function.call(ids)
			times[way].append(float(Time.get_ticks_usec() - start) / repeat_count)

	var match_count := 0
	for i in range(1, expected.size(), 2):
		if expected[i] != -1:
			match_count += 1
	print("%s (%d IDs, %d of %d columns have a match):" % [title, ids.size(), match_count, COLUMNS * COLUMNS])
	var function_time := _get_median(times["get_top_voxels"]) if ways.has("get_top_voxels") else 0.0
	for way: String in ways:
		var median := _get_median(times[way])
		var sorted: PackedFloat64Array = times[way].duplicate()
		sorted.sort()
		var factor := " x%.1f" % (median / function_time) if function_time > 0.0 else ""
		print("  %-26s %9.1f us (%.1f-%.1f)%s" % [way, median, sorted[0], sorted[-1], factor])


# Light at many points ---------------------------------------------------------------------------------------------------

## The whole terrain of this part is loaded
const LIGHT_WORLD := AABB(Vector3(-64, -64, -64), Vector3(128, 128, 128))
## Points near each other, as of objects around a player
const LIGHT_NEAR_AREA := AABB(Vector3(-19, -11, -13), Vector3(32, 32, 32))
## Only sky, so all voxels have the same light
const LIGHT_SKY_AREA := AABB(Vector3(-64, 48, -64), Vector3(128, 16, 128))
const LIGHT_POINT_COUNTS: Array[int] = [500, 50, 10]
## Each sample goes through that many sets of points, so one set does not stay in the caches
const LIGHT_POINT_SET_COUNT := 16
const LIGHT_SETTLE_FRAMES := 30
const LIGHT_NOT_LOADED := -1

var _light_area: AABB
var _light_buffer: VoxelBuffer
## Has the light channel selected
var _light_tool: VoxelTool
var _light_colored := false
var _frames_since_light_changed := 0


func _on_block_light_changed(_bpos: Vector3i) -> void:
	_frames_since_light_changed = 0


## The simplest way: two calls for each point, and a third one for the color. Results of all scripts are what the light
## channel has: 8 bits of sky and block light, or 16 bits of sky, red, green and blue.
func _light_with_single_calls(points: PackedVector3Array) -> PackedInt32Array:
	var vt := _tool
	var colored := _light_colored
	var result := PackedInt32Array()
	result.resize(points.size())
	var i := 0
	for point in points:
		var floored := point.floor()
		if not vt.is_area_editable(AABB(floored, Vector3.ONE)):
			result[i] = LIGHT_NOT_LOADED
		elif colored:
			var light := vt.get_voxel_light(floored)
			var color := vt.get_voxel_light_color(floored) * 15.0
			result[i] = (light.x << 12) | (roundi(color.r) << 8) | (roundi(color.g) << 4) | roundi(color.b)
		else:
			var light := vt.get_voxel_light(floored)
			result[i] = (light.x << 4) | light.y
		i += 1
	return result


## The light channel read by get_voxel, which gives light and color in one call. It would call the generator for what is
## not loaded, so that is still asked for each point.
func _light_with_get_voxel(points: PackedVector3Array) -> PackedInt32Array:
	var vt := _light_tool
	var result := PackedInt32Array()
	result.resize(points.size())
	var i := 0
	for point in points:
		var floored := point.floor()
		if vt.is_area_editable(AABB(floored, Vector3.ONE)):
			result[i] = vt.get_voxel(floored)
		else:
			result[i] = LIGHT_NOT_LOADED
		i += 1
	return result


## The same, but one call tells that the area with all points is loaded. The script knows the area.
func _light_with_one_check(points: PackedVector3Array) -> PackedInt32Array:
	var vt := _light_tool
	if not vt.is_area_editable(_light_area):
		return _light_with_get_voxel(points)
	var result := PackedInt32Array()
	result.resize(points.size())
	var i := 0
	for point in points:
		result[i] = vt.get_voxel(point.floor())
		i += 1
	return result


## A copy of the light of the whole area, so there is no call to the tool for each point
func _light_with_copy(points: PackedVector3Array) -> PackedInt32Array:
	if not _light_tool.is_area_editable(_light_area):
		return _light_with_get_voxel(points)
	_light_tool.copy(_light_area.position, _light_buffer, 1 << VoxelBuffer.CHANNEL_DATA5, false)
	var bytes := _light_buffer.get_channel_as_byte_array(VoxelBuffer.CHANNEL_DATA5)
	var origin := _light_area.position
	# The index of a voxel is the dot product of its position with this
	var strides := Vector3(_light_area.size.y, 1, _light_area.size.y * _light_area.size.x)
	var result := PackedInt32Array()
	result.resize(points.size())
	var i := 0
	if _light_colored:
		strides *= 2
		for point in points:
			result[i] = bytes.decode_u16(int((point - origin).floor().dot(strides)))
			i += 1
	else:
		for point in points:
			result[i] = bytes[int((point - origin).floor().dot(strides))]
			i += 1
	return result


func _create_light_terrain() -> VoxelTerrain:
	var terrain := _create_terrain(VoxelBuffer.DEPTH_8_BIT)
	var library: VoxelBlockyLibrary = (terrain.mesher as VoxelMesherBlocky).library
	for id: int in [FLOWER, TALL_GRASS, ORE]:
		library.models[id].light_emission = 13
		library.models[id].light_opacity = 1
	library.models[FLOWER].light_color = Color(1.0, 0.6, 0.3)
	library.models[TALL_GRASS].light_color = Color(0.2, 0.5, 1.0)
	terrain.bounds = LIGHT_WORLD
	terrain.light_enabled = true
	terrain.block_light_changed.connect(_on_block_light_changed)
	return terrain


## Waits until everything is loaded and lit
func _wait_for_light() -> bool:
	var start_msec := Time.get_ticks_msec()
	_frames_since_light_changed = 0
	while (_frames_since_light_changed < LIGHT_SETTLE_FRAMES or not _tool.is_area_editable(LIGHT_WORLD)
			or VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"] > 0):
		if Time.get_ticks_msec() - start_msec > TIME_LIMIT_MSEC:
			printerr("FAIL: the light did not settle")
			return false
		_frames_since_light_changed += 1
		await process_frame
	return true


func _run_lights() -> void:
	var terrain := _create_light_terrain()
	root.add_child(terrain)
	_tool = terrain.get_voxel_tool()
	_light_tool = terrain.get_voxel_tool()
	_light_tool.channel = VoxelBuffer.CHANNEL_DATA5
	var areas := {"near": LIGHT_NEAR_AREA, "spread": LIGHT_WORLD, "same light": LIGHT_SKY_AREA}
	for colored: bool in [false, true]:
		_light_colored = colored
		terrain.colored_light_enabled = colored
		if not await _wait_for_light():
			_failed = true
			break
		for area_name: String in areas:
			_light_area = areas[area_name]
			_light_buffer = VoxelBuffer.new()
			_light_buffer.create(int(_light_area.size.x), int(_light_area.size.y), int(_light_area.size.z))
			if colored:
				_light_buffer.set_channel_depth(VoxelBuffer.CHANNEL_DATA5, VoxelBuffer.DEPTH_16_BIT)
			for point_count in LIGHT_POINT_COUNTS:
				_measure_lights(
					"%s light, %s, %d points" % ["colored" if colored else "plain", area_name, point_count], point_count)
	_tool = null
	_light_tool = null
	terrain.free()


func _measure_lights(title: String, point_count: int) -> void:
	var ways := {}
	ways["single calls"] = _light_with_single_calls
	ways["get_voxel"] = _light_with_get_voxel
	ways["one check, get_voxel"] = _light_with_one_check
	ways["copy"] = _light_with_copy

	var random := RandomNumberGenerator.new()
	random.seed = 21
	var sets: Array[PackedVector3Array] = []
	for i in LIGHT_POINT_SET_COUNT:
		var points := PackedVector3Array()
		for j in point_count:
			points.append(_light_area.position + _light_area.size * 0.999
				* Vector3(random.randf(), random.randf(), random.randf()))
		sets.append(points)

	var different_lights := {}
	for points in sets:
		var expected := _light_with_single_calls(points)
		for way: String in ways:
			var result: PackedInt32Array = ways[way].call(points)
			for i in result.size():
				var light := expected[i]
				different_lights[light] = true
				if result[i] != light:
					printerr("FAIL: %s: the result of \"%s\" differs at %s" % [title, way, points[i]])
					_failed = true
					break

	var times := {}
	for way: String in ways:
		times[way] = PackedFloat64Array()
	for sample in _sample_count:
		for way: String in ways:
			var function: Callable = ways[way]
			var start := Time.get_ticks_usec()
			for points in sets:
				function.call(points)
			times[way].append(float(Time.get_ticks_usec() - start) / sets.size())
	print("%s (%d different values):" % [title, different_lights.size()])
	_print_times(times)


## Prints medians and ranges, and how long each way takes compared with the first one
func _print_times(times: Dictionary) -> void:
	var first_time := _get_median(times[times.keys()[0]])
	for way: String in times:
		var sorted: PackedFloat64Array = times[way].duplicate()
		sorted.sort()
		var median := _get_median(sorted)
		print("  %-26s %9.2f us (%.2f-%.2f) x%.2f" % [way, median, sorted[0], sorted[-1], median / first_time])
