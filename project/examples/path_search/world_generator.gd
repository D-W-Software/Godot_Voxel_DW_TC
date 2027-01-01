extends VoxelGeneratorScript
## The small world of the demo: 48 x 48 voxels with two hills, a wall with gaps and a door, a platform with stairs and a
## column to climb, a pond with an island, a closed room and voxels that nobody may touch. The top of the flat ground is
## at y = 0.

const AIR := 0
const GROUND := 1
const HALF := 2
const STONE := 3
const COLUMN := 4
const WATER := 5
const DOOR := 6
const FORBIDDEN := 7

const SIZE := 48
const BOUNDS := AABB(Vector3(0, -16, 0), Vector3(SIZE, 32, SIZE))

## Middle of each hill (X and Z), height and width
const HILLS: Array[Vector4] = [Vector4(9, 9, 5.0, 5.0), Vector4(37, 38, 4.0, 4.5)]
const WALL_HEIGHT := 3
## Goes through the whole world along X
const WALL_Z := 22
## Too narrow for wide agents
const NARROW_GAP := Vector3i(20, 0, WALL_Z)
const WIDE_GAPS: Array[Rect2i] = [Rect2i(6, WALL_Z, 3, 1), Rect2i(41, WALL_Z, 2, 1)]
## Two voxels high, with stone above
const DOOR_POSITION := Vector3i(30, 0, WALL_Z)
const PLATFORM := AABB(Vector3(20, 0, 8), Vector3(8, 4, 7))
## Goes down from the platform along X, by half a voxel each
const STAIRS := Rect2i(28, 10, 7, 3)
const COLUMN_POSITION := Vector3i(19, 0, 11)
const POND := AABB(Vector3(4, -3, 28), Vector3(11, 3, 11))
const ISLAND := Rect2i(9, 33, 2, 2)
const ROOM := Rect2i(39, 4, 7, 7)
## In the wall of the room
const ROOM_WALL := Vector3i(39, 0, 7)
## Ground that is forbidden, with a narrow way through its middle
const FORBIDDEN_GROUND := Rect2i(20, 28, 5, 7)
const FORBIDDEN_POSITIONS: Array[Vector2i] = [
	Vector2i(17, 18), Vector2i(33, 25), Vector2i(27, 25), Vector2i(12, 24), Vector2i(36, 16), Vector2i(29, 41),
	Vector2i(18, 43), Vector2i(31, 5),
]


func _get_used_channels_mask() -> int:
	return 1 << VoxelBuffer.CHANNEL_TYPE


func _generate_block(buffer: VoxelBuffer, origin: Vector3i, _lod: int) -> void:
	var size := buffer.get_size()
	for z in size.z:
		for x in size.x:
			for y in size.y:
				var type := _get_voxel(origin + Vector3i(x, y, z))
				if type != AIR:
					buffer.set_voxel(type, x, y, z, VoxelBuffer.CHANNEL_TYPE)


func _get_voxel(pos: Vector3i) -> int:
	var column := Vector2i(pos.x, pos.z)
	var center := Vector3(pos) + Vector3(0.5, 0.5, 0.5)

	if pos.y < 0:
		if POND.has_point(center) and not ISLAND.has_point(column):
			return WATER
		if pos.y == -1 and FORBIDDEN_GROUND.has_point(column) and pos.x != FORBIDDEN_GROUND.get_center().x:
			return FORBIDDEN
		return GROUND

	if pos.y < WALL_HEIGHT:
		if pos.x == DOOR_POSITION.x and pos.z == DOOR_POSITION.z:
			return DOOR if pos.y < 2 else STONE
		if pos.z == WALL_Z:
			var is_gap := pos.x == NARROW_GAP.x
			for gap in WIDE_GAPS:
				is_gap = is_gap or gap.has_point(column)
			return AIR if is_gap else STONE
		if ROOM.has_point(column) and not ROOM.grow(-1).has_point(column):
			return STONE

	if PLATFORM.has_point(center):
		return STONE
	if column == Vector2i(COLUMN_POSITION.x, COLUMN_POSITION.z) and pos.y < PLATFORM.size.y:
		return COLUMN
	if pos.y == 0 and column in FORBIDDEN_POSITIONS:
		return FORBIDDEN
	# In halves of a voxel
	var height := 0
	if STAIRS.has_point(column):
		height = int(PLATFORM.size.y) * 2 - 1 - (pos.x - STAIRS.position.x)
	else:
		height = _get_hill_height(column)
	if pos.y * 2 + 1 < height:
		return GROUND
	return HALF if pos.y * 2 + 1 == height else AIR


func _get_hill_height(column: Vector2i) -> int:
	var height := 0.0
	for hill in HILLS:
		var distance := Vector2(column).distance_to(Vector2(hill.x, hill.y))
		height += hill.z * exp(-0.5 * (distance * distance) / (hill.w * hill.w))
	return floori(height * 2.0)
