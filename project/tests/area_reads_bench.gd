extends SceneTree
## Compares VoxelToolTerrain.get_top_voxels (fork addition, see FORK.md) with the fastest scripts that do the same with
## other functions: the highest matching voxel of each of 64 x 64 columns of 256 voxels, in hills with caves. Prints the
## median time of each way and how many times slower it is than the function. Checks no times. Exits with 1 if a result
## differs from the others.
##   godot --headless --path project -s res://tests/area_reads_bench.gd [-- --samples=N] [--uncompressed] [--offset=N]

const TIME_LIMIT_MSEC := 240000
const COLUMNS := 64
const HEIGHT := 256
const MIN_Y := -128
## The world is larger than the area, so the area can start inside of blocks
const WORLD_COLUMNS := 96

const AIR := 0
const GRASS := 1
const DIRT := 2
const STONE := 3
const ORE := 4
const ABSENT := 9

const NOT_FOUND := -2147483647

## What is searched. In "ground" every column has a match, far above the bottom. "ore" is only in the ground, and not in
## each column. "absent" is nowhere, so everything has to be read.
const SEARCHES := {
	"ground": [GRASS, DIRT, STONE, ORE],
	"grass": [GRASS],
	"ore": [ORE],
	"absent": [ABSENT],
}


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
				for y in mini(size.y, height - origin.y + 1):
					var wy := origin.y + y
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
var _failed := false

var _tool: VoxelTool
var _origin: Vector3i
var _size := Vector3i(COLUMNS, HEIGHT, COLUMNS)
## 0 with 8 bits per voxel, 1 with 16 bits
var _depth_shift := 0
## Made once, so scripts don't have to do it in each call
var _buffer := VoxelBuffer.new()
var _nothing_found := PackedInt32Array()


func _initialize() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--samples="):
			_sample_count = int(arg.get_slice("=", 1))
		elif arg == "--uncompressed":
			_compressed = false
		elif arg.begins_with("--offset="):
			_offset = clampi(int(arg.get_slice("=", 1)), 0, WORLD_COLUMNS - COLUMNS)
	_run.call_deferred()


## The simplest way: one call for each voxel
func _find_with_get_voxel(ids: PackedInt32Array) -> PackedInt32Array:
	var vt := _tool
	var result := _nothing_found.duplicate()
	var top := _origin.y + _size.y - 1
	var i := 0
	for z in range(_origin.z, _origin.z + _size.z):
		for x in range(_origin.x, _origin.x + _size.x):
			for y in range(top, _origin.y - 1, -1):
				var id := vt.get_voxel(Vector3i(x, y, z))
				if ids.has(id):
					result[i] = y
					result[i + 1] = id
					break
			i += 2
	return result


func _copy_bytes() -> PackedByteArray:
	_tool.copy(_origin, _buffer, 1 << VoxelBuffer.CHANNEL_TYPE, false)
	return _buffer.get_channel_as_byte_array(VoxelBuffer.CHANNEL_TYPE)


## A copy of the area, and a loop over its bytes. All IDs are lower than 256, so the higher bytes are not needed.
func _find_with_byte_loop(ids: PackedInt32Array) -> PackedInt32Array:
	var result := _nothing_found.duplicate()
	var bytes := _copy_bytes()
	var matching := PackedByteArray()
	matching.resize(256)
	for id in ids:
		matching[id] = 1
	var step := 1 << _depth_shift
	var stride := _size.y << _depth_shift
	var bottom := 0
	for i in range(0, result.size(), 2):
		var j := bottom + stride - step
		while j >= bottom:
			if matching[bytes[j]]:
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
func _find_with_remap(ids: PackedInt32Array) -> PackedInt32Array:
	var result := _nothing_found.duplicate()
	var ids_bytes := _copy_bytes()
	var map := PackedInt32Array()
	map.resize(256)
	for id in ids:
		map[id] = 1
	_buffer.remap_values(VoxelBuffer.CHANNEL_TYPE, map)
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
	var map := PackedInt32Array()
	map.resize(256)
	for id in ids:
		map[id] = 1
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
	for i in 4:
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
	for layer_height in [32, 64, 128]:
		_layer_buffers[layer_height] = VoxelBuffer.new()
		_layer_buffers[layer_height].create(_size.x, layer_height, _size.z)

	var ways := {}
	if ClassDB.class_has_method("VoxelToolTerrain", "get_top_voxels"):
		ways["get_top_voxels"] = _find_with_function
	ways["get_voxel"] = _find_with_get_voxel
	ways["copy, byte loop"] = _find_with_byte_loop
	ways["copy, rfind"] = _find_with_rfind
	ways["copy, remap_values, rfind"] = _find_with_remap
	ways["layers of 32, rfind"] = _find_in_layers_32
	ways["layers of 64, rfind"] = _find_in_layers_64
	ways["layers of 128, rfind"] = _find_in_layers_128

	@warning_ignore("integer_division")
	_origin = Vector3i(-WORLD_COLUMNS / 2 + _offset, MIN_Y, -WORLD_COLUMNS / 2 + _offset)

	for depth: int in [VoxelBuffer.DEPTH_8_BIT, VoxelBuffer.DEPTH_16_BIT]:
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
		for search_name: String in SEARCHES:
			_measure("%d bit, %s" % [8 << _depth_shift, search_name], SEARCHES[search_name], ways)
		_tool = null
		terrain.free()
	print("Area reads benchmark finished" if not _failed else "FAIL: results differ")
	quit(1 if _failed else 0)


func _measure(title: String, ids: PackedInt32Array, ways: Dictionary) -> void:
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
			var function: Callable = ways[way]
			var repeat_count := 1
			if way == "get_top_voxels":
				repeat_count = 20
			elif way != "get_voxel" and way != "copy, byte loop":
				repeat_count = 4
			var start := Time.get_ticks_usec()
			for i in repeat_count:
				function.call(ids)
			times[way].append(float(Time.get_ticks_usec() - start) / repeat_count)

	var match_count := 0
	for i in range(1, expected.size(), 2):
		if expected[i] != -1:
			match_count += 1
	print("%s (%d of %d columns have a match):" % [title, match_count, COLUMNS * COLUMNS])
	var function_time := _get_median(times["get_top_voxels"]) if ways.has("get_top_voxels") else 0.0
	for way: String in ways:
		var median := _get_median(times[way])
		var sorted: PackedFloat64Array = times[way].duplicate()
		sorted.sort()
		var factor := " x%.1f" % (median / function_time) if function_time > 0.0 else ""
		print("  %-26s %9.1f us (%.1f-%.1f)%s" % [way, median, sorted[0], sorted[-1], factor])
