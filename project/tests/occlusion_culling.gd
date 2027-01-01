extends SceneTree
## Scene test for VoxelTerrain.occlusion_culling_enabled (fork addition, see FORK.md). Builds a blocky terrain with
## ground below Y = 0 and a closed cave under the camera, and checks that the cave's mesh block is meshed but hidden;
## then the same with a shaft from the surface into the cave, and checks that it is shown. Also checks that nothing the
## camera can see gets hidden with camera offsets, an orthogonal camera, no camera, a camera outside of the blocks,
## several viewers and blocks that only have collision, and that the search covers only the box of the viewers. Exits
## with 1 on failure.
##   godot --headless --path project -s res://tests/occlusion_culling.gd

const AIR := 0
const STONE := 1
const CAVE_MIN := Vector3i(0, -48, 0)
const CAVE_MAX := Vector3i(32, -36, 32)
const SHAFT_MIN := Vector3i(6, -36, 6)
const SHAFT_MAX := Vector3i(10, 0, 10)
const CAMERA_POSITION := Vector3(8, 6, 8)
## Mesh block holding the cave's floor below the shaft
const CAVE_BLOCK := Vector3i(0, -3, 0)
## Only limits how long a failing check waits
const TIMEOUT_MSEC := 20000


## Solid ground with two open areas, 32 voxels wide along X and far from each other.
class TwoAreasGenerator extends VoxelGeneratorScript:
	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		# Blocks 0, 1, 6 and 7 on X are open
		var bx := floori(origin.x / 16.0)
		if bx < 0 or bx > 7 or (bx > 1 and bx < 6):
			out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)


