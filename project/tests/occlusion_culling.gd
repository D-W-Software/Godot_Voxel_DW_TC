extends SceneTree
## Scene test for VoxelTerrain.occlusion_culling_enabled (fork addition, see FORK.md). Builds a blocky terrain with
## ground below Y = 0 and a closed cave under the camera, and checks that the cave's mesh block is meshed but hidden;
## then the same with a shaft from the surface into the cave, and checks that it is shown. Exits with 1 on failure.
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


func _mesh_block_names(terrain: VoxelTerrain, flags: int) -> Dictionary:
	var names := {}
	var node := terrain.convert_to_nodes(flags)
	for child in node.get_children():
		names[String(child.name)] = true
	node.free()
	return names
