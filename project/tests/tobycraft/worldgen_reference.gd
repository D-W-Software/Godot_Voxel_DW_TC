extends VoxelGeneratorScript
## TEST FIXTURE, not shipped: the parity reference for VoxelGeneratorTobyCraft (see parity.gd and FORK.md).
## A copy of TobyCraft's `game/features/world/worldgen.gd` (D-W-Software/TobyCraft-Godot, commit 6475dbd), reduced
## to the part the native generator ports (l.120-869): noise setup, climate, heights, biomes, surface blocks, the
## column fill, caves, ravines, stone blobs and ores. Copied verbatim except: `_init` takes the block-id table, the
## ore and stone blob lists and the Underrock ore map the native generator takes instead of the game's Registry;
## `_carve_caves` leaves out the cave biome floors and roofs it collects for decoration; `_generate_block` leaves out
## Chime Geodes and stops before decoration, trees and structures, `_generate_flat` before plants, trees and
## structures (none of which is ported yet); fields only those use are left out.

const SEA_LEVEL := 0
const WORLD_BOTTOM := -64
const WORLD_TOP := 192
const TREE_CELL := 6
## M110 world types, chosen when a world is made (World meta "world_type"; old worlds = default).
const TYPES := ["default", "flat", "large_biomes", "tall_peaks", "islands"]
const FLAT_TOP := 4          ## flat worlds: the grass layer
const TALL_CAP := 170.0      ## tall peaks: heights ease towards this (trees still fit under WORLD_TOP)
const TALL_GAIN := 2.2

enum Biome { OCEAN, BEACH, GRASSLAND, FOREST, BIRCH_FOREST, CONIFEROUS, JUNGLE, SAVANNA, DESERT, TUNDRA, SWAMP, MOUNTAINS, MAPLE_FOREST,
	BLOSSOM_GROVE, MANGROVE_MIRE, SHADE_WOOD, REDROCK_MESA, FUNGAL_ISLE, FROST_SPIRES, DAPPLED_FOREST, RIVER, DEEP_OCEAN,
	MEADOW, FLOWER_FIELD, WINDSWEPT_HILLS, OLD_PINEWOOD, SNOWY_PINEWOOD, STONY_SHORE, SPARSE_JUNGLE }  ## M156 RIVER, M157 DEEP_OCEAN, M159 the rest
## M141 variant noise thresholds (WorldGen._n_var, one 2D sample a column).
const FUNGAL_V := 0.62     ## fungal isles rise from deep sea where the variant noise is above this
const MESA_V := 0.3        ## desert climate above this: redrock mesa (terraced hills)
const MESA_LIFT := 28.0
const UNDERROCK_TOP := -8  ## M141: Underrock fills the stone below this (cave_biomes worlds)

var seed_value: int
var world_type := "default"    ## M110
var flat_structures := false   ## M110: flat worlds with ruins, hamlets, trees and plants
var _n_cont := FastNoiseLite.new()
var _n_hill := FastNoiseLite.new()
var _n_mount := FastNoiseLite.new()
var _n_temp := FastNoiseLite.new()
var _n_humid := FastNoiseLite.new()
var _n_cave_a := FastNoiseLite.new()
var _n_cave_b := FastNoiseLite.new()
var _n_detail := FastNoiseLite.new()

# voxel ids
var AIR := 0
var STONE: int; var DIRT: int; var GRASS: int; var SNOWY_GRASS: int; var SAND: int; var DESERT_SAND: int
var GRAVEL: int; var CLAY: int; var SANDSTONE: int; var DESERT_STONE: int; var BEDROCK: int; var ICE: int
var WATER: int; var LAVA: int; var SNOW_BLOCK: int
var ORES: Array = []  # [voxel, clusters per 16^3, cluster size, y_min, y_max]
var STONE_BLOBS: Array = []  ## M153 [voxel, chance in 100 per 16^3 cell, y_min, y_max] (block def "stone_blob")
var rivers := false   ## M156: winding river channels cut through the land (World.FEATURES "rivers")
var ravines := false  ## M156: deep, narrow ravines underground (World.FEATURES "ravines")
var _n_river := FastNoiseLite.new()
const RIVER_W := 0.045   ## M156 river noise below this (absolute) is the channel and its banks
const RAVINE_CELL := 96
const RAVINE_CHANCE := 0.3
var stone_palette := false   ## M153: big blobs of granite, marble, slate, tuff, basalt (World.FEATURES "stone_palette")
## M141: World.FEATURES "new_biomes" (Blossom Grove, Mangrove Mire, Shade Wood, Redrock Mesa, Fungal Isle, Frost Spires,
## Dappled Forest) and "cave_biomes" (Underrock below y -8 with its ores, Chime Geodes, Mossdeep / Spire / Sulfur caves).
## Both false for worlds made before them, so their unexplored land generates exactly as it always did.
var new_biomes := false
var cave_biomes := false
## M128: clay under swamp ground, and clay and gravel in patches on shallow lake and river beds. Set by World from the save's
## "features" ("swamp_clay"), so older worlds' unexplored ground matches what they were made with.
var swamp_clay := false
var _n_var := FastNoiseLite.new()     ## M141 surface variant noise (new biomes)
var _n_cbio := FastNoiseLite.new()    ## M141 cave biome noise
var _n_aqui := FastNoiseLite.new()    ## M157 aquifer noise (flooded cave pockets)
var _n_var2 := FastNoiseLite.new()    ## M159 second variant noise (biome splits)
var more_biomes := false  ## M159: seven more surface biomes split from older ones (World.FEATURES "more_biomes")
var deep_ocean := false  ## M157: ocean deeper than DEEP_OCEAN_H is its own biome (World.FEATURES "deep_ocean")
var aquifers := false    ## M157: caves under some land fill with water below a local water table (FEATURES "aquifers")
const DEEP_OCEAN_H := -24
const AQUI_N := 0.3       ## aquifer noise above this: a flooded region
var UNDERROCK: int; var MUD: int; var MANGROVE_ROOTS: int; var FUNGAL_TURF: int; var RED_SAND: int
var MESA_BANDS: PackedInt32Array
var UNDER_ORE := {}      ## M141 ore voxel -> its Underrock twin


