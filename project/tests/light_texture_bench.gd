extends SceneTree
## Benchmark of ways to upload voxel light around the camera to a texture (fork addition, see FORK.md
## "Light texture benchmark" and doc/source/specs/light_texture_upload.md). Uses synthetic data and nothing of the
## extension.
## Needs a renderer (not --headless).
##   godot --path project --disable-vsync --resolution 320x240 -s res://tests/light_texture_bench.gd -- [options]
## Options: --ways a,b (default: all the renderer supports), --areas small,large, --format rg8|rgba8 (rg8),
## --runs N (3), --frames N (240, for each run and scenario), --read (only compares the cost of reading, RGBA8),
## --self-test (drops one block of each way: the checks must fail, which proves that they can)
##
## The texture wraps around: voxel p is always stored at p modulo the size, so moving only replaces the blocks that
## enter the area. Scenarios: "stand" (no change), "fly" (40 m/s at 60 frames per second along X, at most
## FLY_BLOCK_LIMIT blocks per frame), "edit" (the light of 3x3x3 blocks changes in one frame, every 6 frames) and
## "repeat" (uploads the same 3x3x3 blocks each frame without preparing data, so its frame time minus that of "stand"
## is what an upload costs in total; the only hint of the GPU time in Compatibility, which has no timestamps).
## when it is called and submits them while drawing, so "draw" is the time from frame_pre_draw to frame_post_draw:
## when it is called and submits them while drawing, so "draw" is the time from frame_pre_draw to frame_post_draw: what
## it takes more than with "stand" is the rest of the CPU cost, or less, as it may include waiting for the GPU.
## Afterwards the texture is drawn with a shader, and 3D textures are also read back, to compare them with the expected
## light.

const BLOCK_SIZE := 16
const BLOCK_VOLUME := BLOCK_SIZE * BLOCK_SIZE * BLOCK_SIZE
const POOL_SIZE := 64
const FLY_VOXELS_PER_FRAME := 40.0 / 60.0
const FLY_BLOCK_LIMIT := 16
const EDIT_INTERVAL := 6
const EDIT_BLOCKS := 27
## The most blocks one frame uploads.
const MAX_BLOCKS := 32

const AREAS := {
	"small": Vector3i(128, 96, 128),
	"large": Vector3i(256, 128, 256),
}
const RS_WAYS: Array[String] = [
	"full_3d", "column_3d", "layer_planes", "layer_blocks", "layer_columns",
]
## An atlas with a tile for each block, needs RGBA8 because drawable textures have no RG8.
const ATLAS_WAY := "atlas_blit"
const ATLAS_WIDTH := 4096
const RD_WAYS: Array[String] = ["rd_full", "rd_copy", "rd_compute"]

const COMPUTE_CODE := """
#version 450
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
layout(set = 0, binding = 0, std430) restrict readonly buffer Blocks {
	ivec4 destinations[32];
	uint data[];
} blocks;
layout(set = 0, binding = 1, IMAGE_FORMAT) uniform restrict writeonly image3D light_texture;
void main() {
	uint block = gl_WorkGroupID.z / 4u;
	uvec3 p = uvec3(gl_GlobalInvocationID.xy, gl_GlobalInvocationID.z % 16u);
	uint i = block * 4096u + p.x + 16u * p.y + 256u * p.z;
	imageStore(light_texture, blocks.destinations[block].xyz + ivec3(p), LOAD);
}
"""

const BLIT_SHADER := """
shader_type texture_blit;
render_mode blend_disabled;
uniform sampler2D source : hint_blit_source0, filter_nearest;
void blit() {
	COLOR0 = texture(source, UV);
}
"""

## Draws one horizontal plane of the area. FETCH reads the voxel p, which is not wrapped.
const CHECK_SHADER := """
shader_type canvas_item;
render_mode unshaded;
uniform highp SAMPLER light_texture : filter_nearest, repeat_enable;
uniform highp vec3 origin;
uniform highp vec3 size;
uniform highp vec2 rect_size;
vec4 fetch_light(ivec3 p) {
	FETCH
}
void fragment() {
	highp vec2 pixel = floor(UV * rect_size);
	vec4 light = fetch_light(ivec3(origin) + ivec3(int(pixel.x), 0, int(pixel.y)));
	COLOR = vec4(light.CHANNELS, 0.0, 1.0);
}
"""
## Samples a 3D texture at the corners between 8 voxels, which has to give their average.
const FILTER_CHECK_SHADER := """
shader_type canvas_item;
render_mode unshaded;
uniform highp sampler3D light_texture : filter_linear, repeat_enable;
uniform highp vec3 origin;
uniform highp vec3 size;
uniform highp vec2 rect_size;
void fragment() {
	highp vec2 pixel = floor(UV * rect_size);
	vec4 light = texture(light_texture, (origin + vec3(pixel.x, 0.0, pixel.y) + 1.0) / size);
	COLOR = vec4(light.CHANNELS, 0.0, 1.0);
}
"""
## Samples smooth light at a position that changes slowly over the screen, as on a surface close to the camera.
const READ_SHADER := """
shader_type canvas_item;
render_mode unshaded;
uniform highp SAMPLER light_texture : filter_linear, repeat_enable;
uniform highp vec3 size;
vec4 fetch_light(ivec3 p) {
	FETCH
}
vec4 smooth_light(vec3 p) {
	SMOOTH
}
void fragment() {
	highp vec3 p = vec3(UV.x * 90.0, 20.0 + 10.0 * sin(UV.x * 9.0), UV.y * 60.0);
	COLOR = vec4(smooth_light(p).rgb, 1.0);
}
"""
const SMOOTH_FILTERED := "return texture(light_texture, p / size);"
const SMOOTH_FETCHES := """
	vec3 base = floor(p - 0.5);
	vec3 f = p - 0.5 - base;
	vec4 sum = vec4(0.0);
	for (int i = 0; i < 8; i++) {
		ivec3 o = ivec3(i & 1, (i >> 1) & 1, i >> 2);
		vec3 w = mix(1.0 - f, f, vec3(o));
		sum += fetch_light(ivec3(base) + o) * w.x * w.y * w.z;
	}
	return sum;
"""
const FETCH_3D := "return texture(light_texture, (vec3(p) + 0.5) / size);"
const FETCH_COLUMN := "return texelFetch(light_texture, ivec3(p.x, p.y % int(size.y), p.z), 0);"
## Also reads a voxel of a 3D texture.
const FETCH_PLANES := """
	ivec3 t = p % ivec3(size);
	return texelFetch(light_texture, t, 0);
"""
const FETCH_BLOCKS := """
	ivec3 t = p % ivec3(size);
	ivec3 b = t / 16;
	ivec3 r = t % 16;
	ivec3 blocks = ivec3(size) / 16;
	return texelFetch(light_texture, ivec3(r.x, r.y + 16 * r.z, b.x + blocks.x * (b.y + blocks.y * b.z)), 0);
"""
const FETCH_COLUMNS := """
	ivec3 t = p % ivec3(size);
	ivec3 b = t / 16;
	ivec3 r = t % 16;
	return texelFetch(light_texture, ivec3(r.x, r.y + 16 * r.z + 256 * b.y, b.x + int(size.x) / 16 * b.z), 0);
"""

