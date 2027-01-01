extends VoxelGeneratorScript
## The small world of the demo: flat ground with a pond, trees, plants and a few blocks to look at, hills around it, and
## two closed caves below, of which only one has a lamp. The top of the flat ground is at y = 0.

const AIR := 0
const STONE := 1
const GRASS := 2
const DIRT := 3
const WOOD := 4
const LEAVES := 5
const PLANT := 6
const LAMP := 7
const METAL := 8
const TILES := 9
## Fluids need a model per level. The world only has full water, which is the last level.
const SHALLOW_WATER := 10
const WATER := 11

const POND := AABB(Vector3(2, -5, 2), Vector3(11, 5, 10))
## Both caves are the same size, with one block of stone between them.
const LIT_CAVE := AABB(Vector3(-20, -13, -6), Vector3(26, 4, 7))
const DARK_CAVE := AABB(Vector3(-20, -13, 2), Vector3(26, 4, 7))
const CAVE_LAMP := Vector3i(-18, -13, -3)
## Lower corners of the trunks
const TREES: Array[Vector3i] = [Vector3i(-6, 0, 5), Vector3i(-13, 0, -7), Vector3i(-3, 0, 13)]
## No plants here, to see the shadow of the leaves
const CLEARING := AABB(Vector3(-13, -1, -1), Vector3(7, 3, 7))

const BLOCKS := {
	Vector3i(0, 0, -5): METAL,
	Vector3i(0, 1, -5): METAL,
	Vector3i(1, 0, -5): METAL,
	Vector3i(3, 0, -6): LAMP,
	Vector3i(5, 0, -5): TILES,
	Vector3i(5, 1, -5): TILES,
	Vector3i(6, 0, -5): TILES,
	Vector3i(8, 0, -5): STONE,
	Vector3i(8, 1, -5): STONE,
	Vector3i(9, 0, -5): STONE,
	Vector3i(-3, 0, 1): WOOD,
	Vector3i(-3, 1, 1): LAMP,
	Vector3i(14, 0, 6): LAMP,
	CAVE_LAMP: LAMP,
	Vector3i(-12, -13, -6): METAL,
	Vector3i(-12, -12, -6): METAL,
	Vector3i(-13, -13, -6): TILES,
}


func _get_used_channels_mask() -> int:
	return 1 << VoxelBuffer.CHANNEL_TYPE


func _generate_block(buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
	var size := buffer.get_size()
	for z in size.z:
		for x in size.x:
			var ground := get_ground_height(origin.x + x, origin.z + z)
			for y in size.y:
				var pos := origin + Vector3i(x, y, z)
				var type := _get_voxel(pos, ground)
				if type != AIR:
					buffer.set_voxel(type, x, y, z, VoxelBuffer.CHANNEL_TYPE)


static func get_ground_height(x: int, z: int) -> int:
	var hills := clampf((maxf(absf(x), absf(z)) - 18.0) / 14.0, 0.0, 1.0)
	return roundi(hills * (6.0 + 3.0 * sin(x * 0.17) + 3.0 * cos(z * 0.13)))


func _get_voxel(pos: Vector3i, ground: int) -> int:
	if BLOCKS.has(pos):
		return BLOCKS[pos]
	var center := Vector3(pos) + Vector3(0.5, 0.5, 0.5)
	if POND.has_point(center):
		# Deeper from one side to the other
		return WATER if pos.y >= -1 - (pos.x - int(POND.position.x)) / 2 else STONE
	if LIT_CAVE.has_point(center) or DARK_CAVE.has_point(center):
		return AIR
	if pos.y < ground:
		if pos.y == ground - 1:
			return GRASS
		return DIRT if pos.y >= ground - 3 else STONE

	for tree in TREES:
		var from_tree := pos - tree
		if from_tree.x == 0 and from_tree.z == 0 and from_tree.y < 5:
			return WOOD
		if Vector3(from_tree - Vector3i(0, 5, 0)).length() < 2.6 and from_tree.y >= 3:
			return LEAVES
	if pos.y == ground and hash(Vector2i(pos.x, pos.z)) % 4 == 0 and _can_have_plant(center):
		return PLANT
	return AIR


func _can_have_plant(pos: Vector3) -> bool:
	return not CLEARING.has_point(pos) and not POND.has_point(pos + Vector3.DOWN)