func _init(p_seed := 12345, ids: Dictionary = {}, p_type := "default", p_flat_structures := false) -> void:
	seed_value = p_seed
	world_type = p_type if p_type in TYPES else "default"
	flat_structures = p_flat_structures
	_setup_noise()
	STONE = ids.stone; DIRT = ids.dirt; GRASS = ids.grass
	SNOWY_GRASS = ids.snowy_grass; SAND = ids.sand; DESERT_SAND = ids.desert_sand
	GRAVEL = ids.gravel; CLAY = ids.clay; SANDSTONE = ids.sandstone
	DESERT_STONE = ids.desert_stone; BEDROCK = ids.bedrock; ICE = ids.ice
	WATER = ids.water; SNOW_BLOCK = ids.snow_block
	UNDERROCK = ids.underrock; MUD = ids.mud; FUNGAL_TURF = ids.fungal_turf; RED_SAND = ids.red_sand
	MESA_BANDS = PackedInt32Array(ids.mesa_bands)
	LAVA = ids.lava
	ORES = ids.ores
	STONE_BLOBS = ids.stone_blobs
	UNDER_ORE = ids.underrock_ores


func _setup_noise() -> void:
	var i := 0
	for n: FastNoiseLite in [_n_cont, _n_hill, _n_mount, _n_temp, _n_humid, _n_cave_a, _n_cave_b, _n_detail]:
		n.seed = seed_value + i * 7919
		n.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
		i += 1
	_n_cont.frequency = 0.0018
	_n_cont.fractal_type = FastNoiseLite.FRACTAL_FBM
	_n_cont.fractal_octaves = 4
	_n_hill.frequency = 0.012
	_n_hill.fractal_octaves = 3
	_n_mount.frequency = 0.004
	_n_mount.fractal_type = FastNoiseLite.FRACTAL_RIDGED
	_n_mount.fractal_octaves = 4
	_n_temp.frequency = 0.0012
	_n_humid.frequency = 0.0015
	_n_cave_a.frequency = 0.03
	_n_cave_b.frequency = 0.03
	_n_detail.frequency = 0.08
	if world_type == "large_biomes":  # M110
		_n_temp.frequency *= 0.25
		_n_humid.frequency *= 0.25
	# M159 biome splits (seeded apart too)
	_n_var2.seed = seed_value + 13 * 7919
	_n_var2.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
	_n_var2.frequency = 0.004
	_n_var2.fractal_octaves = 2
	# M157 aquifers (seeded apart too)
	_n_aqui.seed = seed_value + 12 * 7919
	_n_aqui.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
	_n_aqui.frequency = 0.008
	# M156 rivers (seeded apart too)
	_n_river.seed = seed_value + 11 * 7919
	_n_river.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
	_n_river.frequency = 0.0022
	_n_river.fractal_octaves = 2
	_n_river.offset = Vector3(4100.5 + float(seed_value % 997) * 3.1, 0.0, -2900.5 - float(seed_value % 991) * 2.7)  # noise is 0 at the origin: no river through every spawn
	# M141 (seeded apart from the loop above, so none of the older noises change)
	_n_var.seed = seed_value + 8 * 7919
	_n_var.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
	_n_var.fractal_octaves = 2
	_n_var.frequency = 0.0035 * (0.25 if world_type == "large_biomes" else 1.0)
	_n_cbio.seed = seed_value + 9 * 7919
	_n_cbio.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
	_n_cbio.fractal_octaves = 1
	_n_cbio.frequency = 0.006


func _get_used_channels_mask() -> int:
	return 1 << VoxelBuffer.CHANNEL_TYPE