## Way, name, code that reads smooth light, code that fetches a voxel (empty: as the way needs it).
const READ_TESTS := [
	["full_3d", "nothing (black)", "return vec4(p, 1.0);", ""],
	["full_3d", "1 filtered sample", SMOOTH_FILTERED, ""],
	["full_3d", "8 fetches", SMOOTH_FETCHES, FETCH_PLANES],
	["layer_blocks", "8 fetches", SMOOTH_FETCHES, ""],
	["layer_columns", "8 fetches", SMOOTH_FETCHES, ""],
	[ATLAS_WAY, "8 fetches", SMOOTH_FETCHES, ""],
]
const FETCH_ATLAS := """
	ivec3 t = p % ivec3(size);
	ivec3 b = t / 16;
	ivec3 r = t % 16;
	ivec3 blocks = ivec3(size) / 16;
	int i = b.x + blocks.x * (b.y + blocks.y * b.z);
	return texelFetch(light_texture, ivec2(r.x + 16 * (i & 255), r.y + 16 * r.z + 256 * (i >> 8)), 0);
"""

var _format := Image.FORMAT_RG8
var _voxel_bytes := 2
var _runs := 3
var _frames := 240
var _self_test := false
var _failed := false
## Tests that ran to their end. A script error skips the rest of a test, which must not look like success.
var _finished := 0
var _separate_thread := false
var _rd: RenderingDevice

# Synthetic blocks: the bytes of each (X first, then Y, then Z) and the same as 16 images, one for each Z.
var _pool: Array[PackedByteArray] = []
var _pool_planes: Array[Array] = []
var _pool_images: Array[Image] = []

# The current way
var _way := ""
var _size := Vector3i()
var _blocks := Vector3i()
## Index in the pool of the block stored at each place of the texture (X first, then Y, then Z).
var _content := PackedInt32Array()
## One image for each Z of the whole texture, or for each Z of each column with "column_3d".
var _planes: Array[Image] = []
var _textures: Array[RID] = []
var _blit_sources: Array[RID] = []
var _blit_material := ShaderMaterial.new()
var _upload := Callable()
var _upload_bytes := 0

# RenderingDevice objects, only used on the render thread
var _rd_texture := RID()
var _rd_material_texture := RID()
var _rd_staging: Array[RID] = []
var _rd_buffer := RID()
var _rd_shader := RID()
var _rd_pipeline := RID()
var _rd_uniform_set := RID()
var _read_back := PackedByteArray()

# Measurements by upload number, written on the render thread
var _render_begin := {}
var _render_us := {}
var _gpu_begin := {}
var _gpu_us := {}
var _upload_id := 0
var _draw_begin := 0
var _draw_us := 0.0


func _init() -> void:
	_run.call_deferred()