class CaveGenerator extends VoxelGeneratorScript:
	var with_shaft := false

	func _get_used_channels_mask() -> int:
		return 1 << VoxelBuffer.CHANNEL_TYPE

	func _generate_block(out_buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
		if origin.y >= 0:
			return
		out_buffer.fill(STONE, VoxelBuffer.CHANNEL_TYPE)
		_carve(out_buffer, origin, CAVE_MIN, CAVE_MAX)
		if with_shaft:
			_carve(out_buffer, origin, SHAFT_MIN, SHAFT_MAX)

	func _carve(out_buffer: VoxelBuffer, origin: Vector3i, box_min: Vector3i, box_max: Vector3i) -> void:
		var size := out_buffer.get_size()
		var a := (box_min - origin).clamp(Vector3i(), size)
		var b := (box_max - origin).clamp(Vector3i(), size)
		if a.x < b.x and a.y < b.y and a.z < b.z:
			out_buffer.fill_area(AIR, a, b, VoxelBuffer.CHANNEL_TYPE)


func _initialize() -> void:
	var failures := 0
	failures += await _run_case(false)
	failures += await _run_case(true)
	failures += await _run_camera_cases()
	failures += await _run_outside_case()
	failures += await _run_gap_case()
	failures += await _run_collision_only_case()
	failures += await _run_search_area_case()
	if failures == 0:
		print("OCCLUSION CULLING OK")
	quit(1 if failures > 0 else 0)


func _make_terrain(with_shaft: bool) -> VoxelTerrain:
	var library := VoxelBlockyLibrary.new()
	var models: Array[VoxelBlockyModel] = [VoxelBlockyModelEmpty.new(), VoxelBlockyModelCube.new()]
	library.models = models
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var generator := CaveGenerator.new()
	generator.with_shaft = with_shaft

	var terrain := VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = generator
	terrain.max_view_distance = 64
	terrain.generate_collisions = false
	terrain.occlusion_culling_enabled = true
	return terrain


func _run_case(with_shaft: bool) -> int:
	var name := "shaft" if with_shaft else "closed cave"
	var terrain := _make_terrain(with_shaft)
	root.add_child(terrain)

	var camera := Camera3D.new()
	root.add_child(camera)
	camera.position = CAMERA_POSITION
	camera.current = true

	var viewer := VoxelViewer.new()
	viewer.view_distance = 64
	camera.add_child(viewer)

	var area := AABB(Vector3(-32, -64, -32), Vector3(80, 80, 80))
	var frames := 0
	while not terrain.is_area_meshed(area) and frames < 3000:
		await process_frame
		frames += 1
	for i in 5:
		await process_frame

	var failures := 0
	if not terrain.is_area_meshed(area):
		push_error("%s: terrain not meshed after %d frames" % [name, frames])
		failures += 1

	var all_blocks := _mesh_block_names(terrain, VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
	var shown_blocks := _mesh_block_names(terrain, 0)
	var cave_block := "Block_%d_%d_%d" % [CAVE_BLOCK.x, CAVE_BLOCK.y, CAVE_BLOCK.z]
	var stats := terrain.get_statistics()
	print("%s: %d mesh blocks with a mesh, %d shown, %d hidden by occlusion culling (last pass %d us)" % [
		name, all_blocks.size(), shown_blocks.size(), stats.occlusion_culled_blocks, stats.time_occlusion_culling])

	if not all_blocks.has(cave_block):
		push_error("%s: the cave block %s has no mesh" % [name, cave_block])
		failures += 1
	elif shown_blocks.has(cave_block) != with_shaft:
		push_error("%s: the cave block is %s" % [name, "shown" if shown_blocks.has(cave_block) else "hidden"])
		failures += 1
	if not shown_blocks.has("Block_0_-1_0"):
		push_error("%s: the ground under the camera is hidden" % name)
		failures += 1

	# Turning culling off shows everything again
	terrain.occlusion_culling_enabled = false
	if _mesh_block_names(terrain, 0).size() != all_blocks.size():
		push_error("%s: blocks still hidden with culling off" % name)
		failures += 1

	terrain.queue_free()
	camera.queue_free()
	await process_frame
	return failures


## Changes of the camera above a closed cave. Each starts with the cave hidden.
func _run_camera_cases() -> int:
	var terrain := _make_terrain(false)
	root.add_child(terrain)
	var camera := _add_camera(CAMERA_POSITION, 64)
	var failures := 0

	failures += await _expect_hidden(terrain, true, "perspective camera")

	# The offsets move the viewpoint into the cave, the node stays above the ground
	camera.v_offset = -48.0
	failures += await _expect_cave_shown(terrain, "camera with an offset into the cave")
	camera.v_offset = 0.0
	failures += await _expect_hidden(terrain, true, "camera without offset")

	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	failures += await _expect_hidden(terrain, false, "orthogonal camera")
	camera.projection = Camera3D.PROJECTION_FRUSTUM
	failures += await _expect_hidden(terrain, true, "frustum camera")

	terrain.occlusion_culling_camera_path = NodePath("NoSuchCamera")
	failures += await _expect_hidden(terrain, false, "path without a camera")
	terrain.occlusion_culling_camera_path = terrain.get_path_to(camera)
	failures += await _expect_hidden(terrain, true, "path to the camera")

	terrain.queue_free()
	camera.queue_free()
	await process_frame
	return failures


## The camera leaves the top of the terrain, but stays closer to its blocks than the margin of the search.
func _run_outside_case() -> int:
	var terrain := _make_terrain(false)
	terrain.bounds = AABB(Vector3(-64, -64, -64), Vector3(128, 64, 128))
	root.add_child(terrain)
	var camera := _add_camera(Vector3(8, -0.5, 8), 64)
	var failures := 0

	failures += await _expect_hidden(terrain, true, "camera in the top block")
	camera.position.y = 0.5
	failures += await _expect_hidden(terrain, false, "camera just outside of the blocks")
	# No search runs while everything is shown, so one must run now
	camera.position.y = -0.5
	failures += await _expect_hidden(terrain, true, "camera back in the top block")

	terrain.queue_free()
	camera.queue_free()
	await process_frame
	return failures


## Ground loaded by another viewer, with no blocks between it and the blocks around the camera.
func _run_gap_case() -> int:
	var terrain := _make_terrain(false)
	terrain.max_view_distance = 128
	root.add_child(terrain)
	var camera := _add_camera(CAMERA_POSITION, 16)
	var other_viewer := VoxelViewer.new()
	other_viewer.view_distance = 16
	other_viewer.position = CAMERA_POSITION + Vector3(96, 0, 0)
	root.add_child(other_viewer)

	var failures := 0
	var meshed := func() -> bool:
		var names := _mesh_block_names(terrain, VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)
		return names.has("Block_0_-1_0") and names.has("Block_6_-1_0")
	if not await _wait_until(meshed):
		push_error("gap: terrain not meshed")
		failures += 1
	if _mesh_block_names(terrain, VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS).has("Block_3_-1_0"):
		push_error("gap: there are blocks between the viewers")
		failures += 1
	for i in 5:
		await process_frame
	if not _mesh_block_names(terrain, 0).has("Block_6_-1_0"):
		push_error("gap: the ground across the gap is hidden")
		failures += 1

	terrain.queue_free()
	camera.queue_free()
	other_viewer.queue_free()
	await process_frame
	return failures


## Two drawn areas with solid ground between them, which fills the whole terrain across. The ground hides the second
## area only while a viewer draws it, not while it only has collision.
func _run_collision_only_case() -> int:
	var terrain := _make_terrain(false)
	terrain.generator = TwoAreasGenerator.new()
	terrain.generate_collisions = true
	terrain.max_view_distance = 256
	terrain.bounds = AABB(Vector3(-32, -32, -32), Vector3(192, 64, 64))
	root.add_child(terrain)
	# Blocks -2 to 1 on X
	var camera := _add_camera(Vector3(8, 8, 8), 32)
	# Blocks 2 to 5
	var middle_viewer := VoxelViewer.new()
	middle_viewer.view_distance = 32
	middle_viewer.position = Vector3(72, 8, 8)
	middle_viewer.requires_visuals = false
	middle_viewer.requires_collisions = true
	root.add_child(middle_viewer)
	# Blocks 6 to 9
	var other_viewer := VoxelViewer.new()
	other_viewer.view_distance = 32
	other_viewer.position = Vector3(136, 8, 8)
	root.add_child(other_viewer)

	var failures := 0
	# The far wall of the second open area
	var wall_block := "Block_8_0_0"
	if not await _wait_until(func() -> bool: return terrain.is_area_meshed(AABB(Vector3(-32, -32, -32), Vector3(192, 64, 64)))):
		push_error("collision only: terrain not meshed")
		failures += 1
	# Longer than the longest delay of a search after block changes
	await create_timer(0.5).timeout
	if not _mesh_block_names(terrain, VoxelNode.NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS).has(wall_block):
		push_error("collision only: the second area has no mesh")
		failures += 1
	if not _mesh_block_names(terrain, 0).has(wall_block):
		push_error("collision only: the second area is hidden by blocks that are not drawn")
		failures += 1

	middle_viewer.requires_visuals = true
	if not await _wait_until(func() -> bool: return not _mesh_block_names(terrain, 0).has(wall_block)):
		push_error("collision only: the second area is not hidden by drawn blocks")
		failures += 1

	middle_viewer.requires_visuals = false
	if not await _wait_until(func() -> bool: return _mesh_block_names(terrain, 0).has(wall_block)):
		push_error("collision only: the second area is still hidden by blocks that are no longer drawn")
		failures += 1

	terrain.queue_free()
	camera.queue_free()
	middle_viewer.queue_free()
	other_viewer.queue_free()
	await process_frame
	return failures


## The search covers the box around the areas of all viewers, not everything within the maximum view distance.
func _run_search_area_case() -> int:
	var terrain := _make_terrain(false)
	terrain.max_view_distance = 128
	root.add_child(terrain)
	var camera := _add_camera(CAMERA_POSITION, 64)
	var failures := 0

	# A viewer loads `2 * distance / 16` blocks along each axis
	failures += await _expect_cells(terrain, 8 * 8 * 8, "one viewer")

	var viewer: VoxelViewer = camera.get_child(0)
	viewer.view_distance_vertical_ratio = 0.25
	failures += await _expect_cells(terrain, 8 * 2 * 8, "flat viewer")

	# Blocks -4 to 3 of the first viewer, and 4 to 5 of this one, on X
	var other_viewer := VoxelViewer.new()
	other_viewer.view_distance = 16
	other_viewer.position = CAMERA_POSITION + Vector3(80, 0, 0)
	root.add_child(other_viewer)
	failures += await _expect_cells(terrain, 10 * 2 * 8, "two viewers")

	other_viewer.queue_free()
	failures += await _expect_cells(terrain, 8 * 2 * 8, "second viewer removed")

	terrain.queue_free()
	camera.queue_free()
	await process_frame
	return failures


func _expect_cells(terrain: VoxelTerrain, expected: int, name: String) -> int:
	if await _wait_until(func() -> bool: return terrain.get_statistics().occlusion_culling_cells == expected):
		return 0
	push_error("%s: the search covers %d blocks instead of %d" % [
		name, terrain.get_statistics().occlusion_culling_cells, expected])
	return 1


func _add_camera(position: Vector3, view_distance: int) -> Camera3D:
	var camera := Camera3D.new()
	root.add_child(camera)
	camera.position = position
	camera.current = true
	var viewer := VoxelViewer.new()
	viewer.view_distance = view_distance
	camera.add_child(viewer)
	return camera


## Waits until some blocks are hidden, or none.
func _expect_hidden(terrain: VoxelTerrain, expected: bool, name: String) -> int:
	var check := func() -> bool: return (terrain.get_statistics().occlusion_culled_blocks > 0) == expected
	if await _wait_until(check):
		return 0
	push_error("%s: %s" % [name, "no block is hidden" if expected else "blocks are hidden"])
	return 1


func _expect_cave_shown(terrain: VoxelTerrain, name: String) -> int:
	var cave_block := "Block_%d_%d_%d" % [CAVE_BLOCK.x, CAVE_BLOCK.y, CAVE_BLOCK.z]
	if await _wait_until(func() -> bool: return _mesh_block_names(terrain, 0).has(cave_block)):
		return 0
	push_error("%s: the cave block is hidden" % name)
	return 1


func _wait_until(condition: Callable) -> bool:
	var deadline := Time.get_ticks_msec() + TIMEOUT_MSEC
	while not condition.call():
		if Time.get_ticks_msec() > deadline:
			return false
		await process_frame
	return true


func _mesh_block_names(terrain: VoxelTerrain, flags: int) -> Dictionary:
	var names := {}
	var node := terrain.convert_to_nodes(flags)
	for child in node.get_children():
		names[String(child.name)] = true
	node.free()
	return names