# ------------------------------------------------------------------ climate / height
func climate(x: float, z: float) -> Vector2:
	return Vector2(_n_temp.get_noise_2d(x, z), _n_humid.get_noise_2d(x, z))


func height_at(x: float, z: float) -> int:
	if new_biomes and world_type != "flat":
		var h := _lifted(x, z, _base_height(x, z))
		return _river_cut(x, z, h) if rivers else h
	return _base_height(x, z)


## M156: how near the middle of a river channel (x, z) lies: 1 at the middle, 0 at the banks' edge and beyond.
func river_t(x: float, z: float) -> float:
	var n := absf(_n_river.get_noise_2d(x, z))
	return 1.0 - n / RIVER_W if n < RIVER_W else 0.0


## M156: land lowered into a river channel (a few blocks under sea level at the middle, sloping banks); rivers fade
## out into high ground instead of cutting through mountains.
func _river_cut(x: float, z: float, h: int) -> int:
	if world_type != "default" and world_type != "large_biomes" or h < SEA_LEVEL - 2:
		return h
	var t := river_t(x, z)
	if t <= 0.0:
		return h
	var fade := clampf(float(SEA_LEVEL + 50 - h) / 30.0, 0.0, 1.0)
	var blend := smoothstep(0.0, 0.55, t) * fade
	var bed := float(SEA_LEVEL - 1) - 3.0 * t
	return int(floor(lerpf(float(h), bed, blend)))


## M141: new-biome land: fungal isles rise out of the deep sea, redrock mesas stand in terraces.
func _lifted(x: float, z: float, h: int) -> int:
	var v := _n_var.get_noise_2d(x, z)
	if v > FUNGAL_V and h < SEA_LEVEL - 10:
		var t := smoothstep(FUNGAL_V, FUNGAL_V + 0.1, v) * clampf(float(SEA_LEVEL - 10 - h) / 8.0, 0.0, 1.0)
		return int(floor(lerpf(h, SEA_LEVEL + 4 + (v - FUNGAL_V) * 20.0, t)))
	if v > MESA_V and h > SEA_LEVEL + 1:
		var cl := climate(x, z)
		if cl.x > 0.4 and cl.y < -0.05:
			var lift := smoothstep(MESA_V, MESA_V + 0.22, v) * MESA_LIFT
			return h + int(floor(lift / 5.0)) * 5  # flat-topped terraces
	return h


func _base_height(x: float, z: float) -> int:
	if world_type != "default" and world_type != "large_biomes":
		return _typed_height(x, z)
	var c := _n_cont.get_noise_2d(x, z)           # -1..1, ocean below ~-0.15
	var h := c * 60.0 + 6.0
	h += _n_hill.get_noise_2d(x, z) * 8.0 * clampf(c + 0.6, 0.0, 1.0)
	var m := _n_mount.get_noise_2d(x, z)
	var mount := clampf((m - 0.2) / 0.8, 0.0, 1.0)
	h += mount * mount * 90.0 * clampf(c + 0.3, 0.0, 1.0)
	return int(floor(h))


## M110: heights for flat, tall peaks and islands worlds (default is height_at's own code, left as it was).
func _typed_height(x: float, z: float) -> int:
	match world_type:
		"flat":
			return FLAT_TOP
		"islands":
			# Smaller continents pushed down below the sea, so only their tops break the surface.
			var c := _n_cont.get_noise_2d(x * 2.5, z * 2.5) - 0.3
			return int(floor(_shape_height(x, z, c)))
		"tall_peaks":
			var h := _shape_height(x, z, _n_cont.get_noise_2d(x, z))
			if h > 0.0:
				h = TALL_CAP * tanh(h * TALL_GAIN / TALL_CAP)
			return int(floor(h))
	return int(floor(_shape_height(x, z, _n_cont.get_noise_2d(x, z))))


func _shape_height(x: float, z: float, c: float) -> float:
	var h := c * 60.0 + 6.0
	h += _n_hill.get_noise_2d(x, z) * 8.0 * clampf(c + 0.6, 0.0, 1.0)
	var m := _n_mount.get_noise_2d(x, z)
	var mount := clampf((m - 0.2) / 0.8, 0.0, 1.0)
	h += mount * mount * 90.0 * clampf(c + 0.3, 0.0, 1.0)
	return h


## M110: tall peaks worlds put the mountain biome, rock and snow lines higher up.
func _peak_lift() -> int:
	return 50 if world_type == "tall_peaks" else 0


