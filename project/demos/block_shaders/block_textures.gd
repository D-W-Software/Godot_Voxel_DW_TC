extends RefCounted
## Makes the textures of the demo: an atlas of 4x4 tiles, and the normal map that goes with it.

const TILE_SIZE := 32
const ATLAS_SIZE_IN_TILES := Vector2i(4, 4)

const STONE := Vector2i(0, 0)
const GRASS_TOP := Vector2i(1, 0)
const GRASS_SIDE := Vector2i(2, 0)
const DIRT := Vector2i(3, 0)
const WOOD_SIDE := Vector2i(0, 1)
const WOOD_END := Vector2i(1, 1)
const LEAVES := Vector2i(2, 1)
const PLANT := Vector2i(3, 1)
const LAMP := Vector2i(0, 2)
const METAL := Vector2i(1, 2)
const TILES := Vector2i(2, 2)

var albedo: Texture2D
var normal: Texture2D

var _albedo_image: Image
var _normal_image: Image
var _noise := FastNoiseLite.new()


func _init() -> void:
	var size := ATLAS_SIZE_IN_TILES * TILE_SIZE
	_albedo_image = Image.create_empty(size.x, size.y, false, Image.FORMAT_RGBA8)
	_normal_image = Image.create_empty(size.x, size.y, false, Image.FORMAT_RGB8)
	_normal_image.fill(Color(0.5, 0.5, 1.0))

	_add_tile(STONE, _get_stone)
	_add_tile(GRASS_TOP, _get_grass)
	_add_tile(GRASS_SIDE, _get_grass_side)
	_add_tile(DIRT, _get_dirt)
	_add_tile(WOOD_SIDE, _get_wood_side)
	_add_tile(WOOD_END, _get_wood_end)
	_add_tile(LEAVES, _get_leaves)
	_add_tile(PLANT, _get_plant)
	_add_tile(LAMP, _get_lamp)
	_add_tile(METAL, _get_metal)
	_add_tile(TILES, _get_tiles)

	_albedo_image.generate_mipmaps()
	_normal_image.generate_mipmaps()
	albedo = ImageTexture.create_from_image(_albedo_image)
	normal = ImageTexture.create_from_image(_normal_image)


## `get_pixel` takes the coordinates of a pixel in the tile and returns [color, height from 0 to 1].
func _add_tile(tile: Vector2i, get_pixel: Callable) -> void:
	var heights := PackedFloat32Array()
	for y in TILE_SIZE:
		for x in TILE_SIZE:
			var pixel: Array = get_pixel.call(x, y)
			_albedo_image.set_pixelv(tile * TILE_SIZE + Vector2i(x, y), pixel[0])
			heights.append(pixel[1])
	for y in TILE_SIZE:
		for x in TILE_SIZE:
			# Tiles repeat, so the pixels after the last ones are the first ones
			var slope_x: float = (heights[y * TILE_SIZE + (x + 1) % TILE_SIZE]
					- heights[y * TILE_SIZE + posmod(x - 1, TILE_SIZE)])
			var slope_y: float = (heights[(y + 1) % TILE_SIZE * TILE_SIZE + x]
					- heights[posmod(y - 1, TILE_SIZE) * TILE_SIZE + x])
			# Y is up in normal maps, but down in images
			var n := Vector3(-slope_x, slope_y, 1.0).normalized() * 0.5 + Vector3(0.5, 0.5, 0.5)
			_normal_image.set_pixelv(tile * TILE_SIZE + Vector2i(x, y), Color(n.x, n.y, n.z))


## Noise from 0 to 1 that repeats every tile: it is sampled around a torus.
func _get_noise(x: float, y: float, frequency: float, layer: float) -> float:
	_noise.frequency = 1.0
	var a := x / TILE_SIZE * TAU
	var b := y / TILE_SIZE * TAU
	var radius := frequency / TAU
	return clampf(0.5 + 0.8 * _noise.get_noise_3d(
			(cos(a) + 0.5 * cos(b)) * radius + layer * 17.0,
			(sin(a) + 0.5 * sin(b)) * radius,
			(cos(b) - sin(b) + 0.5 * sin(a)) * radius), 0.0, 1.0)