func _run() -> void:
	var ways: Array[String] = []
	var areas := PackedStringArray(AREAS.keys())
	var read_only := false
	var args := OS.get_cmdline_user_args()
	var i := 0
	while i < args.size():
		var value := args[i + 1] if i + 1 < args.size() else ""
		match args[i]:
			"--ways":
				ways.assign(value.split(","))
				i += 1
			"--areas":
				areas = value.split(",")
				i += 1
			"--format":
				if value == "rgba8":
					_format = Image.FORMAT_RGBA8
					_voxel_bytes = 4
				elif value != "rg8":
					push_error("Unknown format %s" % value)
					quit(1)
					return
				i += 1
			"--runs":
				_runs = int(value)
				i += 1
			"--frames":
				_frames = int(value)
				i += 1
			"--read":
				read_only = true
			"--self-test":
				_self_test = true
			_:
				push_error("Unknown option %s" % args[i])
				quit(1)
				return
		i += 1

	if DisplayServer.get_name() == "headless":
		push_error("This benchmark needs a renderer")
		quit(1)
		return

	if read_only:
		_format = Image.FORMAT_RGBA8
		_voxel_bytes = 4
	Engine.max_fps = 0
	_rd = RenderingServer.get_rendering_device()
	_separate_thread = not RenderingServer.is_on_render_thread()
	print("Godot %s, %s (%s), %s, render thread: %s, format: %s" % [
		Engine.get_version_info().string,
		RenderingServer.get_current_rendering_method(),
		RenderingServer.get_current_rendering_driver_name(),
		RenderingServer.get_video_adapter_name(),
		"separate" if _separate_thread else "main",
		"RG8" if _voxel_bytes == 2 else "RGBA8",
	])
	var supported_ways := RS_WAYS.duplicate()
	if _voxel_bytes == 4:
		supported_ways.append(ATLAS_WAY)
	if _rd != null:
		supported_ways.append_array(RD_WAYS)
	if ways.is_empty():
		ways = supported_ways
	for way in ways:
		if way not in supported_ways:
			push_error("Unknown way, or not supported by this renderer or format: %s" % way)
			quit(1)
			return
	for area in areas:
		if area not in AREAS:
			push_error("Unknown area %s" % area)
			quit(1)
			return
	if _runs < 1 or _frames < 1:
		push_error("--runs and --frames must be at least 1")
		quit(1)
		return

	_make_pool()
	_blit_material.shader = Shader.new()
	_blit_material.shader.code = BLIT_SHADER
	RenderingServer.frame_pre_draw.connect(func() -> void: _draw_begin = Time.get_ticks_usec())
	RenderingServer.frame_post_draw.connect(
			func() -> void: _draw_us = float(Time.get_ticks_usec() - _draw_begin)
	)
	var expected_tests := ways.size() * areas.size()

	if read_only:
		expected_tests = AREAS.size() * READ_TESTS.size()
		await _compare_reading()
	else:
		print("Times in microseconds per frame that uploads: median of the runs' medians (lowest-highest median),"
				+ " p95 of all runs")
		print("| area | way | scenario | main thread | main p95 | render thread | GPU | GPU p95 | KB/upload"
				+ " | MB/s at 60 fps | draw | frame | script |")
		print("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
		for area in areas:
			for way in ways:
				await _measure_way(way, area)
	if _finished != expected_tests:
		print("%d of %d tests did not finish" % [expected_tests - _finished, expected_tests])
		_failed = true
	print("LIGHT TEXTURE BENCHMARK %s" % ("FAILED" if _failed else "OK"))
	quit(1 if _failed else 0)


func _make_pool() -> void:
	var rng := RandomNumberGenerator.new()
	rng.seed = 180
	var plane_bytes := BLOCK_SIZE * BLOCK_SIZE * _voxel_bytes
	for i in POOL_SIZE:
		var data := PackedByteArray()
		data.resize(BLOCK_VOLUME * _voxel_bytes)
		for j in data.size() / 4:
			data.encode_u32(j * 4, rng.randi())
		_pool.append(data)
		_pool_images.append(
				Image.create_from_data(BLOCK_SIZE, BLOCK_SIZE * BLOCK_SIZE, false, _format, data))
		var planes: Array[Image] = []
		for z in BLOCK_SIZE:
			planes.append(Image.create_from_data(BLOCK_SIZE, BLOCK_SIZE, false, _format,
					data.slice(z * plane_bytes, (z + 1) * plane_bytes)))
		_pool_planes.append(planes)


func _measure_way(way: String, area: String) -> void:
	_set_up_way(way, AREAS[area])
	await _wait_frames(10)

	for scenario: String in ["stand", "fly", "edit", "repeat"]:
		var main_medians: Array[float] = []
		var render_medians: Array[float] = []
		var gpu_medians: Array[float] = []
		var draw_medians: Array[float] = []
		var frame_medians: Array[float] = []
		var script_medians: Array[float] = []
		var all_main: Array[float] = []
		var all_gpu: Array[float] = []
		var bytes := 0
		var uploads := 0
		for run in _runs:
			var result: Dictionary = await _run_scenario(scenario)
			main_medians.append(_percentile(result.main, 0.5))
			render_medians.append(_percentile(result.render, 0.5))
			gpu_medians.append(_percentile(result.gpu, 0.5))
			draw_medians.append(_percentile(result.draw, 0.5))
			frame_medians.append(_percentile(result.frame, 0.5))
			script_medians.append(_percentile(result.script, 0.5))
			all_main.append_array(result.main)
			all_gpu.append_array(result.gpu)
			bytes += result.bytes
			uploads += result.main.size()
		print("| %s | %s | %s | %s | %.0f | %s | %s | %.0f | %.0f | %.1f | %s | %s | %.0f |" % [
			area, way, scenario,
			_format_spread(main_medians), _percentile(all_main, 0.95),
			_format_spread(render_medians),
			_format_spread(gpu_medians), _percentile(all_gpu, 0.95),
			bytes / 1024.0 / maxi(uploads, 1),
			bytes / 1048576.0 / (_runs * _frames) * 60.0,
			_format_spread(draw_medians), _format_spread(frame_medians),
			_percentile(script_medians, 0.5),
		])

	var checked: bool = await _check_content(area)
	_free_way()
	await _wait_frames(4)
	if checked:
		_finished += 1


## Runs one scenario and returns arrays with one time for each frame that uploaded. Times of whole frames are only
## taken for "stand" (each frame) and "repeat", in the others preparing data in script would dominate.
func _run_scenario(scenario: String) -> Dictionary:
	var result := {
		"main": [] as Array[float], "render": [] as Array[float], "gpu": [] as Array[float],
		"draw": [] as Array[float], "frame": [] as Array[float], "script": [] as Array[float], "bytes": 0,
	}
	var rng := RandomNumberGenerator.new()
	rng.seed = 7
	var first_id := _upload_id
	var queue: Array[Vector3i] = []
	var travelled := 0.0
	var entered_blocks := 0
	var previous := Time.get_ticks_usec()
	var previous_uploaded := false

	for frame in _frames:
		await process_frame
		var now := Time.get_ticks_usec()
		if (previous_uploaded or scenario == "stand") and not _separate_thread:
			# With a separate rendering thread, this would only be the time until the main thread is told
			result.draw.append(_draw_us)
		if (previous_uploaded and scenario == "repeat") or scenario == "stand":
			result.frame.append(float(now - previous))
		previous = now
		_collect_gpu_times()

		if scenario == "fly":
			travelled += FLY_VOXELS_PER_FRAME
			while (entered_blocks + 1) * BLOCK_SIZE <= travelled:
				for z in _blocks.z:
					for y in _blocks.y:
						queue.append(Vector3i(entered_blocks % _blocks.x, y, z))
				entered_blocks += 1
		elif (scenario == "edit" and frame % EDIT_INTERVAL == 0) or (scenario == "repeat" and frame == 0):
			var corner := Vector3i(rng.randi(), rng.randi(), rng.randi()).abs() % _blocks
			for n in EDIT_BLOCKS:
				queue.append((corner + Vector3i(n % 3, n / 3 % 3, n / 9)) % _blocks)

		var limit := FLY_BLOCK_LIMIT if scenario == "fly" else MAX_BLOCKS
		var changed := queue.slice(0, limit)
		queue = queue.slice(changed.size())
		previous_uploaded = not changed.is_empty()
		if scenario == "repeat" and frame > 0:
			previous_uploaded = true
		elif changed.is_empty():
			continue
		else:
			if _separate_thread:
				# The images of the last frame may still be read by the render thread
				RenderingServer.force_sync()
			var script_start := Time.get_ticks_usec()
			for block in changed:
				_content[_get_block_index(block)] = rng.randi() % POOL_SIZE
			_prepare_upload(changed)
			result.script.append(float(Time.get_ticks_usec() - script_start))

		var id := _upload_id
		_upload_id += 1
		RenderingServer.call_on_render_thread(_mark_begin.bind(id))
		var start := Time.get_ticks_usec()
		_upload.call()
		var end := Time.get_ticks_usec()
		RenderingServer.call_on_render_thread(_mark_end.bind(id))
		result.main.append(float(end - start))
		result.bytes += _upload_bytes

	await _wait_frames(6)
	for id in range(first_id, _upload_id):
		result.render.append(float(_render_us[id]))
		if _gpu_us.has(id):
			result.gpu.append(_gpu_us[id])
	return result


func _mark_begin(id: int) -> void:
	if _rd != null:
		_rd.capture_timestamp("light_begin:%d" % id)
	_render_begin[id] = Time.get_ticks_usec()


func _mark_end(id: int) -> void:
	_render_us[id] = Time.get_ticks_usec() - _render_begin[id]
	if _rd != null:
		_rd.capture_timestamp("light_end:%d" % id)


## The results of a frame are available a few frames later.
func _collect_gpu_times() -> void:
	if _rd != null:
		RenderingServer.call_on_render_thread(_collect_gpu_times_on_render_thread)


func _collect_gpu_times_on_render_thread() -> void:
	for i in _rd.get_captured_timestamps_count():
		var name := _rd.get_captured_timestamp_name(i)
		if name.begins_with("light_begin:"):
			_gpu_begin[int(name.get_slice(":", 1))] = _rd.get_captured_timestamp_gpu_time(i)
		elif name.begins_with("light_end:"):
			var id := int(name.get_slice(":", 1))
			if _gpu_begin.has(id):
				_gpu_us[id] = (_rd.get_captured_timestamp_gpu_time(i) - _gpu_begin[id]) / 1000.0


func _set_up_way(way: String, size: Vector3i) -> void:
	_way = way
	_size = size
	_blocks = size / BLOCK_SIZE
	_content.resize(_blocks.x * _blocks.y * _blocks.z)
	for i in _content.size():
		_content[i] = hash(i) % POOL_SIZE

	var all_blocks: Array[Vector3i] = []
	for z in _blocks.z:
		for y in _blocks.y:
			for x in _blocks.x:
				all_blocks.append(Vector3i(x, y, z))

	match way:
		"full_3d", "layer_planes", "rd_full":
			for z in size.z:
				_planes.append(Image.create_empty(size.x, size.y, false, _format))
			_blit_planes(all_blocks)
			if way == "full_3d":
				_textures.append(RenderingServer.texture_3d_create(
						_format, size.x, size.y, size.z, false, _planes))
			elif way == "layer_planes":
				_textures.append(RenderingServer.texture_2d_layered_create(
						_planes, RenderingServer.TEXTURE_LAYERED_2D_ARRAY))
		"column_3d":
			for i in _blocks.x * _blocks.z * BLOCK_SIZE:
				_planes.append(Image.create_empty(BLOCK_SIZE, size.y, false, _format))
			_blit_planes(all_blocks)
			for column in _blocks.x * _blocks.z:
				_textures.append(RenderingServer.texture_3d_create(
						_format, BLOCK_SIZE, size.y, BLOCK_SIZE, false, _get_column_planes(column)))
		"layer_blocks":
			var layers: Array[Image] = []
			for index in _content:
				layers.append(_pool_images[index])
			_textures.append(RenderingServer.texture_2d_layered_create(
					layers, RenderingServer.TEXTURE_LAYERED_2D_ARRAY))
		"layer_columns":
			var layers: Array[Image] = []
			for column in _blocks.x * _blocks.z:
				layers.append(_make_column_layer(column))
			_textures.append(RenderingServer.texture_2d_layered_create(
					layers, RenderingServer.TEXTURE_LAYERED_2D_ARRAY))

	if way == ATLAS_WAY:
		var tiles_per_row := ATLAS_WIDTH / BLOCK_SIZE
		var atlas_height := ceili(_content.size() / float(tiles_per_row)) * BLOCK_SIZE * BLOCK_SIZE
		_textures.append(RenderingServer.texture_drawable_create(ATLAS_WIDTH, atlas_height,
				RenderingServer.TEXTURE_DRAWABLE_FORMAT_RGBA8, Color(0, 0, 0, 0)))
		for i in MAX_BLOCKS:
			_blit_sources.append(RenderingServer.texture_2d_create(_pool_images[0]))
		for i in range(0, all_blocks.size(), MAX_BLOCKS):
			_prepare_upload(all_blocks.slice(i, i + MAX_BLOCKS))
			_upload.call()

	if way in RD_WAYS:
		RenderingServer.call_on_render_thread(_set_up_rd.bind(_make_expected_data()))
		RenderingServer.force_sync()
		_textures.append(_rd_material_texture)


func _free_way() -> void:
	for texture in _textures + _blit_sources:
		RenderingServer.free_rid(texture)
	_textures.clear()
	_blit_sources.clear()
	_planes.clear()
	_upload = Callable()
	RenderingServer.call_on_render_thread(_free_rd)
	RenderingServer.force_sync()


func _get_block_index(block: Vector3i) -> int:
	return block.x + _blocks.x * (block.y + _blocks.y * block.z)


## Copies blocks into the images of the texture (or of the columns).
func _blit_planes(changed: Array[Vector3i]) -> void:
	var rect := Rect2i(0, 0, BLOCK_SIZE, BLOCK_SIZE)
	for block in changed:
		var source: Array = _pool_planes[_content[_get_block_index(block)]]
		var first := block.z * BLOCK_SIZE
		var destination := Vector2i(block.x, block.y) * BLOCK_SIZE
		if _way == "column_3d":
			first = (block.x + _blocks.x * block.z) * BLOCK_SIZE
			destination.x = 0
		for z in BLOCK_SIZE:
			_planes[first + z].blit_rect(source[z], rect, destination)


func _get_column_planes(column: int) -> Array[Image]:
	return _planes.slice(column * BLOCK_SIZE, (column + 1) * BLOCK_SIZE)


func _make_column_layer(column: int) -> Image:
	var data := PackedByteArray()
	for y in _blocks.y:
		data.append_array(_pool[_content[
				_get_block_index(Vector3i(column % _blocks.x, y, column / _blocks.x))]])
	return Image.create_from_data(BLOCK_SIZE, BLOCK_SIZE * _size.y, false, _format, data)


## Sets _upload to what has to be called to upload the changed blocks, and _upload_bytes.
func _prepare_upload(changed: Array[Vector3i]) -> void:
	var texture := _textures[0]
	var full_bytes := _size.x * _size.y * _size.z * _voxel_bytes
	var block_bytes := BLOCK_VOLUME * _voxel_bytes
	match _way:
		"full_3d":
			_blit_planes(changed)
			_upload_bytes = full_bytes
			_upload = RenderingServer.texture_3d_update.bind(texture, _planes)
		"column_3d":
			_blit_planes(changed)
			var rids: Array[RID] = []
			var data: Array[Array] = []
			for column in _get_changed_columns(changed):
				rids.append(_textures[column])
				data.append(_get_column_planes(column))
			_upload_bytes = rids.size() * block_bytes * _blocks.y
			_upload = _upload_textures_3d.bind(rids, data)
		"layer_planes":
			_blit_planes(changed)
			var layers := {}
			for block in changed:
				for z in BLOCK_SIZE:
					layers[block.z * BLOCK_SIZE + z] = _planes[block.z * BLOCK_SIZE + z]
			_upload_bytes = layers.size() * _size.x * _size.y * _voxel_bytes
			_upload = _upload_layers.bind(texture, layers)
		"layer_blocks":
			var layers := {}
			for block in changed:
				var index := _get_block_index(block)
				layers[index] = _pool_images[_content[index]]
			_upload_bytes = layers.size() * block_bytes
			_upload = _upload_layers.bind(texture, layers)
		"layer_columns":
			var layers := {}
			for column in _get_changed_columns(changed):
				layers[column] = _make_column_layer(column)
			_upload_bytes = layers.size() * block_bytes * _blocks.y
			_upload = _upload_layers.bind(texture, layers)
		ATLAS_WAY:
			var images: Array[Image] = []
			var rects: Array[Rect2i] = []
			for block in changed:
				var index := _get_block_index(block)
				var tiles_per_row := ATLAS_WIDTH / BLOCK_SIZE
				images.append(_pool_images[_content[index]])
				rects.append(Rect2i(index % tiles_per_row * BLOCK_SIZE,
						index / tiles_per_row * BLOCK_SIZE * BLOCK_SIZE,
						BLOCK_SIZE, BLOCK_SIZE * BLOCK_SIZE))
			_upload_bytes = images.size() * block_bytes
			_upload = _upload_atlas.bind(texture, images, rects)
		"rd_full":
			_blit_planes(changed)
			_upload_bytes = full_bytes
			var data := _make_data_from_planes()
			_upload = RenderingServer.call_on_render_thread.bind(_rd_upload_full.bind(data))
		"rd_copy":
			var data: Array[PackedByteArray] = []
			var destinations := PackedVector3Array()
			for block in changed:
				data.append(_pool[_content[_get_block_index(block)]])
				destinations.append(Vector3(block * BLOCK_SIZE))
			_upload_bytes = data.size() * block_bytes
			_upload = RenderingServer.call_on_render_thread.bind(
					_rd_upload_copy.bind(data, destinations))
		"rd_compute":
			var positions := PackedInt32Array()
			positions.resize(MAX_BLOCKS * 4)
			var data := PackedByteArray()
			for i in changed.size():
				positions[i * 4] = changed[i].x * BLOCK_SIZE
				positions[i * 4 + 1] = changed[i].y * BLOCK_SIZE
				positions[i * 4 + 2] = changed[i].z * BLOCK_SIZE
			data.append_array(positions.to_byte_array())
			for block in changed:
				data.append_array(_pool[_content[_get_block_index(block)]])
			_upload_bytes = data.size()
			_upload = RenderingServer.call_on_render_thread.bind(
					_rd_upload_compute.bind(data, changed.size()))


func _get_changed_columns(changed: Array[Vector3i]) -> Array:
	var columns := {}
	for block in changed:
		columns[block.x + _blocks.x * block.z] = true
	return columns.keys()


func _upload_textures_3d(rids: Array[RID], data: Array[Array]) -> void:
	for i in rids.size():
		RenderingServer.texture_3d_update(rids[i], data[i])


func _upload_layers(texture: RID, layers: Dictionary) -> void:
	for layer: int in layers:
		RenderingServer.texture_2d_update(texture, layers[layer], layer)


func _upload_atlas(texture: RID, images: Array[Image], rects: Array[Rect2i]) -> void:
	for i in images.size():
		RenderingServer.texture_2d_update(_blit_sources[i], images[i], 0)
	for i in images.size():
		RenderingServer.texture_drawable_blit_rect(
				[texture], rects[i], _blit_material.get_rid(), Color.WHITE, [_blit_sources[i]])


func _set_up_rd(data: PackedByteArray) -> void:
	_rd_texture = _create_rd_texture(_size, data)
	# What materials use. Fails outside the render thread (Texture3DRD.texture_rd_rid can be set anywhere).
	_rd_material_texture = RenderingServer.texture_rd_create(_rd_texture)
	if _way == "rd_copy":
		for i in MAX_BLOCKS:
			_rd_staging.append(_create_rd_texture(Vector3i.ONE * BLOCK_SIZE, _pool[0]))
	elif _way == "rd_compute":
		var source := RDShaderSource.new()
		var is_rg8 := _voxel_bytes == 2
		source.source_compute = COMPUTE_CODE.strip_edges().replace(
				"IMAGE_FORMAT", "rg8" if is_rg8 else "rgba8").replace(
				"LOAD", "unpackUnorm4x8(blocks.data[i / 2u] >> (16u * (i % 2u)))" if is_rg8
				else "unpackUnorm4x8(blocks.data[i])")
		var spirv := _rd.shader_compile_spirv_from_source(source)
		if not spirv.compile_error_compute.is_empty():
			push_error(spirv.compile_error_compute)
		_rd_shader = _rd.shader_create_from_spirv(spirv)
		_rd_pipeline = _rd.compute_pipeline_create(_rd_shader)
		_rd_buffer = _rd.storage_buffer_create(MAX_BLOCKS * (16 + BLOCK_VOLUME * _voxel_bytes))
		var buffer_uniform := RDUniform.new()
		buffer_uniform.uniform_type = RenderingDevice.UNIFORM_TYPE_STORAGE_BUFFER
		buffer_uniform.binding = 0
		buffer_uniform.add_id(_rd_buffer)
		var image_uniform := RDUniform.new()
		image_uniform.uniform_type = RenderingDevice.UNIFORM_TYPE_IMAGE
		image_uniform.binding = 1
		image_uniform.add_id(_rd_texture)
		_rd_uniform_set = _rd.uniform_set_create([buffer_uniform, image_uniform], _rd_shader, 0)


func _create_rd_texture(size: Vector3i, data: PackedByteArray) -> RID:
	var format := RDTextureFormat.new()
	format.texture_type = RenderingDevice.TEXTURE_TYPE_3D
	format.format = (RenderingDevice.DATA_FORMAT_R8G8_UNORM if _voxel_bytes == 2
			else RenderingDevice.DATA_FORMAT_R8G8B8A8_UNORM)
	format.width = size.x
	format.height = size.y
	format.depth = size.z
	format.usage_bits = (RenderingDevice.TEXTURE_USAGE_SAMPLING_BIT
			| RenderingDevice.TEXTURE_USAGE_CAN_UPDATE_BIT
			| RenderingDevice.TEXTURE_USAGE_CAN_COPY_FROM_BIT
			| RenderingDevice.TEXTURE_USAGE_CAN_COPY_TO_BIT)
	if _way == "rd_compute":
		format.usage_bits |= RenderingDevice.TEXTURE_USAGE_STORAGE_BIT
	return _rd.texture_create(format, RDTextureView.new(), [data])


func _free_rd() -> void:
	# The uniform set is freed with what it uses
	for rid: RID in [_rd_buffer, _rd_pipeline, _rd_shader, _rd_texture] + _rd_staging:
		if rid.is_valid():
			_rd.free_rid(rid)
	_rd_buffer = RID()
	_rd_pipeline = RID()
	_rd_shader = RID()
	_rd_texture = RID()
	_rd_staging.clear()


func _rd_upload_full(data: PackedByteArray) -> void:
	_rd.texture_update(_rd_texture, 0, data)


func _rd_upload_copy(data: Array[PackedByteArray], destinations: PackedVector3Array) -> void:
	var size := Vector3.ONE * BLOCK_SIZE
	for i in data.size():
		_rd.texture_update(_rd_staging[i], 0, data[i])
	for i in data.size():
		_rd.texture_copy(_rd_staging[i], _rd_texture, Vector3.ZERO, destinations[i], size, 0, 0, 0, 0)


func _rd_upload_compute(data: PackedByteArray, block_count: int) -> void:
	_rd.buffer_update(_rd_buffer, 0, data.size(), data)
	var list := _rd.compute_list_begin()
	_rd.compute_list_bind_compute_pipeline(list, _rd_pipeline)
	_rd.compute_list_bind_uniform_set(list, _rd_uniform_set, 0)
	_rd.compute_list_dispatch(list, 4, 4, 4 * block_count)
	_rd.compute_list_end()


func _make_data_from_planes() -> PackedByteArray:
	var data := PackedByteArray()
	for plane in _planes:
		data.append_array(plane.get_data())
	return data


## The bytes a 3D texture with the current content must have.
func _make_expected_data() -> PackedByteArray:
	var data := PackedByteArray()
	var rect := Rect2i(0, 0, BLOCK_SIZE, BLOCK_SIZE)
	for z in _size.z:
		var plane := Image.create_empty(_size.x, _size.y, false, _format)
		for y in _blocks.y:
			for x in _blocks.x:
				var index := _content[_get_block_index(Vector3i(x, y, z / BLOCK_SIZE))]
				plane.blit_rect(_pool_planes[index][z % BLOCK_SIZE], rect, Vector2i(x, y) * BLOCK_SIZE)
		data.append_array(plane.get_data())
	return data


## Returns true when all checks ran, whatever they found (a script error makes it return false).
func _check_content(area: String) -> bool:
	var wrong_checks := 0
	if _self_test:
		# Pretend that a block which is drawn below should have changed
		var index := _get_block_index(Vector3i(0, 3, 0))
		_content[index] = (_content[index] + 1) % POOL_SIZE

	# Drawn, with an origin that makes every axis wrap around
	var origin := Vector3i(_size.x + 40, 16 * 3 + 5, 2 * _size.z - 24)
	for y: int in [0, _size.y - 16]:
		if _way == "column_3d":
			# Each column is drawn alone, columns can't be wrapped by the sampler
			origin.x = _size.x + 48
			origin.z = 2 * _size.z - 32
		var plane_origin := origin + Vector3i(0, y, 0)
		var images := await _draw_plane(plane_origin, CHECK_SHADER)
		var wrong := 0
		for z in _size.z:
			for x in _size.x:
				var p := (plane_origin + Vector3i(x, 0, z)) % _size
				var r := p % BLOCK_SIZE
				var data := _pool[_content[_get_block_index(p / BLOCK_SIZE)]]
				var i := (r.x + BLOCK_SIZE * (r.y + BLOCK_SIZE * r.z)) * _voxel_bytes
				for pair in images.size():
					var color := images[pair].get_pixel(x, z)
					if color.r8 != data[i + pair * 2] or color.g8 != data[i + pair * 2 + 1]:
						wrong += 1
						break
		if wrong > 0:
			print("%s %s: %d of %d drawn voxels are wrong" % [area, _way, wrong, _size.x * _size.z])
			wrong_checks += 1

	if _way == "full_3d" or _way in RD_WAYS:
		# Linear filtering, on a plane between the last and the first voxels of Y
		var filter_origin := Vector3i(origin.x, _size.y - 1, origin.z)
		var images := await _draw_plane(filter_origin, FILTER_CHECK_SHADER)
		var expected_data := _make_expected_data()
		var wrong := 0
		for z in _size.z:
			for x in _size.x:
				for channel in _voxel_bytes:
					var sum := 0
					for n in 8:
						var p := (filter_origin + Vector3i(x + (n & 1), n >> 1 & 1, z + (n >> 2))) % _size
						sum += expected_data[
								(p.x + _size.x * (p.y + _size.y * p.z)) * _voxel_bytes + channel]
					var color := images[channel / 2].get_pixel(x, z)
					if absf((color.g8 if channel % 2 == 1 else color.r8) - sum / 8.0) > 1.5:
						wrong += 1
						break
		if wrong > 0:
			print("%s %s: %d of %d filtered samples are wrong" % [area, _way, wrong, _size.x * _size.z])
			wrong_checks += 1

	if _rd != null and _way in ["full_3d", "rd_full", "rd_copy", "rd_compute"]:
		var rid := RenderingServer.texture_get_rd_texture(_textures[0])
		RenderingServer.call_on_render_thread(
				func() -> void: _read_back = _rd.texture_get_data(rid, 0)
		)
		RenderingServer.force_sync()
		if _read_back != _make_expected_data():
			print("%s %s: the read back texture is wrong" % [area, _way])
			wrong_checks += 1

	if (wrong_checks > 0) != _self_test:
		_failed = true
	return true


## Returns an image with the first two channels and, if there are more, another with the other two.
func _draw_plane(origin: Vector3i, code: String) -> Array[Image]:
	var images: Array[Image] = []
	# Materials see RG8 textures made with RenderingDevice as luminance and alpha
	var pairs := ["ra" if _way in RD_WAYS else "rg"] if _voxel_bytes == 2 else ["rg", "ba"]
	for channels: String in pairs:
		images.append(await _draw_channels(origin, code.replace("CHANNELS", channels)))
	return images


func _draw_channels(origin: Vector3i, code: String) -> Image:
	var viewport := _create_viewport(Vector2i(_size.x, _size.z))
	var shader := _create_shader(code, "")
	if _way == "column_3d":
		for z in _blocks.z:
			for x in _blocks.x:
				var slot := (origin / BLOCK_SIZE + Vector3i(x, 0, z)) % _blocks
				var rect := _add_rect(viewport, shader, _textures[slot.x + _blocks.x * slot.z],
						Rect2(x * BLOCK_SIZE, z * BLOCK_SIZE, BLOCK_SIZE, BLOCK_SIZE))
				rect.set_shader_parameter("origin", Vector3(0, origin.y, 0))
	else:
		var material := _add_rect(
				viewport, shader, _textures[0], Rect2(0, 0, _size.x, _size.z))
		material.set_shader_parameter("origin", Vector3(origin))
	await _wait_frames(3)
	var image := viewport.get_texture().get_image()
	image.convert(Image.FORMAT_RGBA8)
	viewport.queue_free()
	return image


func _create_viewport(size: Vector2i) -> SubViewport:
	var viewport := SubViewport.new()
	viewport.size = size
	viewport.disable_3d = true
	viewport.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(viewport)
	return viewport


func _add_rect(viewport: SubViewport, shader: Shader, texture: RID, area: Rect2) -> ShaderMaterial:
	var material := ShaderMaterial.new()
	material.shader = shader
	material.set_shader_parameter("size", Vector3(_size))
	material.set_shader_parameter("rect_size", area.size)
	RenderingServer.material_set_param(material.get_rid(), "light_texture", texture)
	var rect := ColorRect.new()
	rect.position = area.position
	rect.size = area.size
	rect.material = material
	viewport.add_child(rect)
	return material


func _create_shader(code: String, smooth_code: String, fetch_code := "") -> Shader:
	var sampler := "sampler3D"
	if fetch_code.is_empty():
		match _way:
			"column_3d":
				fetch_code = FETCH_COLUMN
			"layer_planes":
				fetch_code = FETCH_PLANES
			"layer_blocks":
				fetch_code = FETCH_BLOCKS
			"layer_columns":
				fetch_code = FETCH_COLUMNS
			ATLAS_WAY:
				fetch_code = FETCH_ATLAS
			_:
				fetch_code = FETCH_3D
	if _way.begins_with("layer_"):
		sampler = "sampler2DArray"
	elif _way == ATLAS_WAY:
		sampler = "sampler2D"
	if _size == Vector3i(nearest_po2(_size.x), nearest_po2(_size.y), nearest_po2(_size.z)):
		# Much faster than a modulo, also right for negative positions, but only for powers of two
		fetch_code = fetch_code.replace("p % ivec3(size)", "p & (ivec3(size) - 1)")
	var shader := Shader.new()
	shader.code = code.replace("SAMPLER", sampler).replace("SMOOTH", smooth_code).replace(
			"FETCH", fetch_code)
	return shader


## Compares the GPU time of shaders that read smooth light for each pixel of a 1920x1080 image.
func _compare_reading() -> void:
	print("GPU time in microseconds of smooth light for 1920x1080 pixels, median (lowest-highest median)")
	print("| area | texture | read | GPU |")
	print("|---|---|---|---|")
	for area: String in AREAS:
		for test: Array in READ_TESTS:
			_set_up_way(test[0], AREAS[area])
			var viewport := _create_viewport(Vector2i(1920, 1080))
			var shader := _create_shader(READ_SHADER, test[2], test[3])
			_add_rect(viewport, shader, _textures[0], Rect2(0, 0, 1920, 1080))
			var rid := viewport.get_viewport_rid()
			RenderingServer.viewport_set_measure_render_time(rid, true)
			await _wait_frames(30)
			var medians: Array[float] = []
			for run in _runs:
				var times: Array[float] = []
				for frame in _frames:
					await process_frame
					times.append(RenderingServer.viewport_get_measured_render_time_gpu(rid) * 1000.0)
				medians.append(_percentile(times, 0.5))
			print("| %s | %s | %s | %s |" % [area, test[0], test[1], _format_spread(medians)])
			viewport.queue_free()
			await _wait_frames(4)
			_free_way()
			_finished += 1


func _wait_frames(count: int) -> void:
	for i in count:
		await process_frame
		_collect_gpu_times()
	RenderingServer.force_sync()


func _percentile(values: Array[float], fraction: float) -> float:
	if values.is_empty():
		return 0.0
	var sorted := values.duplicate()
	sorted.sort()
	return sorted[mini(int(sorted.size() * fraction), sorted.size() - 1)]


func _format_spread(medians: Array[float]) -> String:
	if medians.max() == 0.0:
		return "-"
	return "%.0f (%.0f-%.0f)" % [_percentile(medians, 0.5), medians.min(), medians.max()]