func biome_at(x: float, z: float, h: int) -> int:
	if new_biomes:
		return _split(_biome_new(x, z, h), x, z, h) if more_biomes else _biome_new(x, z, h)
	if h < SEA_LEVEL - 3:
		return Biome.OCEAN
	if h <= SEA_LEVEL + 1:
		var cl0 := climate(x, z)
		return Biome.SWAMP if cl0.y > 0.35 and cl0.x > -0.2 else Biome.BEACH
	if h > 70 + _peak_lift():
		return Biome.MOUNTAINS
	var cl := climate(x, z)
	var t := cl.x
	var hu := cl.y
	if t < -0.38:
		return Biome.TUNDRA if hu < 0.1 else Biome.CONIFEROUS
	if t < -0.12:
		return Biome.CONIFEROUS if hu > -0.1 else Biome.MAPLE_FOREST
	if t > 0.4:
		if hu < -0.05:
			return Biome.DESERT
		return Biome.JUNGLE if hu > 0.3 else Biome.SAVANNA
	if hu > 0.25:
		return Biome.FOREST if t < 0.15 else Biome.SWAMP if hu > 0.5 else Biome.FOREST
	if hu > 0.0:
		return Biome.BIRCH_FOREST if t < 0.05 else Biome.FOREST
	return Biome.GRASSLAND


## M141: the new-biome version of biome_at (old worlds never call it). The older biomes keep their climate bands;
## the variant noise turns parts of them into the new ones.
func _biome_new(x: float, z: float, h: int) -> int:
	var v := _n_var.get_noise_2d(x, z)
	if rivers and h < SEA_LEVEL and h >= SEA_LEVEL - 4 and river_t(x, z) > 0.35:
		return Biome.RIVER  # M156
	if v > FUNGAL_V and h >= SEA_LEVEL - 2 and _base_height(x, z) < SEA_LEVEL - 10:
		return Biome.FUNGAL_ISLE
	if h < SEA_LEVEL - 3:
		return Biome.DEEP_OCEAN if deep_ocean and h < DEEP_OCEAN_H else Biome.OCEAN  # M157
	var cl := climate(x, z)
	var t := cl.x
	var hu := cl.y
	if h <= SEA_LEVEL + 1:
		if hu > 0.35 and t > -0.2:
			return Biome.MANGROVE_MIRE if v > 0.1 and t > 0.15 else Biome.SWAMP
		return Biome.BEACH
	if t > 0.4 and hu < -0.05 and v > MESA_V:
		return Biome.REDROCK_MESA
	if h > 70 + _peak_lift():
		return Biome.MOUNTAINS
	if t < -0.38:
		if hu < 0.1:
			return Biome.FROST_SPIRES if v > 0.25 else Biome.TUNDRA
		return Biome.CONIFEROUS
	if t < -0.12:
		return Biome.CONIFEROUS if hu > -0.1 else Biome.MAPLE_FOREST
	if t > 0.4:
		if hu < -0.05:
			return Biome.DESERT
		return Biome.JUNGLE if hu > 0.3 else Biome.SAVANNA
	if hu > 0.25:
		if t >= 0.15 and hu > 0.5:
			return Biome.MANGROVE_MIRE if v > 0.1 and t > 0.25 else Biome.SWAMP
		return Biome.SHADE_WOOD if v > 0.3 else (Biome.DAPPLED_FOREST if v < -0.35 else Biome.FOREST)
	if hu > 0.0:
		if t < 0.05:
			return Biome.BLOSSOM_GROVE if v < -0.3 else Biome.BIRCH_FOREST
		return Biome.SHADE_WOOD if v > 0.3 else (Biome.DAPPLED_FOREST if v < -0.35 else Biome.FOREST)
	return Biome.DAPPLED_FOREST if v < -0.5 else Biome.GRASSLAND


## M159: some older biomes give way, here and there, to a variant of themselves.
func _split(b: int, x: float, z: float, h: int) -> int:
	match b:
		Biome.GRASSLAND:
			if h > 28 + _peak_lift() / 2:
				return Biome.MEADOW
			return Biome.FLOWER_FIELD if _n_var2.get_noise_2d(x, z) > 0.4 else b
		Biome.MOUNTAINS:
			return Biome.WINDSWEPT_HILLS if _n_var2.get_noise_2d(x, z) < -0.3 else b
		Biome.CONIFEROUS:
			if climate(x, z).x < -0.33:
				return Biome.SNOWY_PINEWOOD
			return Biome.OLD_PINEWOOD if _n_var2.get_noise_2d(x, z) > 0.35 else b
		Biome.BEACH:
			return Biome.STONY_SHORE if _n_var2.get_noise_2d(x, z) < -0.35 else b
		Biome.JUNGLE:
			return Biome.SPARSE_JUNGLE if _n_var2.get_noise_2d(x, z) < -0.25 else b
	return b


## M157: the open sea, shallow or deep.
static func is_ocean(b: int) -> bool:
	return b == Biome.OCEAN or b == Biome.DEEP_OCEAN


