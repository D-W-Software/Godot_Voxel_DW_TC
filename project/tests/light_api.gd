extends SceneTree
## Light API test (fork addition, see FORK.md): a VoxelTerrain with light_enabled over flat ground, a light source
## placed in the air above it and then removed. Checks the light VoxelTool.get_voxel_light reads around it once
## VoxelTerrain.block_light_changed says the block is lit. Exits with 1 if anything is wrong.
##   godot --headless --path project -s res://tests/light_api.gd

const AIR := 0
const STONE := 1
const LAMP := 2
const LAMP_EMISSION := 14
const LAMP_POS := Vector3i(4, 6, 4)
const TIMEOUT_FRAMES := 3000
## Frames without block_light_changed after which the terrain's light is taken as settled.
const SETTLE_FRAMES := 60

var _terrain: VoxelTerrain
var _notified := {}
var _frames_since_notified := 0
var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _check(ok: bool, what: String) -> void:
	if not ok:
		_failed = true
		printerr("FAIL: ", what)


func _make_terrain() -> VoxelTerrain:
	var library := VoxelBlockyLibrary.new()
	var air := VoxelBlockyModelEmpty.new()
	var stone := VoxelBlockyModelCube.new()
	var lamp := VoxelBlockyModelCube.new()
	lamp.light_emission = LAMP_EMISSION
	library.models = [air, stone, lamp]

	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	mesher.light_enabled = true

	var generator := VoxelGeneratorFlat.new()
	generator.channel = VoxelBuffer.CHANNEL_TYPE
	generator.voxel_type = STONE
	generator.height = 0.0

	var terrain := VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 32
	terrain.light_enabled = true
	terrain.block_light_changed.connect(_on_block_light_changed)
	return terrain


func _on_block_light_changed(bpos: Vector3i) -> void:
	_notified[bpos] = true
	_frames_since_notified = 0


## Waits until the block holding `pos` was lit (block_light_changed), then until no block's light changed for
## SETTLE_FRAMES frames and no task is left, which can take longer on a busy computer (while blocks are still loading
## around it, later lighting passes refine its light).
## Returns false on timeout.
func _wait_lit(pos: Vector3i) -> bool:
	var bpos := Vector3i((Vector3(pos) / _terrain.get_data_block_size()).floor())
	for i in TIMEOUT_FRAMES:
		if _notified.has(bpos) and _frames_since_notified >= SETTLE_FRAMES:
			return true
		if VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"] > 0:
			_frames_since_notified = 0
		_frames_since_notified += 1
		await process_frame
	printerr("FAIL: timed out waiting for block_light_changed on ", bpos)
	return false


## Block light expected around the lamp in the air above the ground (air has light_opacity 0: 1 level per voxel).
## `emission` 0 means no lamp.
func _check_block_light(vt: VoxelTool, emission: int, what: String) -> void:
	for dz in range(-3, 4):
		for dy in range(-3, 4):
			for dx in range(-3, 4):
				var pos := LAMP_POS + Vector3i(dx, dy, dz)
				var expected: int = maxi(0, emission - (absi(dx) + absi(dy) + absi(dz)))
				var light: Vector2i = vt.get_voxel_light(pos)
				_check(light.y == expected, "%s: block light at %s is %d, expected %d" % [what, pos, light.y, expected])
				var level := expected / 15.0
				var color := vt.get_voxel_light_color(pos)
				_check(color.is_equal_approx(Color(level, level, level)),
						"%s: block light color at %s is %s, expected %s" % [what, pos, color, level])
				if emission == 0:
					# Without the lamp (which blocks light) the sky goes straight down to the ground
					_check(light.x == 15, "%s: sky light at %s is %d, expected 15" % [what, pos, light.x])


func _run() -> void:
	# VoxelToolBuffer reads the light channel of a buffer: sky light in the high 4 bits, block light in the low 4
	var buffer := VoxelBuffer.new()
	buffer.create(4, 4, 4)
	buffer.set_voxel((12 << 4) | 7, 1, 2, 3, VoxelBuffer.CHANNEL_DATA5)
	var bt := buffer.get_voxel_tool()
	_check(bt.get_voxel_light(Vector3i(1, 2, 3)) == Vector2i(12, 7), "VoxelToolBuffer.get_voxel_light")
	_check(bt.get_voxel_light(Vector3i(0, 0, 0)) == Vector2i(0, 0), "VoxelToolBuffer.get_voxel_light unlit")
	_check(bt.get_voxel_light_color(Vector3i(1, 2, 3)).is_equal_approx(Color(7 / 15.0, 7 / 15.0, 7 / 15.0)),
			"VoxelToolBuffer.get_voxel_light_color without color")
	# Colored light has 16 bits: sky light, red, green and blue, 4 bits each. The strongest color is the block light
	buffer.set_channel_depth(VoxelBuffer.CHANNEL_DATA5, VoxelBuffer.DEPTH_16_BIT)
	buffer.set_voxel((12 << 12) | (3 << 8) | (9 << 4) | 15, 1, 2, 3, VoxelBuffer.CHANNEL_DATA5)
	_check(bt.get_voxel_light(Vector3i(1, 2, 3)) == Vector2i(12, 15), "VoxelToolBuffer.get_voxel_light colored")
	_check(bt.get_voxel_light_color(Vector3i(1, 2, 3)).is_equal_approx(Color(0.2, 0.6, 1)),
			"VoxelToolBuffer.get_voxel_light_color")
	_check(bt.get_voxel_light_color(Vector3i(0, 0, 0)) == Color(0, 0, 0), "VoxelToolBuffer.get_voxel_light_color unlit")

	_terrain = _make_terrain()
	root.add_child(_terrain)
	_terrain.add_child(VoxelViewer.new())
	var vt := _terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE

	# Initial light: open sky, no block light
	if await _wait_lit(LAMP_POS):
		_check(vt.is_area_editable(AABB(LAMP_POS - Vector3i(4, 4, 4), Vector3i(9, 9, 9))), "area loaded")
		_check_block_light(vt, 0, "before")
		_check(vt.get_voxel_light(LAMP_POS - Vector3i(0, LAMP_POS.y + 1, 0)) == Vector2i(0, 0), "stone is dark")

		# Place a light source
		_notified.clear()
		vt.set_voxel(LAMP_POS, LAMP)
		if await _wait_lit(LAMP_POS):
			_check_block_light(vt, LAMP_EMISSION, "lamp placed")

			# Remove it
			_notified.clear()
			vt.set_voxel(LAMP_POS, AIR)
			if await _wait_lit(LAMP_POS):
				_check_block_light(vt, 0, "lamp removed")
			else:
				_failed = true
		else:
			_failed = true
	else:
		_failed = true

	print("Light API test ", "FAILED" if _failed else "passed")
	quit(1 if _failed else 0)