func _get_random(x: int, y: int) -> float:
	return (hash(Vector2i(x, y)) & 0xffff) / 65535.0


func _get_stone(x: int, y: int) -> Array:
	var h := _get_noise(x, y, 5.0, 1.0) * 0.7 + _get_noise(x, y, 14.0, 2.0) * 0.3
	return [Color(0.42, 0.43, 0.46).lerp(Color(0.62, 0.62, 0.63), h), h]


func _get_grass(x: int, y: int) -> Array:
	var h := _get_noise(x, y, 6.0, 3.0) * 0.6 + _get_random(x, y) * 0.4
	return [Color(0.27, 0.38, 0.2).lerp(Color(0.44, 0.54, 0.31), h), h * 0.5]


func _get_dirt(x: int, y: int) -> Array:
	var h := _get_noise(x, y, 8.0, 4.0) * 0.7 + _get_random(x, y + 40) * 0.3
	return [Color(0.33, 0.25, 0.19).lerp(Color(0.52, 0.41, 0.31), h), h * 0.6]


func _get_grass_side(x: int, y: int) -> Array:
	# A straight band of grass that fades into the ground
	if _get_random(x, y + 80) > (y - 3.0) / 6.0:
		return _get_grass(x, y)
	return _get_dirt(x, y)


func _get_wood_side(x: int, y: int) -> Array:
	var h := 0.5 + 0.5 * sin(x * TAU / 8.0 + _get_noise(x, y, 3.0, 5.0) * 4.0)
	return [Color(0.35, 0.27, 0.2).lerp(Color(0.52, 0.42, 0.32), h), h * 0.6]


func _get_wood_end(x: int, y: int) -> Array:
	var h := 0.5 + 0.5 * sin(Vector2(x - 15.5, y - 15.5).length() * 1.3)
	return [Color(0.5, 0.4, 0.28).lerp(Color(0.68, 0.56, 0.4), h), h * 0.3]


func _get_leaves(x: int, y: int) -> Array:
	var h := _get_noise(x, y, 11.0, 6.0)
	var color := Color(0.16, 0.33, 0.14).lerp(Color(0.38, 0.56, 0.25), h)
	color.a = 1.0 if h > 0.36 else 0.0
	return [color, h]


func _get_plant(x: int, y: int) -> Array:
	# Blades going up from the bottom, thinner at their top
	var height := (TILE_SIZE - 1 - y) / float(TILE_SIZE)
	var color := Color(0.27, 0.38, 0.2).lerp(Color(0.58, 0.62, 0.36), height)
	color.a = 0.0
	for i in 7:
		var blade_height := 0.55 + 0.4 * _get_random(i, 200)
		var lean := (_get_random(i, 201) - 0.5) * 9.0
		var center := 4.0 + i * 4.0 + lean * height * height
		if height < blade_height and absf(x - center) < 1.6 * (1.0 - height / blade_height) + 0.55:
			color.a = 1.0
	return [color, 0.5]


func _get_lamp(x: int, y: int) -> Array:
	var from_center := Vector2(x - 15.5, y - 15.5).length() / 16.0
	return [Color(1.0, 0.9, 0.68).lerp(Color(0.95, 0.62, 0.3), clampf(from_center, 0.0, 1.0)), 0.5]


func _get_metal(x: int, y: int) -> Array:
	# Brushed plate with a groove around it
	var border := mini(mini(x, y), mini(TILE_SIZE - 1 - x, TILE_SIZE - 1 - y))
	var h := 0.0 if border == 0 else 0.5
	return [Color(0.72, 0.74, 0.77) * (0.6 if border == 0 else 0.95 + 0.05 * _get_random(0, y + 300)), h]


func _get_tiles(x: int, y: int) -> Array:
	# Four polished tiles, two light and two dark
	var is_dark := (x < 16) != (y < 16)
	var is_groove := x % 16 == 0 or y % 16 == 0
	var color := Color(0.16, 0.18, 0.22) if is_dark else Color(0.62, 0.6, 0.56)
	return [color * (0.6 if is_groove else 1.0) + Color(0, 0, 0, 1), 0.0 if is_groove else 0.5]