func surface_blocks(biome: int, h: int) -> PackedInt32Array:
	## [top, filler, deep] voxel ids
	match biome:
		Biome.OCEAN: return PackedInt32Array([SAND if h > -12 else GRAVEL, SAND, STONE])
		Biome.DEEP_OCEAN: return PackedInt32Array([GRAVEL if (h & 3) != 0 else CLAY, GRAVEL, STONE])  # M157
		Biome.BEACH: return PackedInt32Array([SAND, SAND, SANDSTONE])
		Biome.DESERT: return PackedInt32Array([DESERT_SAND, DESERT_SAND, DESERT_STONE])
		Biome.TUNDRA: return PackedInt32Array([SNOWY_GRASS, DIRT, STONE])
		Biome.MOUNTAINS:
			var lift := _peak_lift()
			return PackedInt32Array([SNOWY_GRASS if h > 95 + lift else (STONE if h > 82 + lift else GRASS), DIRT if h <= 82 + lift else STONE, STONE])
		Biome.SWAMP: return PackedInt32Array([GRASS, DIRT, CLAY])
		Biome.MANGROVE_MIRE: return PackedInt32Array([MUD, MUD, CLAY])
		Biome.FUNGAL_ISLE: return PackedInt32Array([FUNGAL_TURF if h >= SEA_LEVEL else SAND, DIRT, STONE])
		Biome.FROST_SPIRES: return PackedInt32Array([SNOW_BLOCK, DIRT, STONE])
		Biome.REDROCK_MESA: return PackedInt32Array([RED_SAND, RED_SAND, STONE])
		Biome.SNOWY_PINEWOOD: return PackedInt32Array([SNOWY_GRASS, DIRT, STONE])  # M159
		Biome.STONY_SHORE: return PackedInt32Array([STONE if h >= SEA_LEVEL - 1 else GRAVEL, GRAVEL, STONE])
		Biome.WINDSWEPT_HILLS: return PackedInt32Array([STONE if (h * 7) % 5 < 2 else (GRAVEL if (h * 3) % 7 == 0 else GRASS), DIRT, STONE])
		_: return PackedInt32Array([GRASS, DIRT, STONE])


# ------------------------------------------------------------------ hashing
static func hash3(x: int, y: int, z: int, s: int) -> int:
	var h := (x * 73856093) ^ (y * 19349663) ^ (z * 83492791) ^ (s * 2654435761)
	h = (h ^ (h >> 13)) * 1274126177
	return (h ^ (h >> 16)) & 0x7fffffff


# ------------------------------------------------------------------ generation
func _generate_block(out: VoxelBuffer, origin: Vector3i, lod: int) -> void:
	if lod != 0:
		return
	var size := out.get_size()
	var oy := origin.y
	if oy >= WORLD_TOP or oy + size.y <= WORLD_BOTTOM:
		return
	if world_type == "flat":
		_generate_flat(out, origin, size)
		return
	# Column pass: heights and biomes for this 16x16 area.
	var heights := PackedInt32Array()
	heights.resize(size.x * size.z)
	var biomes := PackedInt32Array()
	biomes.resize(size.x * size.z)
	var max_h := -100000
	var min_h := 100000
	for lz in size.z:
		for lx in size.x:
			var wx := origin.x + lx
			var wz := origin.z + lz
			var h := height_at(wx, wz)
			var bi := biome_at(wx, wz, h)
			heights[lz * size.x + lx] = h
			biomes[lz * size.x + lx] = bi
			max_h = maxi(max_h, h)
			min_h = mini(min_h, h)
			_fill_column(out, origin, lx, lz, h, bi, size.y)
	if oy < max_h - 4:
		_carve_caves(out, origin, size, heights)
		if ravines:
			_carve_ravines(out, origin, size, heights)  # M156
		# (parity fixture: Chime Geodes, caves.geodes, are left out)
		if stone_palette:
			_place_stone_blobs(out, origin, size)  # M153 (before the ores, which go only into plain stone)
		_place_ores(out, origin, size)
	# (parity fixture: decoration, trees and structures end here)


