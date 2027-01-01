extends SceneTree
## Test of the example shaders for blocks in res://demos/block_shaders (fork addition, see FORK.md). Exits with 1 if
## anything is wrong. Checks that the code on the page doc/source/blocky_shaders.md is the code of the demo, and that the
## lamp in the closed cave of the demo gives the expected voxel light, and none to the cave beside it.
##   godot --headless --path project -s res://tests/block_shaders_demo.gd
## With a renderer (a window opens for a while), it also checks the pixels: the lamp must light what its voxel light
## reaches and nothing else, and the shadow of leaves must move with the wind. A folder can be given to save screenshots:
##   godot --path project --resolution 960x540 -s res://tests/block_shaders_demo.gd -- --screenshots=<folder>

const DEMO := "res://demos/block_shaders/"
const DOC := "../doc/source/blocky_shaders.md"
## These must be on the page as a whole. Other code on the page must be a part of the script of the demo.
const DOCUMENTED_SHADERS: PackedStringArray = ["block_data.gdshaderinc", "block_terrain.gdshader", "block_water.gdshader"]
const WorldGenerator := preload("res://demos/block_shaders/world_generator.gd")
const LAMP_EMISSION := 14
const TIMEOUT_FRAMES := 20000
const SETTLE_FRAMES := 60

var _demo: Node3D
var _tool: VoxelTool
var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _run() -> void:
	_check_documentation()

	_demo = load(DEMO + "block_shaders.tscn").instantiate()
	root.add_child(_demo)
	_tool = _demo.terrain.get_voxel_tool()
	_tool.channel = VoxelBuffer.CHANNEL_TYPE
	if await _wait_until_ready():
		_check_cave_light(LAMP_EMISSION)
		if DisplayServer.get_name() == "headless":
			print("No renderer: pixels are not checked")
		else:
			await _run_with_renderer()

	_demo.queue_free()
	await process_frame
	if not _failed:
		print("Block shaders demo test passed")
	quit(1 if _failed else 0)


func _check_documentation() -> void:
	var page := _read(ProjectSettings.globalize_path("res://").path_join(DOC))
	var script := _read(DEMO + "block_shaders.gd")
	var shaders := {}
	for file in DOCUMENTED_SHADERS:
		shaders[_read(DEMO + file)] = file
	var found := {}
	var snippet_count := 0
	# Every second part is inside a code block
	var parts := page.split("\n```")
	_check(parts.size() % 2 == 1, "a code block of the page is not closed")
	for i in range(1, parts.size(), 2):
		# The first line is the language
		var code := parts[i].substr(parts[i].find("\n") + 1) + "\n"
		if shaders.has(code):
			found[shaders[code]] = true
		elif script.contains("\n" + code):
			snippet_count += 1
		else:
			_check(false, "code of the page is not in the demo:\n" + code)
	for file in DOCUMENTED_SHADERS:
		_check(found.has(file), "the page does not have the code of " + file)
	_check(snippet_count > 0, "the page has no part of the script of the demo")


func _read(path: String) -> String:
	var text := FileAccess.get_file_as_string(path)
	_check(not text.is_empty(), "can't read " + path)
	return text.replace("\r\n", "\n")


## Waits until everything is loaded, lit and meshed.
func _wait_until_ready() -> bool:
	var settled_frames := 0
	var bounds: AABB = _demo.terrain.bounds
	for i in TIMEOUT_FRAMES:
		await process_frame
		var stats: Dictionary = _demo.terrain.get_statistics()
		var is_busy: bool = (stats["light_queued_blocks"] + stats["light_unlit_blocks"] + stats["light_tasks_running"] > 0
				or not _demo.terrain.is_area_meshed(bounds))
		settled_frames = 0 if is_busy else settled_frames + 1
		if settled_frames >= SETTLE_FRAMES:
			return true
	_check(false, "timed out waiting for the terrain")
	return false


## Calls `action` with the position of every voxel of a cave.
func _for_each_voxel(cave: AABB, action: Callable) -> void:
	for z in range(int(cave.position.z), int(cave.end.z)):
		for y in range(int(cave.position.y), int(cave.end.y)):
			for x in range(int(cave.position.x), int(cave.end.x)):
				action.call(Vector3i(x, y, z))


func _check_cave_light(emission: int) -> void:
	var lit_count := [0]
	_for_each_voxel(WorldGenerator.LIT_CAVE, func(pos: Vector3i) -> void:
		if _tool.get_voxel(pos) != WorldGenerator.AIR:
			return
		var to_lamp := (pos - WorldGenerator.CAVE_LAMP).abs()
		var light := _tool.get_voxel_light(pos)
		var expected := Vector2i(0, maxi(emission - to_lamp.x - to_lamp.y - to_lamp.z, 0))
		lit_count[0] += int(light.y > 0)
		_check(light == expected, "light at %s is %s, expected %s" % [pos, light, expected]))
	_check((lit_count[0] > 0) == (emission > 0), "%s voxels have light" % lit_count[0])
	_for_each_voxel(WorldGenerator.DARK_CAVE, func(pos: Vector3i) -> void:
		var light := _tool.get_voxel_light(pos)
		_check(light == Vector2i(), "light at %s in the dark cave is %s" % [pos, light]))