func _generate_flat(out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
	var oy := origin.y
	for layer: Array in [[FLAT_TOP - 5, BEDROCK], [FLAT_TOP - 4, STONE], [FLAT_TOP - 3, DIRT], [FLAT_TOP - 2, DIRT],
			[FLAT_TOP - 1, DIRT], [FLAT_TOP, GRASS]]:
		var ly: int = int(layer[0]) - oy
		if ly >= 0 and ly < size.y:
			out.fill_area(int(layer[1]), Vector3i(0, ly, 0), Vector3i(size.x, ly + 1, size.z))
	# (parity fixture: plants, trees and structures end here)


func _fill_column(out: VoxelBuffer, origin: Vector3i, lx: int, lz: int, h: int, bi: int, sy: int) -> void:
	var oy := origin.y
	var top_local := h - oy  # local y of the surface voxel
	var sb := surface_blocks(bi, h)
	# deep stone (or desert stone etc.)
	var stone_top := mini(top_local - 4, sy)
	if stone_top > 0:
		out.fill_area(sb[2] if bi in [Biome.DESERT, Biome.BEACH] else STONE, Vector3i(lx, 0, lz), Vector3i(lx + 1, stone_top, lz + 1))
		if cave_biomes:  # M141: Underrock below about y -8, its top edge a little ragged
			var under_hi := mini(UNDERROCK_TOP - hash3(origin.x + lx, 3, origin.z + lz, seed_value) % 3 - oy, stone_top)
			if under_hi > 0:
				out.fill_area(UNDERROCK, Vector3i(lx, 0, lz), Vector3i(lx + 1, under_hi, lz + 1))
	var filler_lo := maxi(top_local - 4, 0)
	var filler_hi := mini(top_local, sy)
	if filler_hi > filler_lo:
		out.fill_area(sb[1], Vector3i(lx, filler_lo, lz), Vector3i(lx + 1, filler_hi, lz + 1))
	var clay_bed := false
	var gravel_bed := false
	if swamp_clay:
		if bi == Biome.SWAMP:
			# Swamps: clay under one layer of dirt.
			var clay_hi := mini(top_local - 1, sy)
			if clay_hi > filler_lo:
				out.fill_area(CLAY, Vector3i(lx, filler_lo, lz), Vector3i(lx + 1, clay_hi, lz + 1))
		elif h < SEA_LEVEL and h >= SEA_LEVEL - 6 and not is_ocean(bi) and bi != Biome.DESERT:
			# Shallow lake and river beds: clay in patches about 4 blocks across.
			var gx := origin.x + lx
			var gz := origin.z + lz
			var patch := hash3(floori(gx / 4.0), 7, floori(gz / 4.0), seed_value) % 4
			clay_bed = patch == 0
			gravel_bed = patch == 1  # gravel too, for flint
			if (clay_bed or gravel_bed) and filler_hi > maxi(top_local - 2, 0):
				out.fill_area(CLAY if clay_bed else GRAVEL, Vector3i(lx, maxi(top_local - 2, 0), lz), Vector3i(lx + 1, filler_hi, lz + 1))
	if top_local >= 0 and top_local < sy:
		var top := sb[0]
		if h < SEA_LEVEL and top == GRASS:
			top = CLAY if clay_bed else (GRAVEL if gravel_bed else DIRT)
		out.set_voxel(top, lx, top_local, lz)
	# water above ground up to sea level
	if h < SEA_LEVEL:
		var w_lo := maxi(top_local + 1, 0)
		var w_hi := mini(SEA_LEVEL - oy + 1, sy)
		if w_hi > w_lo:
			out.fill_area(WATER, Vector3i(lx, w_lo, lz), Vector3i(lx + 1, w_hi, lz + 1))
		if bi == Biome.TUNDRA or bi == Biome.FROST_SPIRES or (is_ocean(bi) and climate(origin.x + lx, origin.z + lz).x < -0.45):
			var ice_y := SEA_LEVEL - oy
			if ice_y >= 0 and ice_y < sy:
				out.set_voxel(ICE, lx, ice_y, lz)
	if bi == Biome.REDROCK_MESA:  # M141: the hill under the red sand is banded fired clay
		var y0 := maxi(oy, SEA_LEVEL - 6)
		var y1 := mini(h - 2, oy + sy - 1)
		for y in range(y0, y1 + 1):
			out.set_voxel(MESA_BANDS[posmod(y, MESA_BANDS.size())], lx, y - oy, lz)
	# bedrock floor
	var b_y := WORLD_BOTTOM - oy
	if b_y >= 0 and b_y < sy:
		out.fill_area(BEDROCK, Vector3i(lx, b_y, lz), Vector3i(lx + 1, b_y + 1, lz + 1))
		var r := hash3(origin.x + lx, 0, origin.z + lz, seed_value) % 3
		if b_y + 1 + r <= sy and r > 0:
			out.fill_area(BEDROCK, Vector3i(lx, b_y + 1, lz), Vector3i(lx + 1, b_y + 1 + r, lz + 1))
	if b_y > 0:  # whole block is below bottom
		out.fill_area(AIR, Vector3i(lx, 0, lz), Vector3i(lx + 1, mini(b_y, sy), lz + 1))


func _carve_caves(out: VoxelBuffer, origin: Vector3i, size: Vector3i, heights: PackedInt32Array) -> void:
	# Sample two 3D noises on a 4-voxel lattice and interpolate; caves where both are near zero.
	const S := 4
	var nx := size.x / S + 1
	var ny := size.y / S + 1
	var nz := size.z / S + 1
	var va := PackedFloat32Array(); va.resize(nx * ny * nz)
	var vb := PackedFloat32Array(); vb.resize(nx * ny * nz)
	for iz in nz:
		for iy in ny:
			for ix in nx:
				var wx := origin.x + ix * S
				var wy := (origin.y + iy * S) * 1.6
				var wz := origin.z + iz * S
				var i := (iz * ny + iy) * nx + ix
				va[i] = _n_cave_a.get_noise_3d(wx, wy, wz)
				vb[i] = _n_cave_b.get_noise_3d(wx, wy, wz)
	var lava_y := WORLD_BOTTOM + 10
	# (parity fixture: the cave biome floors and roofs collected here for decoration are left out)
	for lz in size.z:
		var fz := float(lz) / S
		var iz0 := lz / S
		var tz := fz - iz0
		for lx in size.x:
			var fx := float(lx) / S
			var ix0 := lx / S
			var tx := fx - ix0
			var col_top := heights[lz * size.x + lx] - origin.y - 3
			var ymax := mini(size.y, col_top)
			var table := -100000  # M157: cave air at or below this y fills with water
			if aquifers:
				var an := _n_aqui.get_noise_2d(origin.x + lx, origin.z + lz)
				if an > AQUI_N:
					table = -10 - int((an - AQUI_N) * 70.0)
			for ly in ymax:
				var wy := origin.y + ly
				if wy <= WORLD_BOTTOM + 3:
					continue
				var iy0 := ly / S
				var ty := float(ly) / S - iy0
				var a := _tri(va, nx, ny, ix0, iy0, iz0, tx, ty, tz)
				if absf(a) > 0.09:
					continue
				var b := _tri(vb, nx, ny, ix0, iy0, iz0, tx, ty, tz)
				if absf(b) > 0.09:
					continue
				var cur := out.get_voxel(lx, ly, lz)
				if cur == WATER or cur == BEDROCK:
					continue
				if wy <= table and wy > lava_y + 4:
					out.set_voxel(WATER, lx, ly, lz)  # M157 a flooded pocket
					continue
				out.set_voxel(LAVA if wy <= lava_y else AIR, lx, ly, lz)
	# (parity fixture: cave biome and Hush decoration of the floors and roofs end here)


func _tri(v: PackedFloat32Array, nx: int, ny: int, x: int, y: int, z: int, tx: float, ty: float, tz: float) -> float:
	var i000 := (z * ny + y) * nx + x
	var i100 := i000 + 1
	var i010 := i000 + nx
	var i110 := i010 + 1
	var i001 := i000 + nx * ny
	var i101 := i001 + 1
	var i011 := i001 + nx
	var i111 := i011 + 1
	var a := lerpf(lerpf(v[i000], v[i100], tx), lerpf(v[i010], v[i110], tx), ty)
	var b := lerpf(lerpf(v[i001], v[i101], tx), lerpf(v[i011], v[i111], tx), ty)
	return lerpf(a, b, tz)


## M156: one ravine at most per RAVINE_CELL square: a long, narrow, deep cut along a wavy line, widest in the middle of
## its length and height, that never comes within 6 blocks of the surface (so no sea pours in). Pieces are carved
## from every ravine that can reach them, so they join up across chunk edges.
func ravine_in_cell(cx: int, cz: int) -> Dictionary:
	var h := hash3(cx, 61, cz, seed_value)
	if float(h % 1000) / 1000.0 >= RAVINE_CHANCE:
		return {}
	var a := Vector2(cx * RAVINE_CELL + (h >> 4) % RAVINE_CELL, cz * RAVINE_CELL + (h >> 11) % RAVINE_CELL)
	var ang := float((h >> 18) % 628) / 100.0
	var length := 50.0 + float(hash3(cx, 62, cz, seed_value) % 40)
	var bottom := -30 + hash3(cx, 63, cz, seed_value) % 45
	var tall := 22 + hash3(cx, 64, cz, seed_value) % 14
	return {"a": a, "dir": Vector2(cos(ang), sin(ang)), "len": length, "bottom": bottom, "tall": tall,
		"phase": float(h % 97) / 10.0}


func _carve_ravines(out: VoxelBuffer, origin: Vector3i, size: Vector3i, heights: PackedInt32Array) -> void:
	var reach := RAVINE_CELL + 100
	var c0 := Vector2i(floori(float(origin.x - reach) / RAVINE_CELL), floori(float(origin.z - reach) / RAVINE_CELL))
	var c1 := Vector2i(floori(float(origin.x + size.x + reach) / RAVINE_CELL), floori(float(origin.z + size.z + reach) / RAVINE_CELL))
	for cz in range(c0.y, c1.y + 1):
		for cx in range(c0.x, c1.x + 1):
			var rv := ravine_in_cell(cx, cz)
			if rv.is_empty():
				continue
			var bottom: int = rv.bottom
			var top: int = bottom + int(rv.tall)
			if origin.y > top or origin.y + size.y <= bottom:
				continue
			var a: Vector2 = rv.a
			var dir: Vector2 = rv.dir
			var b: Vector2 = a + dir * float(rv.len)
			var lo := Vector2(minf(a.x, b.x), minf(a.y, b.y)) - Vector2(8, 8)
			var hi := Vector2(maxf(a.x, b.x), maxf(a.y, b.y)) + Vector2(8, 8)
			if hi.x < origin.x or lo.x > origin.x + size.x or hi.y < origin.z or lo.y > origin.z + size.z:
				continue
			for lz in size.z:
				for lx in size.x:
					var p := Vector2(origin.x + lx, origin.z + lz) - a
					var along := p.dot(dir)
					if along < 0.0 or along > float(rv.len):
						continue
					var t := along / float(rv.len)
					var side := dir.x * p.y - dir.y * p.x - 3.0 * sin(t * 5.0 + float(rv.phase))
					var w := 1.0 + 3.2 * sin(PI * t)
					if absf(side) > w:
						continue
					var col_top := mini(top, heights[lz * size.x + lx] - 6)
					var mid := (bottom + col_top) * 0.5
					var half := maxf(1.0, (col_top - bottom) * 0.5)
					for y in range(maxi(bottom, origin.y), mini(col_top, origin.y + size.y - 1) + 1):
						var k := (float(y) - mid) / half
						if absf(side) > w * (1.0 - 0.55 * k * k):
							continue
						var ly := y - origin.y
						var cur := out.get_voxel(lx, ly, lz)
						if cur == STONE or cur == UNDERROCK or cur == DIRT or cur == GRAVEL or cur == CLAY or cur == DESERT_STONE or cur == SANDSTONE:
							out.set_voxel(AIR if y > -52 else LAVA, lx, ly, lz)


## M153: each 16^3 cell may hold one blob of each palette stone (chance, depth range); a blob is a squashed ball of
## radius 3-6 that replaces plain stone only. Blobs from neighbouring cells reach in, so they are seamless.
const BLOB_R := 6
func _place_stone_blobs(out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
	if out.is_uniform(VoxelBuffer.CHANNEL_TYPE) and out.get_voxel(0, 0, 0) != STONE:
		return  # all air (or all water): nothing to replace
	var c0 := Vector3i((origin.x - BLOB_R) >> 4, (origin.y - BLOB_R) >> 4, (origin.z - BLOB_R) >> 4)
	var c1 := Vector3i((origin.x + size.x + BLOB_R) >> 4, (origin.y + size.y + BLOB_R) >> 4, (origin.z + size.z + BLOB_R) >> 4)
	for cz in range(c0.z, c1.z + 1):
		for cy in range(c0.y, c1.y + 1):
			for cx in range(c0.x, c1.x + 1):
				var k := 0
				for o: Array in STONE_BLOBS:
					k += 1
					var h := hash3(cx, cy, cz, seed_value + 9001 + k * 37)
					if h % 100 >= int(o[1]):
						continue
					var wy: int = cy * 16 + (h >> 8) % 16
					if wy < int(o[2]) or wy > int(o[3]):
						continue
					var ctr := Vector3i(cx * 16 + (h >> 12) % 16, wy, cz * 16 + (h >> 16) % 16)
					var r := 3 + (h >> 20) % 4
					var r2 := float(r * r)
					var lo := (ctr - Vector3i(r, r, r) - origin).max(Vector3i.ZERO)
					var hi := (ctr + Vector3i(r, r, r) - origin).min(size - Vector3i.ONE)
					for z in range(lo.z, hi.z + 1):
						for y in range(lo.y, hi.y + 1):
							for x in range(lo.x, hi.x + 1):
								var d := Vector3(x + origin.x - ctr.x, (y + origin.y - ctr.y) * 1.4, z + origin.z - ctr.z)
								var wob := posmod((x + origin.x) * 7 + (y + origin.y) * 13 + (z + origin.z) * 5 + h, 5)  # by world position: no seams
								if d.length_squared() > r2 - float(wob):
									continue
								if out.get_voxel(x, y, z) == STONE:
									out.set_voxel(int(o[0]), x, y, z)


func _place_ores(out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
	var bx := origin.x >> 4
	var by := origin.y >> 4
	var bz := origin.z >> 4
	var k := 0
	for o in ORES:
		k += 1
		var ymin: int = o[3]
		var ymax: int = o[4]
		if origin.y + size.y < ymin or origin.y > ymax:
			continue
		for c in int(o[1]):
			var hsh := hash3(bx, by, bz, seed_value + k * 131 + c * 17)
			var x := hsh % 16
			var y := (hsh >> 4) % 16
			var z := (hsh >> 8) % 16
			if origin.y + y < ymin or origin.y + y > ymax:
				continue
			for n in int(o[2]):
				var hh := hash3(bx * 31 + c, by * 17 + n, bz, seed_value + k)
				var px := clampi(x + (hh % 3) - 1 + (n % 2), 0, 15)
				var py := clampi(y + ((hh >> 3) % 3) - 1, 0, 15)
				var pz := clampi(z + ((hh >> 6) % 3) - 1 + (n / 3) % 2, 0, 15)
				var cur := out.get_voxel(px, py, pz)
				if cur == STONE:
					out.set_voxel(o[0], px, py, pz)
				elif cur == UNDERROCK and UNDER_ORE.has(o[0]):  # M141 (only cave_biomes worlds have Underrock)
					out.set_voxel(UNDER_ORE[o[0]], px, py, pz)