func _run_with_renderer() -> void:
	await _save_screenshots()

	# Halos and screen space reflections spread light over the screen, which is not what is checked here
	_demo.environment.glow_enabled = false
	_demo.environment.ssr_enabled = false
	_demo.time_of_day = 12.0
	_look_at_cave()
	_check_cave_pixels(await _render(), true)
	_demo.set_view("dark cave")
	_check(_get_brightest(await _render()) == 0.0, "the cave without a lamp is not black")
	await _check_wind()

	# Without the lamp, the same pixels must be black
	_look_at_cave()
	_tool.set_voxel(WorldGenerator.CAVE_LAMP, WorldGenerator.AIR)
	for i in SETTLE_FRAMES:
		await process_frame
	if await _wait_until_ready():
		_check_cave_light(0)
		_check_cave_pixels(await _render(), false)


## From the dark end, so that both dark and lit parts of the floor are visible.
func _look_at_cave() -> void:
	_demo.camera.look_at_from_position(Vector3(1, -10.5, -1), Vector3(-12, -12, -4))


## Compares pixels of the floor of the cave with the voxel light above it.
func _check_cave_pixels(image: Image, has_lamp: bool) -> void:
	var cave := WorldGenerator.LIT_CAVE
	var camera: Camera3D = _demo.camera
	var y := int(cave.position.y)
	var lit_count := 0
	var dark_count := 0
	# Brightness of the pixels by light level
	var brightness := {}
	for z in range(int(cave.position.z) + 1, int(cave.end.z) - 1):
		for x in range(int(cave.position.x) + 1, int(cave.end.x) - 1):
			var point := Vector3(x + 0.5, y, z + 0.5)
			if camera.is_position_behind(point):
				continue
			var pixel := Vector2i(camera.unproject_position(point))
			if not Rect2i(Vector2i(), image.get_size()).has_point(pixel):
				continue
			# Light is smooth: the neighbors count too. Blocks standing on the floor could hide it
			var highest := 0
			var is_free := true
			for dz in range(-1, 2):
				for dx in range(-1, 2):
					var pos := Vector3i(x + dx, y, z + dz)
					is_free = is_free and _tool.get_voxel(pos) == WorldGenerator.AIR
					highest = maxi(highest, _tool.get_voxel_light(pos).y)
			if not is_free:
				continue
			var color := image.get_pixelv(pixel)
			var value := maxf(maxf(color.r, color.g), color.b)
			if highest == 0:
				dark_count += 1
				_check(value == 0.0, "the floor at %s has no light, but its pixel is %s" % [point, color])
			else:
				var level := _tool.get_voxel_light(Vector3i(x, y, z)).y
				if level >= 3:
					lit_count += 1
					_check(value > 0.02, "the floor at %s has light %s, but its pixel is %s" % [point, level, color])
					brightness[level] = maxf(brightness.get(level, 0.0), value)
	print("Floor of the cave: %s lit and %s dark pixels checked, brightness by light level %s"
			% [lit_count, dark_count, brightness])
	_check(dark_count >= 10, "not enough dark pixels to check")
	_check((lit_count >= 10) == has_lamp, "%s lit pixels" % lit_count)


## Looks at the ground from below the leaves of a tree, so only their shadow is visible.
func _check_wind() -> void:
	_demo.time_of_day = 10.0
	_demo.camera.look_at_from_position(Vector3(-9, 2.7, 3), Vector3(-9, 0, 3), Vector3.FORWARD)
	var changed := await _get_changed_pixel_ratio("shadow")
	_check(changed > 0.005, "the shadow of the leaves does not move")
	_demo.terrain_material.set_shader_parameter("wind_strength", 0.0)
	var changed_without_wind := await _get_changed_pixel_ratio("")
	_check(changed_without_wind == 0.0, "the shadow of the leaves moves without wind")
	_demo.terrain_material.set_shader_parameter("wind_strength", 1.0)
	print("Pixels of the shadow that changed: %.4f with wind, %.4f without" % [changed, changed_without_wind])


func _get_changed_pixel_ratio(screenshot_name: String) -> float:
	var before := await _render()
	await create_timer(0.7).timeout
	var after := await _render()
	if screenshot_name != "":
		_save(before, screenshot_name + "_1")
		_save(after, screenshot_name + "_2")
	var count := 0
	for y in before.get_height():
		for x in before.get_width():
			var a := before.get_pixel(x, y)
			var b := after.get_pixel(x, y)
			if absf(a.r - b.r) + absf(a.g - b.g) + absf(a.b - b.b) > 0.1:
				count += 1
	return count / float(before.get_width() * before.get_height())


func _get_brightest(image: Image) -> float:
	var brightest := 0.0
	for y in image.get_height():
		for x in image.get_width():
			var color := image.get_pixel(x, y)
			brightest = maxf(brightest, maxf(maxf(color.r, color.g), color.b))
	return brightest


func _render() -> Image:
	# Let materials, shadows and the sky follow
	for i in 30:
		await process_frame
	await RenderingServer.frame_post_draw
	return root.get_texture().get_image()


func _save_screenshots() -> void:
	for view_and_hour: Array in [
			["overview", 10.0], ["overview", 17.5], ["overview", 0.0], ["water", 14.0],
			["water", 0.0], ["shiny", 10.0], ["shiny", 0.0], ["cave", 12.0], ["dark cave", 12.0]]:
		_demo.set_view(view_and_hour[0])
		_demo.time_of_day = view_and_hour[1]
		_save(await _render(), "%s_%04.1fh" % [view_and_hour[0].replace(" ", "_"), view_and_hour[1]])
	_demo.set_view("plants")
	_demo.time_of_day = 10.0
	for i in 2:
		_save(await _render(), "plants_%s" % (i + 1))
		await create_timer(0.7).timeout


func _save(image: Image, screenshot_name: String) -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--screenshots="):
			var path := arg.trim_prefix("--screenshots=").path_join(screenshot_name + ".png")
			_check(image.save_png(path) == OK, "can't save " + path)
