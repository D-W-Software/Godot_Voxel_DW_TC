extends VoxelGeneratorScript
## TEST FIXTURE, not shipped: the parity reference for VoxelGeneratorTobyCraft (see parity.gd and FORK.md).
## A copy of TobyCraft's `game/features/world/worldgen.gd` (D-W-Software/TobyCraft-Godot, commit 6475dbd), with the
## generator helpers it calls copied in as inner classes at the end (`cave_gen.gd`, `hush_gen.gd`, `seabed.gd`,
## `canes.gd`, `flora.gd`: their generation parts). Copied verbatim except:
## - `_init` takes the block-id table (`ids`, also what VoxelGeneratorTobyCraft.block_ids gets) and reads it through
##   `Reg`, a stand-in for the game's Registry; the ore, stone blob and Underrock ore lists, the mesa bands, wild berries and
##   fruit trees, which the game builds from its Registry's blocks and crops, come from the table as they are.
## - Structures: `structures.gd` and the generation part of `hamlets.gd` (not its trade, folk and greeting statics) are
##   inner classes too, reading the game's Registry through `Reg` (`Registry.voxel_id(id, state)` reads the table's
##   "id:state" entry for a state other than 0; a crop's state count comes from the table's `crop_states`). The
##   generators of #26 (`SiteGen`, `DeepGen`, `ManorGen`) are stubs that never place anything, `gen is SpaceGen` (the
##   game's space generator, which this script never is) is `false`, and a hamlet's name (from `Exploration`) is left out, so those kinds stay off while every call to them stays in place.
## - In the helpers `R: Node` is `R: Reg`, Flora reads its ids and `is_replaceable` through `Reg` too, and the
##   runtime parts (random ticks, bone meal) are left out.
## `WorldGen` below is this script.
const WorldGen = preload("res://tests/tobycraft/worldgen_reference.gd")

const SEA_LEVEL := 0
const WORLD_BOTTOM := -64
const WORLD_TOP := 192
const TREE_CELL := 6

## M110 world types, chosen when a world is made (World meta "world_type"; old worlds = default).
const TYPES := ["default", "flat", "large_biomes", "tall_peaks", "islands"]
const TYPE_NAMES := {"default": "Default", "flat": "Flat", "large_biomes": "Large Biomes",
	"tall_peaks": "Tall Peaks", "islands": "Islands"}
const TYPE_INFO := {
	"default": "Rolling land, seas, forests and mountains.",
	"flat": "Level grass over dirt, stone and bedrock, with trees. No caves or ores: a world for building, best in Creative (metals and machines need ores).",
	"large_biomes": "Like Default, but every biome is four times as wide.",
	"tall_peaks": "Land climbs twice as high, with sheer peaks near the sky.",
	"islands": "Open sea dotted with islands of every size.",
}
const FLAT_TOP := 4          ## flat worlds: the grass layer
const TALL_CAP := 170.0      ## tall peaks: heights ease towards this (trees still fit under WORLD_TOP)
const TALL_GAIN := 2.2

enum Biome { OCEAN, BEACH, GRASSLAND, FOREST, BIRCH_FOREST, CONIFEROUS, JUNGLE, SAVANNA, DESERT, TUNDRA, SWAMP, MOUNTAINS, MAPLE_FOREST,
	BLOSSOM_GROVE, MANGROVE_MIRE, SHADE_WOOD, REDROCK_MESA, FUNGAL_ISLE, FROST_SPIRES, DAPPLED_FOREST, RIVER, DEEP_OCEAN,
	MEADOW, FLOWER_FIELD, WINDSWEPT_HILLS, OLD_PINEWOOD, SNOWY_PINEWOOD, STONY_SHORE, SPARSE_JUNGLE }  ## M156 RIVER, M157 DEEP_OCEAN, M159 the rest
const BIOME_NAMES := ["ocean", "beach", "grassland", "forest", "birch_forest", "coniferous", "jungle", "savanna",
	"desert", "tundra", "swamp", "mountains", "maple_forest",
	"blossom_grove", "mangrove_mire", "shade_wood", "redrock_mesa", "fungal_isle", "frost_spires", "dappled_forest", "river", "deep_ocean",
	"meadow", "flower_field", "windswept_hills", "old_pinewood", "snowy_pinewood", "stony_shore", "sparse_jungle"]
## M141: the new surface biomes (only in worlds made with World.FEATURES "new_biomes") carve their land out of an
## older biome's; creatures, fish and the like follow that older one.
const BIOME_PARENT := {"blossom_grove": "birch_forest", "mangrove_mire": "swamp", "shade_wood": "forest",
	"redrock_mesa": "desert", "fungal_isle": "grassland", "frost_spires": "tundra", "dappled_forest": "forest",
	"river": "beach", "deep_ocean": "ocean",
	"meadow": "grassland", "flower_field": "grassland", "windswept_hills": "mountains", "old_pinewood": "coniferous",
	"snowy_pinewood": "coniferous", "stony_shore": "beach", "sparse_jungle": "jungle"}  ## M159  ## M156 rivers spawn as shores; M157 deep ocean as ocean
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
var TALL_GRASS: int; var FERN: int; var DEAD_BUSH: int; var CACTUS: int; var REEDS: int
var FLOWERS: PackedInt32Array; var MUSHROOMS: PackedInt32Array
var FLOWERS_MORE: PackedInt32Array  ## M154: the meadow mix with the six newer small flowers
var more_flowers := false            ## M154 (World.FEATURES "more_flowers")
var LOG := {}; var LEAVES := {}
var ORES: Array = []  # [voxel, clusters per 16^3, cluster size, y_min, y_max]
var STONE_BLOBS: Array = []  ## M153 [voxel, chance in 100 per 16^3 cell, y_min, y_max] (block def "stone_blob")
var rivers := false   ## M156: winding river channels cut through the land (World.FEATURES "rivers")
var ravines := false  ## M156: deep, narrow ravines underground (World.FEATURES "ravines")
var _n_river := FastNoiseLite.new()
const RIVER_W := 0.045   ## M156 river noise below this (absolute) is the channel and its banks
const RAVINE_CELL := 96
const RAVINE_CHANCE := 0.3
var stone_palette := false   ## M153: big blobs of granite, marble, slate, tuff, basalt (World.FEATURES "stone_palette")
var GARDENS := {}        # climate -> voxel
var WILD_BERRIES := {}   # climate -> Array of mature berry voxels
var FRUIT_TREES := {}    # "wood|climate" -> Array of fruit ids
var FRUIT_POD := {}      # fruit id -> stage-0 pod voxel
## M125: maple forests also grow the cold-climate fruit of their woods (maple sap on maples, sea buckthorn on
## birches). Set by World from the save's "features" ("cold_fruit"), so older worlds keep their trees as they were.
var cold_fruit := false
## M128: clay under swamp ground, and clay and gravel in patches on shallow lake and river beds. Set by World from the save's
## "features" ("swamp_clay"), so older worlds' unexplored ground matches what they were made with.
var swamp_clay := false
## M141: World.FEATURES "new_biomes" (Blossom Grove, Mangrove Mire, Shade Wood, Redrock Mesa, Fungal Isle, Frost Spires,
## Dappled Forest) and "cave_biomes" (Underrock below y -8 with its ores, Chime Geodes, Mossdeep / Spire / Sulfur caves).
## Both false for worlds made before them, so their unexplored land generates exactly as it always did.
var new_biomes := false
var cave_biomes := false
var seabed := false         ## M143: ocean variants, kelpweed, seagrass and reef coral (World.FEATURES "seabed")
var seabed_gen: Seabed      ## M143 (features/world/seabed.gd)
var hush := false           ## M147: the Hush below the Underrock (World.FEATURES "the_hush", features/world/hush_gen.gd)
var pale_hollows := false   ## M147: Pale Hollows with Stillwood Hearts in Shade Wood ("pale_hollows")
var reedwood := false       ## M151: Reedwood thickets in jungles (World.FEATURES "reedwood", features/world/canes.gd)
var tall_flora := false     ## M149: tall flowers and swamp huge mushrooms (World.FEATURES "tall_flora", world/flora.gd)
var REEDWOOD_CANE := 0
var hush_gen: HushGen       ## M147
var caves: CaveGen          ## M141 cave biome and geode helper (reads this generator's ids and noise)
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
var PACKED_ICE: int; var BLUE_ICE: int; var BLOSSOM_PETALS: int; var LEAF_LITTER: int
var MUSHROOM_STEM: int; var BROWN_CAP: int; var RED_CAP: int
var MESA_BANDS: PackedInt32Array
var UNDER_ORE := {}      ## M141 ore voxel -> its Underrock twin
var _ground_ok: Dictionary = {}
var structures: Structures   ## M11 ruins, watchtowers, shrines, dungeons
var _is_log: Dictionary = {}


func _init(p_seed := 12345, ids: Dictionary = {}, p_type := "default", p_flat_structures := false) -> void:
	seed_value = p_seed
	world_type = p_type if p_type in TYPES else "default"
	flat_structures = p_flat_structures
	var R := Reg.new(ids)
	_setup_noise()
	STONE = R.voxel_id("stone"); DIRT = R.voxel_id("dirt"); GRASS = R.voxel_id("grass")
	SNOWY_GRASS = R.voxel_id("snowy_grass"); SAND = R.voxel_id("sand"); DESERT_SAND = R.voxel_id("desert_sand")
	GRAVEL = R.voxel_id("gravel"); CLAY = R.voxel_id("clay"); SANDSTONE = R.voxel_id("sandstone")
	DESERT_STONE = R.voxel_id("desert_stone"); BEDROCK = R.voxel_id("bedrock"); ICE = R.voxel_id("ice")
	WATER = R.voxel_id("water", 7); LAVA = R.voxel_id("lava", 7); SNOW_BLOCK = R.voxel_id("snow_block")
	TALL_GRASS = R.voxel_id("tall_grass"); FERN = R.voxel_id("fern"); DEAD_BUSH = R.voxel_id("dead_bush")
	CACTUS = R.voxel_id("cactus"); REEDS = R.voxel_id("reeds")
	if R.block_by_id.has("reedwood_cane"):  # M151
		REEDWOOD_CANE = R.voxel_id("reedwood_cane")
	FLOWERS = PackedInt32Array([R.voxel_id("dandelion"), R.voxel_id("poppy"), R.voxel_id("cornflower"),
		R.voxel_id("daisy"), R.voxel_id("tulip"), R.voxel_id("lavender")])
	MUSHROOMS = PackedInt32Array([R.voxel_id("brown_mushroom"), R.voxel_id("red_mushroom")])
	FLOWERS_MORE = FLOWERS.duplicate()
	for v in [R.voxel_id("marsh_orchid"), R.voxel_id("globe_thistle"), R.voxel_id("starlet"), R.voxel_id("bellflower"),
			R.voxel_id("rose_tulip"), R.voxel_id("duskbloom")]:
		if v > 0:
			FLOWERS_MORE.append(v)
	for w in ["oak", "birch", "pine", "jungle", "acacia", "maple"]:
		LOG[w] = R.voxel_id(w + "_log")
		LEAVES[w] = R.voxel_id(w + "_leaves")
	ORES = ids.ores  # fixture: the game builds these lists from its Registry's blocks
	STONE_BLOBS = ids.stone_blobs
	for v in [GRASS, DIRT, SNOWY_GRASS]:
		_ground_ok[v] = true
	# M2: wild gardens, berry bushes and fruit trees by climate.
	WILD_BERRIES = ids.wild_berries  # fixture: the game builds these from its Registry's crops
	FRUIT_TREES = ids.fruit_trees
	FRUIT_POD = ids.fruit_pods
	for cl in ["temperate", "warm", "arid", "cold", "wet"]:
		GARDENS[cl] = R.voxel_id("garden_" + cl)
	# M141 woods and blocks of the new biomes (literal ids, so tools/check_obtainable.py sees them generate)
	LOG["poplar"] = R.voxel_id("poplar_log"); LEAVES["poplar"] = R.voxel_id("poplar_leaves")
	LOG["blossom"] = R.voxel_id("blossom_log"); LEAVES["blossom"] = R.voxel_id("blossom_leaves")
	LOG["mangrove"] = R.voxel_id("mangrove_log"); LEAVES["mangrove"] = R.voxel_id("mangrove_leaves")
	LOG["dusk"] = R.voxel_id("dusk_log"); LEAVES["dusk"] = R.voxel_id("dusk_leaves")
	LOG["ember"] = R.voxel_id("ember_log"); LEAVES["ember"] = R.voxel_id("ember_leaves")  # M158 Cinder fungi
	LOG["gloom"] = R.voxel_id("gloom_log"); LEAVES["gloom"] = R.voxel_id("gloom_leaves")
	UNDERROCK = R.voxel_id("underrock"); MUD = R.voxel_id("mud"); MANGROVE_ROOTS = R.voxel_id("mangrove_roots")
	FUNGAL_TURF = R.voxel_id("fungal_turf"); RED_SAND = R.voxel_id("red_sand")
	PACKED_ICE = R.voxel_id("packed_ice"); BLUE_ICE = R.voxel_id("blue_ice")
	BLOSSOM_PETALS = R.voxel_id("blossom_petals"); LEAF_LITTER = R.voxel_id("leaf_litter")
	MUSHROOM_STEM = R.voxel_id("mushroom_stem"); BROWN_CAP = R.voxel_id("brown_mushroom_cap")
	RED_CAP = R.voxel_id("red_mushroom_cap")
	MESA_BANDS = PackedInt32Array(ids.mesa_bands)  # fixture: the twelve fired clays, as the table holds them
	UNDER_ORE = ids.underrock_ores  # fixture: from the Registry's blocks in the game
	for v in [MUD, FUNGAL_TURF, SNOW_BLOCK, R.voxel_id("ember_turf"), R.voxel_id("gloom_turf")]:  # M158 turfs
		_ground_ok[v] = true
	for v in LOG.values():
		_is_log[v] = true
	_is_log[MANGROVE_ROOTS] = true
	_is_log[MUSHROOM_STEM] = true
	caves = CaveGen.new(self, R)
	hush_gen = HushGen.new(self, R)  # M147
	seabed_gen = Seabed.new(R)
	Flora.Registry = R  # fixture: Flora reads the game's Registry autoload
	Structures.Registry = R  # fixture: likewise Structures and Hamlets
	Hamlets.Registry = R
	structures = Structures.new(self)
	if world_type == "flat":  # M110: only surface structures, and only when asked for
		structures.enabled = flat_structures
		structures.surface_only = true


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


static func biome_name(b: int) -> String:
	return BIOME_NAMES[b]


## M141: the name creatures, fish and other per-biome lists go by (a new biome's parent, else its own name).
static func biome_kin(b: int) -> String:
	var n: String = BIOME_NAMES[b]
	return str(BIOME_PARENT.get(n, n))


## M157: the open sea, shallow or deep.
static func is_ocean(b: int) -> bool:
	return b == Biome.OCEAN or b == Biome.DEEP_OCEAN


## Farming climate of a biome (wild gardens, berries, fruit trees).
static func biome_climate(b: int) -> String:
	match b:
		Biome.JUNGLE: return "warm"
		Biome.DESERT, Biome.SAVANNA, Biome.REDROCK_MESA: return "arid"
		Biome.TUNDRA, Biome.CONIFEROUS, Biome.MOUNTAINS, Biome.FROST_SPIRES, Biome.WINDSWEPT_HILLS, Biome.OLD_PINEWOOD, Biome.SNOWY_PINEWOOD: return "cold"
		Biome.SPARSE_JUNGLE: return "warm"  # M159
		Biome.SWAMP, Biome.BEACH, Biome.OCEAN, Biome.DEEP_OCEAN, Biome.MANGROVE_MIRE, Biome.FUNGAL_ISLE, Biome.RIVER: return "wet"
		_: return "temperate"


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


static func hashf(x: int, y: int, z: int, s: int) -> float:
	return float(hash3(x, y, z, s) % 100000) / 100000.0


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
		if cave_biomes and oy < CaveGen.GEODE_TOP:
			caves.geodes(self, out, origin, size)  # M141 Chime Geodes (after the caves, so none cuts through one)
		if stone_palette:
			_place_stone_blobs(out, origin, size)  # M153 (before the ores, which go only into plain stone)
		_place_ores(out, origin, size)
	if oy <= max_h + 1 and oy + size.y > SEA_LEVEL - 2:
		_decorate(out, origin, size, heights, biomes)
		if reedwood and REEDWOOD_CANE != 0:  # M151 Reedwood thickets in jungles
			Canes.decorate(self, out, origin, size, heights, biomes, REEDWOOD_CANE)
	if seabed and min_h < SEA_LEVEL - 3 and oy <= SEA_LEVEL and oy + size.y > min_h:  # M143 the sea floor
		seabed_gen.decorate(self, out, origin, size, heights, biomes)
	if oy + size.y > SEA_LEVEL - 4 and oy <= max_h + 16:
		_place_trees(out, origin, size)
		if pale_hollows and new_biomes:  # M147 pale trees with Stillwood Hearts, pale moss round them
			hush_gen.pale(self, out, origin, size)
	if tall_flora and oy <= max_h + 1 and oy + size.y > SEA_LEVEL - 2:  # M149 tall flowers, swamp huge mushrooms (after
		Flora.decorate(self, out, origin, size, heights, biomes)  # the trees, so no canopy hangs into a flower's top)
	structures.stamp_into(out, origin)


## M110 flat worlds: bedrock, stone, three dirt and grass, plants and trees; with structures, also surface
## structures (stamped on the level ground).
func _generate_flat(out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
	var oy := origin.y
	for layer: Array in [[FLAT_TOP - 5, BEDROCK], [FLAT_TOP - 4, STONE], [FLAT_TOP - 3, DIRT], [FLAT_TOP - 2, DIRT],
			[FLAT_TOP - 1, DIRT], [FLAT_TOP, GRASS]]:
		var ly: int = int(layer[0]) - oy
		if ly >= 0 and ly < size.y:
			out.fill_area(int(layer[1]), Vector3i(0, ly, 0), Vector3i(size.x, ly + 1, size.z))
	# Plants and trees on every flat world (a survival start needs wood); structures only when asked for
	# (structures.enabled follows flat_structures).
	if oy <= FLAT_TOP + 1 and oy + size.y > FLAT_TOP:
		var heights := PackedInt32Array()
		heights.resize(size.x * size.z)
		heights.fill(FLAT_TOP)
		var biomes := PackedInt32Array()
		biomes.resize(size.x * size.z)
		for lz in size.z:
			for lx in size.x:
				biomes[lz * size.x + lx] = biome_at(origin.x + lx, origin.z + lz, FLAT_TOP)
		_decorate(out, origin, size, heights, biomes)
	if oy + size.y > FLAT_TOP and oy <= FLAT_TOP + 16:
		_place_trees(out, origin, size)
	structures.stamp_into(out, origin)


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
	# M141 cave biomes: the floors and roofs these caves leave, in columns where a cave biome may be (cave_biomes only)
	var floors := PackedInt32Array()
	var roofs := PackedInt32Array()
	var col_s := PackedFloat32Array()
	var hush_cols := PackedByteArray()  # M147: columns of this block that hold the Hush
	var in_hush := hush and cave_biomes and origin.y + size.y <= HushGen.HUSH_TOP
	if cave_biomes:
		col_s.resize(size.x * size.z)
	if in_hush:
		hush_cols.resize(size.x * size.z)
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
			var deco := false
			var last := -10
			var table := -100000  # M157: cave air at or below this y fills with water
			if aquifers:
				var an := _n_aqui.get_noise_2d(origin.x + lx, origin.z + lz)
				if an > AQUI_N:
					table = -10 - int((an - AQUI_N) * 70.0)
			if cave_biomes:
				var cs := _n_cbio.get_noise_2d(origin.x + lx, origin.z + lz)
				if in_hush and hush_gen.is_hush_col(origin.x + lx, origin.z + lz):  # M147: the Hush instead
					cs = HushGen.NEUTRAL
					hush_cols[lz * size.x + lx] = 1
				col_s[lz * size.x + lx] = cs
				deco = CaveGen.column_has_biome(cs) or (in_hush and hush_cols[lz * size.x + lx] == 1)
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
				if deco and wy > lava_y + 1:
					var key := lx | (lz << 8)
					if ly >= 1 and last != ly - 1:
						floors.append(key | ((ly - 1) << 4))
					if last >= 0 and last != ly - 1:
						roofs.append(key | ((last + 1) << 4))
					last = ly
			if deco and last >= 0 and last + 1 < size.y:
				roofs.append(lx | (lz << 8) | ((last + 1) << 4))
	if not floors.is_empty() or not roofs.is_empty():
		caves.decorate(out, origin, floors, roofs, col_s)
		if in_hush:
			hush_gen.decorate(out, origin, floors, roofs, hush_cols)  # M147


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


func _decorate(out: VoxelBuffer, origin: Vector3i, size: Vector3i, heights: PackedInt32Array, biomes: PackedInt32Array) -> void:
	for lz in size.z:
		for lx in size.x:
			var h := heights[lz * size.x + lx]
			var ly := h + 1 - origin.y
			if ly < 0 or ly >= size.y or h < SEA_LEVEL:
				continue
			var ground := out.get_voxel(lx, ly - 1, lz) if ly >= 1 else -1
			var wx := origin.x + lx
			var wz := origin.z + lz
			var r := hashf(wx, 7, wz, seed_value)
			var bi := biomes[lz * size.x + lx]
			var v := AIR
			match bi:
				Biome.DESERT:
					if ground == DESERT_SAND:
						if r < 0.004 and ly + 3 < size.y:
							var tall := 1 + hash3(wx, 1, wz, seed_value) % 3
							out.fill_area(CACTUS, Vector3i(lx, ly, lz), Vector3i(lx + 1, ly + tall, lz + 1))
						elif r < 0.012:
							v = DEAD_BUSH
				Biome.BEACH, Biome.OCEAN, Biome.DEEP_OCEAN:
					if r < 0.02 and ground == SAND and _near_water(out, lx, ly - 1, lz) and ly + 3 < size.y:
						out.fill_area(REEDS, Vector3i(lx, ly, lz), Vector3i(lx + 1, ly + 1 + hash3(wx, 2, wz, seed_value) % 3, lz + 1))
				Biome.SWAMP:
					if ground == GRASS:
						if r < 0.25: v = TALL_GRASS
						elif r < 0.28: v = MUSHROOMS[hash3(wx, 3, wz, seed_value) % 2]
				Biome.TUNDRA, Biome.MOUNTAINS:
					if ground == GRASS and r < 0.1: v = TALL_GRASS
				# M141 new biomes (only in worlds with "new_biomes")
				Biome.BLOSSOM_GROVE, Biome.DAPPLED_FOREST:
					if ground == GRASS:
						var litter := BLOSSOM_PETALS if bi == Biome.BLOSSOM_GROVE else LEAF_LITTER
						if r < 0.18: v = TALL_GRASS
						elif r < 0.32: v = litter
						elif r < 0.37: v = FLOWERS[hash3(wx >> 3, 4, wz >> 3, seed_value) % FLOWERS.size()]
				Biome.SHADE_WOOD:
					if ground == GRASS:
						if r < 0.12: v = FERN
						elif r < 0.17: v = MUSHROOMS[hash3(wx, 6, wz, seed_value) % 2]
				Biome.FUNGAL_ISLE:
					if ground == FUNGAL_TURF and r < 0.08: v = MUSHROOMS[hash3(wx, 6, wz, seed_value) % 2]
				Biome.REDROCK_MESA:
					if ground == RED_SAND:
						if r < 0.003 and ly + 3 < size.y:
							out.fill_area(CACTUS, Vector3i(lx, ly, lz), Vector3i(lx + 1, ly + 1 + hash3(wx, 1, wz, seed_value) % 2, lz + 1))
						elif r < 0.012:
							v = DEAD_BUSH
				Biome.MANGROVE_MIRE, Biome.FROST_SPIRES, Biome.STONY_SHORE:
					pass
				Biome.MEADOW, Biome.FLOWER_FIELD:  # M159 grass thick with flowers
					if ground == GRASS:
						var fl_p := 0.16 if bi == Biome.MEADOW else 0.4
						var fls := FLOWERS_MORE if more_flowers else FLOWERS
						if r < fl_p:
							v = fls[hash3(wx >> 2, 4, wz >> 2, seed_value) % fls.size()] if r < fl_p * 0.7 else fls[hash3(wx, 5, wz, seed_value) % fls.size()]
						elif r < fl_p + 0.3:
							v = TALL_GRASS
				_:
					if ground == GRASS:
						var grass_p := 0.35 if bi == Biome.GRASSLAND or bi == Biome.SAVANNA else 0.18
						if bi == Biome.JUNGLE: grass_p = 0.45
						if r < grass_p:
							v = FERN if (bi == Biome.CONIFEROUS or bi == Biome.JUNGLE or bi == Biome.OLD_PINEWOOD or bi == Biome.SPARSE_JUNGLE) and r < grass_p * 0.4 else TALL_GRASS
						elif r < grass_p + 0.03:
							var fls := FLOWERS_MORE if more_flowers else FLOWERS  # M154
							var fl := hash3(wx, 4, wz, seed_value) % fls.size()
							# flower patches: favour one colour per area
							var patch := hash3(wx >> 4, 5, wz >> 4, seed_value) % fls.size()
							v = fls[patch if fl % 3 != 0 else fl]
						elif r < grass_p + 0.035 and bi in [Biome.FOREST, Biome.CONIFEROUS, Biome.MAPLE_FOREST]:
							v = MUSHROOMS[hash3(wx, 6, wz, seed_value) % 2]
			if v == AIR and r > 0.997 and (ground == GRASS or ground == SNOWY_GRASS or ground == DESERT_SAND):
				var cl := biome_climate(bi)
				var pick := hash3(wx, 8, wz, seed_value)
				if r > 0.9988 or not WILD_BERRIES.has(cl) or ground == DESERT_SAND:
					v = GARDENS[cl]
				else:
					var list: Array = WILD_BERRIES[cl]
					v = list[pick % list.size()]
			if v != AIR and out.get_voxel(lx, ly, lz) == AIR:
				out.set_voxel(v, lx, ly, lz)


func _near_water(out: VoxelBuffer, x: int, y: int, z: int) -> bool:
	for d in [Vector3i(1, 0, 0), Vector3i(-1, 0, 0), Vector3i(0, 0, 1), Vector3i(0, 0, -1)]:
		var p: Vector3i = Vector3i(x, y, z) + d
		if p.x >= 0 and p.x < 16 and p.z >= 0 and p.z < 16 and out.get_voxel(p.x, p.y, p.z) == WATER:
			return true
	return false


# ------------------------------------------------------------------ trees
func tree_density(bi: int) -> float:
	match bi:
		Biome.FOREST, Biome.BIRCH_FOREST, Biome.MAPLE_FOREST: return 0.55
		Biome.CONIFEROUS: return 0.6
		Biome.JUNGLE: return 0.85
		Biome.SWAMP: return 0.2
		Biome.SAVANNA: return 0.06
		Biome.GRASSLAND: return 0.04
		Biome.TUNDRA: return 0.05
		Biome.MOUNTAINS: return 0.08
		Biome.BLOSSOM_GROVE: return 0.3   # M141
		Biome.DAPPLED_FOREST: return 0.38
		Biome.SHADE_WOOD: return 0.9
		Biome.MANGROVE_MIRE: return 0.45
		Biome.FUNGAL_ISLE: return 0.1
		Biome.FROST_SPIRES: return 0.16
		Biome.MEADOW: return 0.015  # M159
		Biome.FLOWER_FIELD: return 0.03
		Biome.WINDSWEPT_HILLS: return 0.1
		Biome.OLD_PINEWOOD: return 0.75
		Biome.SNOWY_PINEWOOD: return 0.45
		Biome.SPARSE_JUNGLE: return 0.25
		_: return 0.0


func tree_kind(bi: int, r: float) -> String:
	match bi:
		Biome.BIRCH_FOREST: return "birch" if r < 0.8 else "oak"
		Biome.CONIFEROUS, Biome.TUNDRA, Biome.MOUNTAINS, Biome.OLD_PINEWOOD, Biome.SNOWY_PINEWOOD: return "pine"
		Biome.WINDSWEPT_HILLS: return "pine" if r < 0.6 else "oak"  # M159
		Biome.SPARSE_JUNGLE: return "jungle" if r < 0.6 else "oak"
		Biome.MEADOW, Biome.FLOWER_FIELD: return "birch" if r < 0.4 else "oak"
		Biome.JUNGLE: return "jungle"
		Biome.SAVANNA: return "acacia"
		Biome.MAPLE_FOREST: return "maple" if r < 0.7 else "birch"
		Biome.FOREST: return "oak" if r < 0.75 else "birch"
		Biome.BLOSSOM_GROVE: return "blossom" if r < 0.85 else "birch"  # M141
		Biome.DAPPLED_FOREST: return "poplar" if r < 0.6 else ("birch" if r < 0.8 else "oak")
		Biome.SHADE_WOOD: return "dusk" if r < 0.8 else ("brown_cap" if r < 0.9 else "red_cap")
		Biome.MANGROVE_MIRE: return "mangrove"
		Biome.FUNGAL_ISLE: return "brown_cap" if r < 0.55 else "red_cap"
		Biome.FROST_SPIRES: return "ice_spike"
		_: return "oak"


## Returns tree descriptor or null for the tree cell (cx, cz).
func tree_in_cell(cx: int, cz: int):
	var hsh := hash3(cx, 11, cz, seed_value)
	var x := cx * TREE_CELL + hsh % TREE_CELL
	var z := cz * TREE_CELL + (hsh >> 5) % TREE_CELL
	var h := height_at(x, z)
	if h < SEA_LEVEL + 1 and not (new_biomes and h >= SEA_LEVEL - 3):
		return null
	var bi := biome_at(x, z, h)
	if h < SEA_LEVEL + 1 and bi != Biome.MANGROVE_MIRE:
		return null  # M141: only mangroves stand in shallow water
	if hashf(cx, 12, cz, seed_value) >= tree_density(bi):
		return null
	if bi == Biome.MOUNTAINS and h > 82 + _peak_lift():
		return null
	if structures != null and structures.hamlets and structures.blocks_tree(x, z):
		return null  # M106: hamlets are cleared land
	var kind := tree_kind(bi, hashf(cx, 13, cz, seed_value))
	var height := 4 + hash3(cx, 14, cz, seed_value) % 3
	if kind == "pine": height += 2
	if kind == "jungle": height += 4 + hash3(cx, 15, cz, seed_value) % 5
	if bi == Biome.OLD_PINEWOOD and kind == "pine": height += 5 + hash3(cx, 18, cz, seed_value) % 4  # M159 old giants
	height += kind_extra_height(kind, hash3(cx, 15, cz, seed_value))
	var t := {"x": x, "y": h + 1, "z": z, "kind": kind, "height": height}
	if kind == "ice_spike" or kind.ends_with("_cap"):
		return t  # no fruit on spikes or mushrooms
	var fruits: Array = FRUIT_TREES.get(kind + "|" + biome_climate(bi), [])
	if cold_fruit and bi == Biome.MAPLE_FOREST:
		fruits = fruits + FRUIT_TREES.get(kind + "|cold", [])
	if not fruits.is_empty() and hashf(cx, 16, cz, seed_value) < 0.12:
		t["fruit"] = fruits[hash3(cx, 17, cz, seed_value) % fruits.size()]
		t["height"] = height + 2  # room to walk under the fruit
	return t


func _place_trees(out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
	var c0x := floori(float(origin.x - 4) / TREE_CELL)
	var c1x := floori(float(origin.x + size.x + 4) / TREE_CELL)
	var c0z := floori(float(origin.z - 4) / TREE_CELL)
	var c1z := floori(float(origin.z + size.z + 4) / TREE_CELL)
	for cz in range(c0z, c1z + 1):
		for cx in range(c0x, c1x + 1):
			var t = tree_in_cell(cx, cz)
			if t == null:
				continue
			stamp_tree(out, origin, t, true)


## M141: extra trunk height of the new kinds (tree_in_cell and World.grow_tree both use it).
static func kind_extra_height(kind: String, r: int) -> int:
	match kind:
		"poplar": return 4 + r % 3          # tall and narrow
		"dusk": return 1 + r % 2
		"ember", "gloom": return r % 4    # M158 giant fungi
		"mangrove": return 2 + r % 2        # the trunk starts high on its stilt roots
		"ice_spike": return 3 + r % 6 + (10 if r % 7 == 0 else 0)
		"brown_cap", "red_cap": return r % 2
	return 0


## Writes a tree into `out` (whose world origin is `origin`). With from_gen, only replaces
## air/plants and requires valid ground at the base when the base is inside this buffer.
func stamp_tree(out: VoxelBuffer, origin: Vector3i, t: Dictionary, from_gen: bool) -> void:
	var size := out.get_size()
	var bx: int = t.x - origin.x
	var by: int = t.y - origin.y
	var bz: int = t.z - origin.z
	if by - 1 >= 0 and by - 1 < size.y and bx >= 0 and bx < size.x and bz >= 0 and bz < size.z:
		if not _ground_ok.has(out.get_voxel(bx, by - 1, bz)):
			return
	var kind: String = t.kind
	var hgt: int = t.height
	if not LOG.has(kind):  # M141 spikes and giant mushrooms
		_stamp_other(out, bx, by, bz, kind, hgt, hash3(t.x, t.y, t.z, seed_value))
		return
	var logv: int = LOG[kind]
	var leafv: int = LEAVES[kind]
	var seedh := hash3(t.x, t.y, t.z, seed_value)
	if kind in ["poplar", "blossom", "mangrove", "dusk"]:
		_stamp_new_tree(out, bx, by, bz, kind, hgt, logv, leafv, seedh, int(t.y))
		return
	if kind == "ember" or kind == "gloom":
		_stamp_fungus(out, bx, by, bz, hgt, logv, leafv, seedh)  # M158
		return
	# leaves
	match kind:
		"pine":
			for ly in range(2, hgt + 2):
				var rad := maxi(0, (hgt + 1 - ly) / 2)
				if ly == hgt + 1: rad = 0
				if ly % 2 == 1 and rad > 1: rad -= 1
				_leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, false)
		"acacia":
			_leaf_disc(out, bx + 1, by + hgt, bz + 1, 3, leafv, seedh, true)
			_leaf_disc(out, bx + 1, by + hgt + 1, bz + 1, 2, leafv, seedh, true)
		"jungle":
			for ly in range(hgt - 3, hgt + 1):
				var rad := 3 if ly < hgt - 1 else 2
				_leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, true)
			_leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false)
		_:
			for ly in range(hgt - 3, hgt + 1):
				var rad := 2 if ly < hgt - 1 else 1
				_leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, true)
			_leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false)
	# trunk (overrides leaves)
	for ly in range(0, hgt + (1 if kind == "pine" else 0)):
		var tx := bx
		var tz := bz
		if kind == "acacia" and ly >= hgt - 2:
			tx += 1; tz += 1
		_set_if(out, tx, by + ly, tz, logv, true)
	if t.has("fruit") and FRUIT_POD.has(t.fruit):
		_hang_fruit(out, bx, by, bz, hgt, leafv, FRUIT_POD[t.fruit], seedh, from_gen)


## M141: the new trees. Poplar: a tall narrow spire of leaves. Blossom: a short trunk that forks under a wide, flat
## pink crown. Mangrove: the trunk stands on four arching roots (they reach down through shallow water). Duskwood: a
## thick 2x2 trunk under a broad, heavy crown.
func _stamp_new_tree(out: VoxelBuffer, bx: int, by: int, bz: int, kind: String, hgt: int, logv: int, leafv: int, seedh: int, wy: int) -> void:
	match kind:
		"poplar":
			for ly in range(2, hgt + 1):
				var rad := 1 if ly < hgt - 1 else 0
				_leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, false)
				if ly > 3 and ly < hgt - 2 and (seedh >> (ly & 15)) & 1:
					_leaf_disc(out, bx, by + ly, bz, 2, leafv, seedh, true)
			_leaf_disc(out, bx, by + hgt + 1, bz, 0, leafv, seedh, false)
			for ly in hgt:
				_set_if(out, bx, by + ly, bz, logv, true)
		"blossom":
			var dx := 1 if seedh & 1 else -1
			var dz := 1 if seedh & 2 else -1
			for ly in range(hgt - 2, hgt):
				_leaf_disc(out, bx, by + ly, bz, 3, leafv, seedh, true)
			_leaf_disc(out, bx, by + hgt, bz, 2, leafv, seedh, true)
			for ly in hgt - 1:
				_set_if(out, bx, by + ly, bz, logv, true)
			_set_if(out, bx + dx, by + hgt - 2, bz, logv, true)   # forks
			_set_if(out, bx, by + hgt - 2, bz + dz, logv, true)
		"mangrove":
			var lift := clampi(SEA_LEVEL + 2 - wy, 3, hgt - 3)  # the trunk starts above the water
			for ly in range(hgt - 2, hgt + 1):
				_leaf_disc(out, bx, by + ly, bz, 2 if ly < hgt else 1, leafv, seedh, true)
			_leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false)
			for ly in range(lift - 1, hgt):
				_set_if(out, bx, by + ly, bz, logv, true)
			for d: Vector2i in [Vector2i(1, 0), Vector2i(-1, 0), Vector2i(0, 1), Vector2i(0, -1)]:
				# an arch: out one and down to two out, then on down to the bed
				_root(out, bx + d.x, by + lift - 1, bz + d.y)
				_root(out, bx + d.x, by + lift - 2, bz + d.y)
				for y in range(lift - 2, -5, -1):
					if not _root(out, bx + d.x * 2, by + y, bz + d.y * 2):
						break
		"dusk":
			for ly in range(hgt - 3, hgt + 1):
				var rad := 3 if ly < hgt - 1 else 2
				_leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, true)
				_leaf_disc(out, bx + 1, by + ly, bz + 1, rad, leafv, seedh, true)
			_leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false)
			for ly in hgt:
				for o: Vector2i in [Vector2i(0, 0), Vector2i(1, 0), Vector2i(0, 1), Vector2i(1, 1)]:
					_set_if(out, bx + o.x, by + ly, bz + o.y, logv, true)


## A mangrove root voxel (it may stand in water); false once it meets solid ground.
func _root(out: VoxelBuffer, x: int, y: int, z: int) -> bool:
	var s := out.get_size()
	if x < 0 or y < 0 or z < 0 or x >= s.x or y >= s.y or z >= s.z:
		return y >= s.y  # above this buffer: keep going down
	var cur := out.get_voxel(x, y, z)
	if cur == AIR or cur == WATER or cur == TALL_GRASS or cur == LEAVES["mangrove"]:
		out.set_voxel(MANGROVE_ROOTS, x, y, z)
		return true
	return false


## M141 ice spikes and giant mushrooms (tree cells with no wood).
func _stamp_other(out: VoxelBuffer, bx: int, by: int, bz: int, kind: String, hgt: int, seedh: int) -> void:
	match kind:
		"ice_spike":
			var base_r := 2 if hgt > 9 else 1
			for ly in range(-1, hgt):
				var rad := base_r if ly < hgt / 3 else (1 if ly < hgt * 2 / 3 else 0)
				var v := BLUE_ICE if hgt > 12 and ly < hgt / 2 and rad == 0 else PACKED_ICE
				for dz in range(-rad, rad + 1):
					for dx in range(-rad, rad + 1):
						if absi(dx) + absi(dz) <= rad:
							_set_if(out, bx + dx, by + ly, bz + dz, v, ly < 1 or absi(dx) + absi(dz) == 0)
		"brown_cap":
			for ly in hgt:
				_set_if(out, bx, by + ly, bz, MUSHROOM_STEM, true)
			_leaf_disc(out, bx, by + hgt, bz, 3, BROWN_CAP, seedh, true)
		"red_cap":
			for ly in hgt:
				_set_if(out, bx, by + ly, bz, MUSHROOM_STEM, true)
			for ly in range(hgt - 2, hgt):
				for dz in range(-2, 3):
					for dx in range(-2, 3):
						if absi(dx) == 2 or absi(dz) == 2:
							if not (absi(dx) == 2 and absi(dz) == 2):
								_set_if(out, bx + dx, by + ly, bz + dz, RED_CAP, false)
			_leaf_disc(out, bx, by + hgt, bz, 1, RED_CAP, seedh, false)
			_leaf_disc(out, bx, by + hgt, bz, 2, RED_CAP, seedh, true)


## Hangs fruit pods under the lowest leaves of some canopy columns.
func _hang_fruit(out: VoxelBuffer, bx: int, by: int, bz: int, hgt: int, leafv: int, pod: int, seedh: int, ripe_mix: bool) -> void:
	var s := out.get_size()
	for dz in range(-3, 4):
		for dx in range(-3, 4):
			if dx == 0 and dz == 0:
				continue
			var hh := (seedh * 31 + (dx + 4) * 7 + (dz + 4) * 131) & 0xFFFF
			if hh % 100 >= 35:
				continue
			var x := bx + dx
			var z := bz + dz
			if x < 0 or z < 0 or x >= s.x or z >= s.z:
				continue
			for ly in range(3, hgt + 3):
				var y := by + ly
				if y < 1 or y >= s.y:
					continue
				if out.get_voxel(x, y, z) == leafv:
					if out.get_voxel(x, y - 1, z) == AIR:
						out.set_voxel(pod + (hh % 3 if ripe_mix else 0), x, y - 1, z)
					break


func _leaf_disc(out: VoxelBuffer, cx: int, y: int, cz: int, rad: int, v: int, seedh: int, round_corners: bool) -> void:
	if y < 0 or y >= out.get_size().y:
		return
	for dz in range(-rad, rad + 1):
		for dx in range(-rad, rad + 1):
			if round_corners and rad > 1 and absi(dx) == rad and absi(dz) == rad:
				if (seedh >> ((dx + dz + 8) & 15)) & 1:
					continue
			_set_if(out, cx + dx, y, cz + dz, v, false)


## M158: a giant Cinder fungus: a straight stem, a wide flat cap with a hanging rim and a domed top.
func _stamp_fungus(out: VoxelBuffer, bx: int, by: int, bz: int, hgt: int, logv: int, leafv: int, seedh: int) -> void:
	for ly in hgt:
		_set_if(out, bx, by + ly, bz, logv, true)
	for dz in range(-2, 3):
		for dx in range(-2, 3):
			var d := dx * dx + dz * dz
			if d > 5:
				continue
			_set_if(out, bx + dx, by + hgt, bz + dz, leafv, false)
			if d >= 4 and (seedh >> ((dx + 2) * 5 + dz + 2)) & 1 == 1:
				_set_if(out, bx + dx, by + hgt - 1, bz + dz, leafv, false)  # the rim hangs down here and there
			if d <= 2:
				_set_if(out, bx + dx, by + hgt + 1, bz + dz, leafv, false)


func _set_if(out: VoxelBuffer, x: int, y: int, z: int, v: int, force: bool) -> void:
	var s := out.get_size()
	if x < 0 or y < 0 or z < 0 or x >= s.x or y >= s.y or z >= s.z:
		return
	var cur := out.get_voxel(x, y, z)
	if cur == AIR or (force and cur != BEDROCK and cur != WATER and not _is_log.has(cur)) or cur == TALL_GRASS or cur == FERN:
		out.set_voxel(v, x, y, z)


## Finds a dry spawn column near (0,0).
func find_spawn() -> Vector3:
	for r in range(0, 2400 if world_type == "islands" else 400, 8):
		for a in 8:
			var ang := a * TAU / 8.0
			var x := int(cos(ang) * r)
			var z := int(sin(ang) * r)
			var h := height_at(x, z)
			var bi := biome_at(x, z, h)
			if h > SEA_LEVEL + 2 and not is_ocean(bi) and bi != Biome.MOUNTAINS:
				return Vector3(x + 0.5, h + 1.05, z + 0.5)
	return Vector3(0.5, 80, 0.5)


# ------------------------------------------------------------------ fixture: the game's Registry, reduced
class Reg:
	var ids: Dictionary
	var block_by_id: Dictionary

	func _init(p_ids: Dictionary) -> void:
		ids = p_ids
		block_by_id = p_ids

	const AIR := 0

	## The voxel the generator places for block `id`: the table's "id:state" entry for a state other than 0 if it
	## has one, else its "id" entry (which holds that state's voxel already, as for water and lava).
	func voxel_id(id: String, state := 0) -> int:
		if state != 0 and ids.has("%s:%d" % [id, state]):
			return int(ids["%s:%d" % [id, state]])
		return int(ids.get(id, 0))

	func is_replaceable(voxel: int) -> bool:
		return voxel in ids.replaceable


# ------------------------------------------------------------------ fixture: cave_gen.gd
class CaveGen:
	## M141 generator helper for worlds made with World.FEATURES "cave_biomes" (WorldGen.cave_biomes): the Mossdeep,
	## Spire and Sulfur cave biomes and Chime Geodes. Runs on godot_voxel worker threads like WorldGen, so it only reads
	## the voxel ids copied in _init (it keeps no reference to the generator; WorldGen passes itself in).
	##
	## Cave biomes follow one cheap 2D noise (WorldGen._n_cbio, one sample a column of a block that has caves) and depth:
	## no per-voxel noise. WorldGen._carve_caves notes the floors and roofs its caves leave in columns that may hold a cave
	## biome, and decorate() dresses only those voxels.

	enum Kind { NONE, MOSSDEEP, SPIRE, SULFUR }
	const KIND_NAMES := ["", "mossdeep", "spire_caves", "sulfur_caves"]
	const MOSS_S := 0.38        ## noise above this: Mossdeep (y above -40); below minus this: Spire caves (above -56)
	const SULFUR_S := 0.07      ## noise within this of 0 (winding ribbons): Sulfur caves, only below y -20 (in Underrock)
	const MOSS_FLOOR := -40
	const SPIRE_FLOOR := -56
	const SULFUR_TOP := -20

	const GEODE_TOP := 0        ## blocks starting at or above this y never hold geode voxels
	const GEODE_CELL := 48      ## one roll per 48x48 column cell
	const GEODE_CHANCE := 0.4
	const GEODE_Y_MIN := -52
	const GEODE_Y_MAX := -14

	var seed_value: int
	var AIR := 0
	var STONE: int; var UNDERROCK: int; var DIRT: int; var GRAVEL: int; var WATER: int; var CLAY: int; var BEDROCK: int
	var LAVA: int; var TALL_GRASS: int
	var MOSS: int; var MOSS_CARPET: int; var GLOW_VINE: int; var GLOW_VINE_BERRIES: int
	var SPIRE_STONE: int; var SPIRE: int; var HANGING_SPIRE: int
	var SULFUR_ROCK: int; var CINNABAR: int; var SULFUR_SPIKE: int
	var CRUST: int; var RIND: int; var CRYSTAL: int; var BUDDING: int; var BUD: int; var CLUSTER: int


	func _init(gen: WorldGen, R: Reg) -> void:
		seed_value = gen.seed_value
		STONE = gen.STONE; UNDERROCK = gen.UNDERROCK; DIRT = gen.DIRT; GRAVEL = gen.GRAVEL; WATER = gen.WATER
		CLAY = gen.CLAY; BEDROCK = gen.BEDROCK; LAVA = gen.LAVA; TALL_GRASS = gen.TALL_GRASS
		MOSS = R.voxel_id("moss_block"); MOSS_CARPET = R.voxel_id("moss_carpet")
		GLOW_VINE = R.voxel_id("glow_vine"); GLOW_VINE_BERRIES = R.voxel_id("glow_vine_berries")
		SPIRE_STONE = R.voxel_id("spire_stone"); SPIRE = R.voxel_id("spire"); HANGING_SPIRE = R.voxel_id("hanging_spire")
		SULFUR_ROCK = R.voxel_id("sulfur_rock"); CINNABAR = R.voxel_id("cinnabar"); SULFUR_SPIKE = R.voxel_id("sulfur_spike")
		CRUST = R.voxel_id("geode_crust"); RIND = R.voxel_id("geode_rind"); CRYSTAL = R.voxel_id("chime_crystal")
		BUDDING = R.voxel_id("budding_chime"); BUD = R.voxel_id("chime_bud"); CLUSTER = R.voxel_id("chime_cluster")


	## Whether a column with cave-biome noise `s` may hold any cave biome at some depth.
	static func column_has_biome(s: float) -> bool:
		return absf(s) > MOSS_S or absf(s) < SULFUR_S


	## The cave biome at noise `s` and height `wy`.
	static func kind_at(s: float, wy: int) -> int:
		if s > MOSS_S and wy > MOSS_FLOOR:
			return Kind.MOSSDEEP
		if s < -MOSS_S and wy > SPIRE_FLOOR:
			return Kind.SPIRE
		if absf(s) < SULFUR_S and wy < SULFUR_TOP:
			return Kind.SULFUR
		return Kind.NONE


	## The cave biome at a world position of `gen` (NONE in worlds without cave biomes; caves or not).
	static func kind_at_pos(gen: WorldGen, x: int, y: int, z: int) -> int:
		if gen == null or not gen.cave_biomes:
			return Kind.NONE
		return kind_at(gen._n_cbio.get_noise_2d(x, z), y)


	func _rock(v: int) -> bool:
		return v == STONE or v == UNDERROCK or v == DIRT or v == GRAVEL


	## Dresses the cave floors and roofs of one block. Keys: lx | ly << 4 | lz << 8 (16^3 blocks).
	func decorate(out: VoxelBuffer, origin: Vector3i, floors: PackedInt32Array, roofs: PackedInt32Array, col_s: PackedFloat32Array) -> void:
		var sy := out.get_size().y
		for key: int in floors:
			var lx := key & 15
			var ly := (key >> 4) & 15
			var lz := key >> 8
			var wy := origin.y + ly
			var kind := kind_at(col_s[lz * 16 + lx], wy)
			if kind == Kind.NONE or not _rock(out.get_voxel(lx, ly, lz)):
				continue
			var wx := origin.x + lx
			var wz := origin.z + lz
			var r := WorldGen.hashf(wx, wy, wz, seed_value + 41)
			var up_ok := ly + 1 < sy and out.get_voxel(lx, ly + 1, lz) == AIR
			match kind:
				Kind.MOSSDEEP:
					# clay pools in patches about 5 blocks across, moss everywhere else
					if ly >= 1 and WorldGen.hash3(floori(wx / 5.0), wy, floori(wz / 5.0), seed_value + 43) % 5 == 0 \
							and _rock(out.get_voxel(lx, ly - 1, lz)):
						out.set_voxel(WATER, lx, ly, lz)
						out.set_voxel(CLAY, lx, ly - 1, lz)
					else:
						out.set_voxel(MOSS, lx, ly, lz)
						if up_ok and r < 0.22:
							out.set_voxel(MOSS_CARPET if r < 0.08 else TALL_GRASS, lx, ly + 1, lz)
				Kind.SPIRE:
					out.set_voxel(SPIRE_STONE, lx, ly, lz)
					if up_ok and r < 0.14:
						out.set_voxel(SPIRE, lx, ly + 1, lz)
				Kind.SULFUR:
					var cin := WorldGen.hash3(wx >> 2, wy >> 2, wz >> 2, seed_value + 47) % 3 == 0
					out.set_voxel(CINNABAR if cin else SULFUR_ROCK, lx, ly, lz)
					if up_ok and r < 0.1:
						out.set_voxel(SULFUR_SPIKE, lx, ly + 1, lz)
		for key: int in roofs:
			var lx := key & 15
			var ly := (key >> 4) & 15
			var lz := key >> 8
			var wy := origin.y + ly
			var kind := kind_at(col_s[lz * 16 + lx], wy)
			if kind == Kind.NONE or not _rock(out.get_voxel(lx, ly, lz)):
				continue
			var wx := origin.x + lx
			var wz := origin.z + lz
			var hh := WorldGen.hash3(wx, wy, wz, seed_value + 53)
			var r := float(hh % 1000) / 1000.0
			match kind:
				Kind.MOSSDEEP:
					out.set_voxel(MOSS, lx, ly, lz)
					if r < 0.2:  # glow vines 1-4 long, some with berries at the tip
						var n := 1 + (hh >> 10) % 4
						for i in range(1, n + 1):
							if ly - i < 0 or out.get_voxel(lx, ly - i, lz) != AIR:
								break
							var tip := i == n or ly - i - 1 < 0 or out.get_voxel(lx, ly - i - 1, lz) != AIR
							out.set_voxel(GLOW_VINE_BERRIES if tip and (hh >> 14) & 1 else GLOW_VINE, lx, ly - i, lz)
				Kind.SPIRE:
					out.set_voxel(SPIRE_STONE, lx, ly, lz)
					if r < 0.18:
						for i in range(1, 2 + (hh >> 10) % 2):
							if ly - i < 0 or out.get_voxel(lx, ly - i, lz) != AIR:
								break
							out.set_voxel(HANGING_SPIRE, lx, ly - i, lz)
				Kind.SULFUR:
					out.set_voxel(SULFUR_ROCK, lx, ly, lz)


	## The geode of column cell (cx, cz), or {} (center "c" Vector3i, radius "r").
	func geode_in_cell(cx: int, cz: int) -> Dictionary:
		if WorldGen.hashf(cx, 77, cz, seed_value) >= GEODE_CHANCE:
			return {}
		var h := WorldGen.hash3(cx, 78, cz, seed_value)
		var c := Vector3i(cx * GEODE_CELL + 8 + h % (GEODE_CELL - 16), GEODE_Y_MIN + (h >> 6) % (GEODE_Y_MAX - GEODE_Y_MIN),
			cz * GEODE_CELL + 8 + (h >> 13) % (GEODE_CELL - 16))
		return {"c": c, "r": 4.5 + float((h >> 20) % 3) * 0.5}


	## Writes the parts of Chime Geodes that fall in this block: a dark crust, a pale rind, a lining of chime crystal with
	## budding chime here and there (a cluster or bud on its inner face), hollow inside.
	func geodes(gen: WorldGen, out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
		if origin.y + size.y <= GEODE_Y_MIN - 7 or origin.y > GEODE_Y_MAX + 7:
			return
		var c0x := floori(float(origin.x - 8) / GEODE_CELL)
		var c1x := floori(float(origin.x + size.x + 8) / GEODE_CELL)
		var c0z := floori(float(origin.z - 8) / GEODE_CELL)
		var c1z := floori(float(origin.z + size.z + 8) / GEODE_CELL)
		for cz in range(c0z, c1z + 1):
			for cx in range(c0x, c1x + 1):
				var g := geode_in_cell(cx, cz)
				if g.is_empty():
					continue
				var c: Vector3i = g.c
				var rad: float = g.r
				var ri := ceili(rad + 0.5)
				var lo := (c - Vector3i(ri, ri, ri) - origin).clamp(Vector3i.ZERO, size)
				var hi := (c + Vector3i(ri + 1, ri + 1, ri + 1) - origin).clamp(Vector3i.ZERO, size)
				if lo.x >= hi.x or lo.y >= hi.y or lo.z >= hi.z:
					continue
				if gen.height_at(c.x, c.z) < c.y + ri + 5:
					continue  # too near the surface or the sea floor
				_shell(out, origin, c, rad, lo, hi)


	func _shell(out: VoxelBuffer, origin: Vector3i, c: Vector3i, rad: float, lo: Vector3i, hi: Vector3i) -> void:
		var r_air := (rad - 2.2) * (rad - 2.2)
		var r_lin := (rad - 1.2) * (rad - 1.2)
		var r_rind := (rad - 0.4) * (rad - 0.4)
		var r_out := (rad + 0.5) * (rad + 0.5)
		var buds: Array[Vector3i] = []
		for ly in range(lo.y, hi.y):
			for lz in range(lo.z, hi.z):
				for lx in range(lo.x, hi.x):
					var d := Vector3i(lx, ly, lz) + origin - c
					var d2 := float(d.x * d.x + d.y * d.y + d.z * d.z)
					if d2 > r_out:
						continue
					if out.get_voxel(lx, ly, lz) == BEDROCK:
						continue
					var v := CRUST
					if d2 < r_air:
						v = AIR
					elif d2 < r_lin:
						var w := origin + Vector3i(lx, ly, lz)
						if WorldGen.hash3(w.x, w.y, w.z, seed_value + 91) % 8 == 0:
							v = BUDDING
							buds.append(Vector3i(lx, ly, lz))
						else:
							v = CRYSTAL
					elif d2 < r_rind:
						v = RIND
					out.set_voxel(v, lx, ly, lz)
		# A bud or a cluster on the inner face of each budding block (towards the middle), where that is in this block.
		var s := out.get_size()
		for b: Vector3i in buds:
			var d := c - (b + origin)
			var step := Vector3i(signi(d.x), 0, 0)
			if absi(d.y) >= absi(d.x) and absi(d.y) >= absi(d.z):
				step = Vector3i(0, signi(d.y), 0)
			elif absi(d.z) >= absi(d.x):
				step = Vector3i(0, 0, signi(d.z))
			var p := b + step
			if p.x < 0 or p.y < 0 or p.z < 0 or p.x >= s.x or p.y >= s.y or p.z >= s.z or out.get_voxel(p.x, p.y, p.z) != AIR:
				continue
			var w := origin + b
			out.set_voxel(CLUSTER if WorldGen.hash3(w.x, w.y, w.z, seed_value + 93) % 3 else BUD, p.x, p.y, p.z)


# ------------------------------------------------------------------ fixture: hush_gen.gd
class HushGen:
	## M147 generator helper (runs on godot_voxel worker threads like WorldGen: it only reads ids copied in _init and its
	## own noise). Two features, each only in worlds made with it:
	##   "the_hush"      (WorldGen.hush) the Hush: in columns where one 2D noise is above HUSH_S, the caves of 16-block
	##                   blocks lying wholly below HUSH_TOP get Hushmoss floors and roofs, with Listeners, wild Wailers
	##                   (state 1) and Hush Hearts standing on the floors. WorldGen._carve_caves records those floors and
	##                   roofs (the column's cave-biome noise is set to NEUTRAL there, so no other cave biome dresses it)
	##   "pale_hollows"  (WorldGen.pale_hollows, new_biomes only) one roll per PALE_CELL square: in Shade Wood, a pale
	##                   tree (duskwood trunk with a Stillwood Heart in it, a duskwood crown) with Pale Moss on the
	##                   ground round it. Hush.populate wakes a Stillwood by each heart at night (pale_heart_in_cell).

	const HUSH_TOP := -32       ## only blocks wholly below this hold the Hush (16-block blocks: y -48..-33 and down)
	const HUSH_S := 0.38        ## hush noise above this: a Hush column
	const NEUTRAL := 0.2        ## a cave-biome noise value that CaveGen.kind_at reads as no cave biome
	const PALE_CELL := 40
	const PALE_CHANCE := 0.5
	const PALE_R := 9           ## pale moss this far round the heart tree
	const LISTENER_CHANCE := 0.035
	const WAILER_CHANCE := 0.006
	const HEART_CHANCE := 0.003

	var seed_value: int
	var _n := FastNoiseLite.new()
	var AIR := 0
	var WATER: int; var LAVA: int; var BEDROCK: int; var GRASS: int; var DIRT: int
	var HUSHMOSS: int; var LISTENER: int; var WAILER_WILD: int; var HEART: int
	var PALE_MOSS: int; var STILL_HEART: int; var DUSK_LOG: int; var DUSK_LEAVES: int; var LITTER: int


	func _init(gen: WorldGen, R: Reg) -> void:
		seed_value = gen.seed_value
		_n.seed = seed_value + 147 * 7919
		_n.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
		_n.fractal_octaves = 1
		_n.frequency = 0.005
		WATER = gen.WATER; LAVA = gen.LAVA; BEDROCK = gen.BEDROCK; GRASS = gen.GRASS; DIRT = gen.DIRT
		HUSHMOSS = R.voxel_id("hushmoss"); LISTENER = R.voxel_id("listener"); WAILER_WILD = R.voxel_id("wailer", 1)
		HEART = R.voxel_id("hush_heart")
		PALE_MOSS = R.voxel_id("pale_moss"); STILL_HEART = R.voxel_id("stillwood_heart")
		DUSK_LOG = R.voxel_id("dusk_log"); DUSK_LEAVES = R.voxel_id("dusk_leaves"); LITTER = R.voxel_id("leaf_litter")


	## Whether column (x, z) is a Hush column (the Hush is there below HUSH_TOP).
	func is_hush_col(x: int, z: int) -> bool:
		return _n.get_noise_2d(x, z) > HUSH_S


	## Whether world position `p` of `gen` lies in the Hush (false in worlds made without it).
	static func at(gen: WorldGen, p: Vector3i) -> bool:
		return gen != null and gen.hush and gen.cave_biomes and gen.hush_gen != null and p.y < HUSH_TOP \
			and gen.hush_gen.is_hush_col(p.x, p.z)


	func _ground(v: int) -> bool:
		return v != AIR and v != WATER and v != LAVA and v != BEDROCK


	## Dresses the Hush floors and roofs of one block (keys as CaveGen.decorate: lx | ly << 4 | lz << 8), only in columns
	## marked in `cols` (size.x * size.z bytes).
	func decorate(out: VoxelBuffer, origin: Vector3i, floors: PackedInt32Array, roofs: PackedInt32Array, cols: PackedByteArray) -> void:
		var sy := out.get_size().y
		var sx := out.get_size().x
		for key: int in floors:
			var lx := key & 15
			var ly := (key >> 4) & 15
			var lz := key >> 8
			if cols[lz * sx + lx] == 0 or origin.y + ly >= HUSH_TOP or not _ground(out.get_voxel(lx, ly, lz)):
				continue
			var w := origin + Vector3i(lx, ly, lz)
			var r := WorldGen.hashf(w.x, w.y, w.z, seed_value + 147)
			var up_ok := ly + 1 < sy and out.get_voxel(lx, ly + 1, lz) == AIR
			if up_ok and r < HEART_CHANCE:
				out.set_voxel(HEART, lx, ly, lz)
				continue
			out.set_voxel(HUSHMOSS, lx, ly, lz)
			if not up_ok:
				continue
			if r < HEART_CHANCE + WAILER_CHANCE:
				out.set_voxel(WAILER_WILD, lx, ly + 1, lz)
			elif r < HEART_CHANCE + WAILER_CHANCE + LISTENER_CHANCE:
				out.set_voxel(LISTENER, lx, ly + 1, lz)
		for key: int in roofs:
			var lx := key & 15
			var ly := (key >> 4) & 15
			var lz := key >> 8
			if cols[lz * sx + lx] == 0 or origin.y + ly >= HUSH_TOP or not _ground(out.get_voxel(lx, ly, lz)):
				continue
			out.set_voxel(HUSHMOSS, lx, ly, lz)


	# ------------------------------------------------------------------ Pale Hollows
	## The Stillwood Heart of pale cell (cx, cz) (its world position), or Vector3i.MIN when the cell has none.
	func pale_heart_in_cell(gen: WorldGen, cx: int, cz: int) -> Vector3i:
		if WorldGen.hashf(cx, 147, cz, seed_value) >= PALE_CHANCE:
			return Vector3i.MIN
		var h := WorldGen.hash3(cx, 148, cz, seed_value)
		var x := cx * PALE_CELL + 8 + h % (PALE_CELL - 16)
		var z := cz * PALE_CELL + 8 + (h >> 8) % (PALE_CELL - 16)
		var g := gen.height_at(x, z)
		if g <= WorldGen.SEA_LEVEL + 1 or gen.biome_at(x, z, g) != WorldGen.Biome.SHADE_WOOD:
			return Vector3i.MIN
		return Vector3i(x, g + 3, z)


	## Stamps the pale trees and pale moss of the cells reaching into this block.
	func pale(gen: WorldGen, out: VoxelBuffer, origin: Vector3i, size: Vector3i) -> void:
		var reach := PALE_R + 1
		var c0x := floori(float(origin.x - reach) / PALE_CELL)
		var c1x := floori(float(origin.x + size.x + reach) / PALE_CELL)
		var c0z := floori(float(origin.z - reach) / PALE_CELL)
		var c1z := floori(float(origin.z + size.z + reach) / PALE_CELL)
		for cz in range(c0z, c1z + 1):
			for cx in range(c0x, c1x + 1):
				var hp := pale_heart_in_cell(gen, cx, cz)
				if hp == Vector3i.MIN:
					continue
				_pale_ground(gen, out, origin, size, hp)
				_pale_tree(out, origin, size, hp)


	func _pale_ground(gen: WorldGen, out: VoxelBuffer, origin: Vector3i, size: Vector3i, hp: Vector3i) -> void:
		for dz in range(-PALE_R, PALE_R + 1):
			for dx in range(-PALE_R, PALE_R + 1):
				if dx * dx + dz * dz > PALE_R * PALE_R:
					continue
				var x := hp.x + dx
				var z := hp.z + dz
				if x < origin.x or z < origin.z or x >= origin.x + size.x or z >= origin.z + size.z:
					continue
				var y := gen.height_at(x, z) - origin.y
				if y < 0 or y >= size.y:
					continue
				var v := out.get_voxel(x - origin.x, y, z - origin.z)
				if v == GRASS or v == DIRT or v == LITTER:
					out.set_voxel(PALE_MOSS, x - origin.x, y, z - origin.z)
					if y + 1 < size.y and out.get_voxel(x - origin.x, y + 1, z - origin.z) == LITTER:
						out.set_voxel(AIR, x - origin.x, y + 1, z - origin.z)


	func _put(out: VoxelBuffer, origin: Vector3i, size: Vector3i, w: Vector3i, v: int, only_air := false) -> void:
		var l := w - origin
		if l.x < 0 or l.y < 0 or l.z < 0 or l.x >= size.x or l.y >= size.y or l.z >= size.z:
			return
		if only_air and out.get_voxel(l.x, l.y, l.z) != AIR:
			return
		out.set_voxel(v, l.x, l.y, l.z)


	## A duskwood trunk from the ground up seven blocks with the heart three up (hp), and a round crown.
	func _pale_tree(out: VoxelBuffer, origin: Vector3i, size: Vector3i, hp: Vector3i) -> void:
		var ground := hp.y - 3
		for y in range(ground + 1, ground + 8):
			_put(out, origin, size, Vector3i(hp.x, y, hp.z), STILL_HEART if y == hp.y else DUSK_LOG)
		for dy in range(5, 10):
			var r := 3 if dy < 8 else 2
			for dz in range(-r, r + 1):
				for dx in range(-r, r + 1):
					if absi(dx) + absi(dz) > r + 1 or (dx == 0 and dz == 0 and dy < 8):
						continue
					_put(out, origin, size, Vector3i(hp.x + dx, ground + dy, hp.z + dz), DUSK_LEAVES, true)


# ------------------------------------------------------------------ fixture: seabed.gd
class Seabed:
	## M143 the seabed (PARITY M4, seabed part), only in worlds made with World.FEATURES "seabed" (WorldGen.seabed):
	## ocean columns get a variant by temperature (climate at the 16-block column's centre, so a chunk is one kind):
	##   warm       sand floors, reef patches of Reef Coral blocks with coral fans, plenty of seagrass
	##   temperate  kelpweed forests in patches, seagrass, the floor as before (sand, gravel when deep)
	##   cold       gravel floors, scattered kelpweed and a little seagrass (the surface may freeze, as before)
	## Plants only replace water, so caves, ruins and anything else keep their blocks. Random ticks (World): kelpweed
	## grows a block at a time up to KELP_MAX while water stays above it; coral blocks and fans with no water beside
	## them die ("dies_to"); underwater plants with no water round them break.

	const WARM_T := 0.3       ## climate temperature above this: a warm sea
	const COLD_T := -0.3      ## below this: a cold sea
	const KELP_MAX := 16      ## the tallest a kelpweed column grows
	const GROW_CHANCE := 0.14

	var KELP: int; var SEAGRASS: int; var DEAD_CORAL: int
	var GLOW_POD: int
	var pods := false  ## M152: Glow Pods on warm reefs (World.FEATURES "glow_pods")
	var CORALS: PackedInt32Array
	var FANS: PackedInt32Array


	func _init(R: Reg) -> void:
		KELP = R.voxel_id("kelpweed")
		SEAGRASS = R.voxel_id("seagrass")
		GLOW_POD = R.voxel_id("glow_pod")
		DEAD_CORAL = R.voxel_id("dead_reef_coral")
		CORALS = PackedInt32Array([R.voxel_id("rose_reef_coral"), R.voxel_id("amber_reef_coral"), R.voxel_id("violet_reef_coral")])
		FANS = PackedInt32Array([R.voxel_id("rose_coral_fan"), R.voxel_id("amber_coral_fan"), R.voxel_id("violet_coral_fan")])


	## "warm", "temperate" or "cold" for the sea at (x, z) (by the 16-block column it lies in).
	static func kind_at(g: WorldGen, x: float, z: float) -> String:
		var t := g.climate(floorf(x / 16.0) * 16.0 + 8.0, floorf(z / 16.0) * 16.0 + 8.0).x
		return "warm" if t > WARM_T else ("cold" if t < COLD_T else "temperate")


	## Dresses the ocean columns of one generated block (after the terrain and caves, before trees and structures).
	func decorate(g: WorldGen, out: VoxelBuffer, origin: Vector3i, size: Vector3i, heights: PackedInt32Array,
			biomes: PackedInt32Array) -> void:
		var oy := origin.y
		var kind := kind_at(g, origin.x, origin.z)
		var sd := g.seed_value
		var water := g.WATER
		for lz in size.z:
			for lx in size.x:
				var i := lz * size.x + lx
				var h := heights[i]
				if not WorldGen.is_ocean(biomes[i]) or h >= WorldGen.SEA_LEVEL - 3:
					continue
				var top := h - oy
				if top < -1 or top >= size.y:
					continue  # neither the floor nor the water just above it is in this block
				var wx := origin.x + lx
				var wz := origin.z + lz
				if top >= 0:  # the floor: warm seas sandy, cold ones gravelly
					var fv := out.get_voxel(lx, top, lz)
					if kind == "warm" and fv == g.GRAVEL:
						out.set_voxel(g.SAND, lx, top, lz)
					elif kind == "cold" and fv == g.SAND:
						out.set_voxel(g.GRAVEL, lx, top, lz)
				var depth := WorldGen.SEA_LEVEL - h
				var r := WorldGen.hashf(wx, 70, wz, sd)
				match kind:
					"warm":
						var reef := WorldGen.hash3(wx >> 3, 71, wz >> 3, sd) % 3 == 0
						if reef and depth >= 4 and r < 0.55:
							var c := CORALS[WorldGen.hash3(wx >> 2, 73, wz >> 2, sd) % 3]
							var tall := 1 + (1 if r < 0.2 else 0)
							for k in tall:
								_put(out, lx, top + 1 + k, lz, c, water)
							if WorldGen.hashf(wx, 74, wz, sd) < 0.5:
								_put(out, lx, top + 1 + tall, lz, FANS[WorldGen.hash3(wx, 75, wz, sd) % 3], water)
						elif reef and r < 0.65:
							_put(out, lx, top + 1, lz, FANS[WorldGen.hash3(wx, 75, wz, sd) % 3], water)
						elif pods and reef and r < 0.7 and GLOW_POD > 0:
							_put(out, lx, top + 1, lz, GLOW_POD, water)  # M152
						elif r < 0.85 and r > (0.55 if reef else 0.5):
							_put(out, lx, top + 1, lz, SEAGRASS, water)
					"temperate":
						var forest := WorldGen.hash3(wx >> 4, 72, wz >> 4, sd) % 2 == 0
						if forest and r < 0.2 and depth >= 5:
							var n := mini(2 + WorldGen.hash3(wx, 76, wz, sd) % (depth - 3), KELP_MAX)
							for k in n:
								_put(out, lx, top + 1 + k, lz, KELP, water)
						elif r > 0.62:
							_put(out, lx, top + 1, lz, SEAGRASS, water)
					"cold":
						var bed := WorldGen.hash3(wx >> 4, 72, wz >> 4, sd) % 3 == 0
						if bed and r < 0.1 and depth >= 5:
							var n2 := mini(2 + WorldGen.hash3(wx, 76, wz, sd) % (depth - 3), KELP_MAX)
							for k in n2:
								_put(out, lx, top + 1 + k, lz, KELP, water)
						elif r > 0.92:
							_put(out, lx, top + 1, lz, SEAGRASS, water)


	static func _put(out: VoxelBuffer, x: int, y: int, z: int, v: int, water: int) -> void:
		if y >= 0 and y < out.get_size().y and out.get_voxel(x, y, z) == water:
			out.set_voxel(v, x, y, z)


# ------------------------------------------------------------------ fixture: canes.gd
class Canes:
	## M151 Reedwood (tools/data_canes.py): thickets of tall canes in jungles, and how a cane grows.
	## Generation is gated on World.FEATURES "reedwood" (WorldGen.reedwood), so older worlds' unexplored land stays as it
	## was. A thicket is a 2D patch (PATCH-block cells, one in PATCH_ODDS) inside jungle; each grass column in it holds
	## a cane at DENSITY, as tall as its column's height (height_at) allows inside the generated block. Canes then grow
	## on random ticks (block key "cane_tick", from World._on_random_tick) a block at a time up to the same height.

	const PATCH := 6           ## thicket cells are PATCH x PATCH columns
	const PATCH_ODDS := 3      ## one cell in this many holds a thicket
	const DENSITY := 0.45      ## share of a thicket's grass columns with a cane
	const MIN_H := 6
	const MAX_H := 14
	const GROW_CHANCE := 0.35  ## per random tick on the top cane (reeds: 0.1), so canes shoot up fast
	const STANDS_ON := ["grass", "dirt", "sand", "desert_sand", "red_sand", "mud", "podzol", "moss_block", "coarse_dirt",
		"farmland", "reedwood_cane"]



	## How tall the canes of column x, z grow (MIN_H..MAX_H; the same for generation and growing).
	static func height_at(x: int, z: int, s: int) -> int:
		return MIN_H + WorldGen.hash3(x, 151, z, s) % (MAX_H - MIN_H + 1)


	## Whether column x, z lies in a thicket (worlds with "reedwood"; the biome is checked by the caller).
	static func in_thicket(x: int, z: int, s: int) -> bool:
		return WorldGen.hash3(floori(x / float(PATCH)), 152, floori(z / float(PATCH)), s) % PATCH_ODDS == 0


	## Generator pass (WorldGen._generate_block, after the plants): canes on jungle grass in thickets.
	static func decorate(gen: WorldGen, out: VoxelBuffer, origin: Vector3i, size: Vector3i, heights: PackedInt32Array,
			biomes: PackedInt32Array, cane: int) -> void:
		for lz in size.z:
			for lx in size.x:
				if biomes[lz * size.x + lx] != WorldGen.Biome.JUNGLE:
					continue
				var wx := origin.x + lx
				var wz := origin.z + lz
				if not in_thicket(wx, wz, gen.seed_value) or WorldGen.hashf(wx, 153, wz, gen.seed_value) >= DENSITY:
					continue
				var h := heights[lz * size.x + lx]
				var ly := h + 1 - origin.y
				if ly < 1 or ly >= size.y or h < WorldGen.SEA_LEVEL:
					continue
				if out.get_voxel(lx, ly - 1, lz) != gen.GRASS:
					continue
				var top := mini(ly + height_at(wx, wz, gen.seed_value), size.y)
				for y in range(ly, top):
					var cur := out.get_voxel(lx, y, lz)
					if cur != gen.AIR and cur != gen.TALL_GRASS and cur != gen.FERN:
						break
					out.set_voxel(cane, lx, y, lz)


# ------------------------------------------------------------------ fixture: flora.gd
class Flora:
	## M149 (PARITY L23): tall flowers and huge mushrooms.
	## - Generation (worlds with World.FEATURES "tall_flora", WorldGen.tall_flora): after WorldGen._decorate, tall flowers
	##   (model "tall_cross": one voxel drawn two blocks high, so the cell above is kept clear) in patches on grass in
	##   grassland, forests, groves and savanna, and now and then a huge mushroom in a swamp. A mushroom is only stamped
	##   when all of it fits in the buffer being generated, so the result never depends on neighbour chunks.
	## - Bone meal (Farming.fertilise -> fertilise): a small mushroom on soil grows into a huge one when there is room
	##   (host only, like saplings); a tall flower drops a copy of itself.

	const TALL := ["violet_plume", "briar_rose", "cloudbloom", "sunturner"]
	const SWAMP_MUSHROOM := 0.0025   ## chance per swamp grass column (before the fit test)
	const MUSHROOM_CHANCE := 0.4     ## bone meal: chance a mushroom grows (as saplings, M20)

	## Per biome: [chance per grass column, tall flower indices that grow there]
	const RATES := {
		WorldGen.Biome.GRASSLAND: [0.006, [3, 2, 0]],
		WorldGen.Biome.FOREST: [0.004, [1, 0, 2]],
		WorldGen.Biome.BIRCH_FOREST: [0.004, [0, 2]],
		WorldGen.Biome.MAPLE_FOREST: [0.004, [1, 0]],
		WorldGen.Biome.SAVANNA: [0.003, [3]],
		WorldGen.Biome.BLOSSOM_GROVE: [0.008, [2, 0]],
		WorldGen.Biome.DAPPLED_FOREST: [0.006, [1, 2, 0]],
		WorldGen.Biome.MEADOW: [0.012, [3, 2, 0, 1]],  # M159
		WorldGen.Biome.FLOWER_FIELD: [0.02, [3, 2, 0, 1]],
	}

	static var Registry: Reg  ## fixture: set by WorldGen._init
	static var _ids := PackedInt32Array()
	static var _stem := 0
	static var _brown := 0
	static var _red := 0


	static func _ensure() -> void:
		if not _ids.is_empty():
			return
		_ids = PackedInt32Array([Registry.voxel_id("violet_plume"), Registry.voxel_id("briar_rose"),
			Registry.voxel_id("cloudbloom"), Registry.voxel_id("sunturner")])
		_stem = Registry.voxel_id("mushroom_stem")
		_brown = Registry.voxel_id("brown_mushroom_cap")
		_red = Registry.voxel_id("red_mushroom_cap")


	## The cells of a huge mushroom whose stem foot is at (0, 0, 0): [offset, voxel, replaces leaves/plants too].
	static func mushroom_cells(red: bool, hgt: int) -> Array:
		_ensure()
		var out: Array = []
		for ly in hgt:
			out.append([Vector3i(0, ly, 0), _stem, true])
		if not red:  # a flat brown cap, seven across with the corners cut
			for dz in range(-3, 4):
				for dx in range(-3, 4):
					if absi(dx) == 3 and absi(dz) == 3:
						continue
					out.append([Vector3i(dx, hgt, dz), _brown, true])
			return out
		for ly in range(hgt - 2, hgt):  # a red dome: walls round the stem's top, a roof over it
			for dz in range(-2, 3):
				for dx in range(-2, 3):
					if (absi(dx) == 2 or absi(dz) == 2) and not (absi(dx) == 2 and absi(dz) == 2):
						out.append([Vector3i(dx, ly, dz), _red, false])
		for dz in range(-1, 2):
			for dx in range(-1, 2):
				out.append([Vector3i(dx, hgt, dz), _red, true])
		return out


	## Generator pass (WorldGen.generate, after _decorate when WorldGen.tall_flora is on).
	static func decorate(gen: WorldGen, out: VoxelBuffer, origin: Vector3i, size: Vector3i, heights: PackedInt32Array,
			biomes: PackedInt32Array) -> void:
		_ensure()
		for lz in size.z:
			for lx in size.x:
				var h := heights[lz * size.x + lx]
				var ly := h + 1 - origin.y
				if ly < 1 or ly + 1 >= size.y or h < WorldGen.SEA_LEVEL:
					continue
				if out.get_voxel(lx, ly - 1, lz) != gen.GRASS:
					continue
				var wx := origin.x + lx
				var wz := origin.z + lz
				var bi := biomes[lz * size.x + lx]
				var r := WorldGen.hashf(wx, 149, wz, gen.seed_value)
				if bi == WorldGen.Biome.SWAMP:
					if r < SWAMP_MUSHROOM:
						var red := WorldGen.hash3(wx, 150, wz, gen.seed_value) % 2 == 0
						var hgt := 5 + WorldGen.hash3(wx, 151, wz, gen.seed_value) % 3
						_stamp_buffer(gen, out, Vector3i(lx, ly, lz), red, hgt)
					continue
				if not RATES.has(bi):
					continue
				var rate: Array = RATES[bi]
				if r >= float(rate[0]):
					continue
				var cur := out.get_voxel(lx, ly, lz)
				if (cur != gen.AIR and cur != gen.TALL_GRASS) or out.get_voxel(lx, ly + 1, lz) != gen.AIR:
					continue
				var kinds: Array = rate[1]
				var patch := WorldGen.hash3(wx >> 4, 152, wz >> 4, gen.seed_value) % kinds.size()
				out.set_voxel(_ids[int(kinds[patch])], lx, ly, lz)


	static func _stamp_buffer(gen: WorldGen, out: VoxelBuffer, foot: Vector3i, red: bool, hgt: int) -> void:
		var s := out.get_size()
		if foot.x < 3 or foot.z < 3 or foot.x > s.x - 4 or foot.z > s.z - 4 or foot.y + hgt + 1 >= s.y:
			return  # not wholly inside this buffer: skipped, so neighbours never matter
		for c: Array in mushroom_cells(red, hgt):
			var p: Vector3i = foot + c[0]
			var cur := out.get_voxel(p.x, p.y, p.z)
			if cur == gen.AIR or cur == gen.TALL_GRASS or cur == gen.FERN or (bool(c[2]) and Registry.is_replaceable(cur)):
				out.set_voxel(int(c[1]), p.x, p.y, p.z)


# ------------------------------------------------------------------ fixture: structures.gd
class Structures:
	## M11 generated structures. The world is split into REGION x REGION columns; each region holds at most one
	## structure, picked from the seed (so any chunk, on any thread, can work out what overlaps it).
	## Kinds: ruin (loot chest), watchtower (raiders + chest on top), shrine (waystone), dungeon (underground,
	## monster cage + 2 chests), mineshaft (M63: underground tunnels with rails, timber and 2 chests; only in worlds
	## made since, in regions that had no structure, so older worlds never get one half cut off), hamlet (M106: a
	## village of cottages round a well, class Hamlets; likewise only in worlds made since, in a region with no other
	## structure, tried before the mineshaft), witch hut (M134: a hedge witch's hut on stilts in a swamp; only in worlds
	## made with the "witch_huts" feature, in a swamp region with no other structure, tried after the mineshaft).
	## M143: with the "explorer_sites" feature, regions still empty after all that get a kind from SiteGen (SITE_KINDS:
	## sand temples, jungle shrines, proving halls, sunken keeps, camps, snow huts, shipwrecks, ocean ruins); with
	## "sifting", ruins and hamlet wells get sifting blocks (features/explore/site_gen.gd).
	## Templates are lists of [dx, dy, dz, block, keep chance] around the
	## structure origin.

	const REGION := 96
	const MARGIN := 14
	const CHANCE := 0.6
	const KINDS := ["ruin", "watchtower", "shrine", "dungeon", "mineshaft", "hamlet", "witch_hut"]
	const SITE_KINDS := SiteGen.KINDS  ## M143 (worlds with "explorer_sites" only)
	const NAMES := {"ruin": "Ruin", "watchtower": "Watchtower", "shrine": "Waystone Shrine", "dungeon": "Dungeon",
		"mineshaft": "Mineshaft", "hamlet": "Hamlet", "witch_hut": "Witch Hut", "sand_temple": "Sand Temple",
		"jungle_shrine": "Jungle Shrine", "proving_halls": "Proving Halls", "sunken_keep": "Sunken Keep",
		"abandoned_camp": "Abandoned Camp", "snow_hut": "Snow Hut", "shipwreck": "Shipwreck", "ocean_ruin": "Ocean Ruin",
		"hushed_hall": "Hushed Hall", "tidewatch_temple": "Tidewatch Temple", "old_manor": "Old Manor",
		"fallen_gate": "Fallen Gate"}  # M155
	const DEEP_KINDS := DeepGen.DEEP_KINDS  ## M147 (worlds with "the_hush" / "tidewatch" only)
	const MANOR_KINDS := ManorGen.MANOR_KINDS  ## M150 (worlds with "old_manors" only)
	const SHAFT_LEN := 20  ## tunnel length each way from the hub (stamp_into reaches MARGIN + 10 = 24 at most)
	const SURFACE := {"ruin": true, "watchtower": true, "shrine": true}
	const LOOT := {"ruin": "ruin", "watchtower": "tower", "dungeon": "dungeon", "mineshaft": "mineshaft", "hamlet": "hamlet",
		"witch_hut": "witch_hut"}
	const HUT_CHANCE := 0.8  ## M134: of swamp regions left empty, how many get a witch hut
	const HUT_FLOOR := 2     ## the hut's floor stands this far above the water (or ground)
	const REACH := 32  ## how far past a chunk to look for structures that may reach into it (a hamlet's lane)

	static var Registry: Reg  ## fixture: set by WorldGen._init
	var gen: WorldGen
	var _v := {}             ## block id -> voxel
	var _templates := {}     ## kind -> Array of [dx, dy, dz, voxel or -1 (brick mix) or -2 (cobble mix), keep]
	var _radius := {"ruin": 6, "watchtower": 3, "shrine": 3, "dungeon": 4, "mineshaft": SHAFT_LEN, "hamlet": Hamlets.RADIUS,
		"witch_hut": 3}
	var mineshafts := false  ## M63: set by World from the save's "features" (new worlds only)
	var hamlets := false     ## M106: likewise
	var witch_huts := false  ## M134: likewise
	var sites := false       ## M143: likewise ("explorer_sites": SiteGen kinds in regions left empty)
	var sifting := false     ## M143: likewise ("sifting": sifting blocks in ruins and round hamlet wells)
	var site_gen: SiteGen
	var deep_gen: DeepGen    ## M147 Hushed Halls, Tidewatch Temples, infested keep bricks (flags on deep_gen, set by World)
	var manor_gen: ManorGen  ## M150 Old Manors (flag manor_gen.on, set by World)
	var enabled := true      ## M110: false in flat worlds made without structures
	var surface_only := false  ## M110: flat worlds have no dungeons or mineshafts (nothing underground to hold them)
	var hamlet_gen: Hamlets
	var _cache := {}         ## Vector2i region -> Dictionary (thread-safe enough: values are immutable once set)
	var _mutex := Mutex.new()


	func _init(p_gen: WorldGen) -> void:
		gen = p_gen
		for id in ["air", "stone_bricks", "mossy_stone_bricks", "cracked_stone_bricks", "cobblestone", "mossy_cobblestone",
				"chest", "waystone", "monster_cage", "oak_planks", "torch", "oak_fence", "oak_log", "cauldron",
				"red_mushroom", "brown_mushroom"]:
			_v[id] = Registry.voxel_id(id) if id != "air" else Registry.AIR
		_v["rail_ns"] = Registry.voxel_id("rail", 0)
		_v["rail_ew"] = Registry.voxel_id("rail", 1)
		for k in KINDS:
			_templates[k] = _build(k)
		hamlet_gen = Hamlets.new(gen)
		site_gen = SiteGen.new(self)
		_radius.merge(SiteGen.RADIUS)
		deep_gen = DeepGen.new(self)  # M147
		_radius.merge(DeepGen.D_RADIUS)
		manor_gen = ManorGen.new(self)  # M150
		_radius.merge(ManorGen.M_RADIUS)


	# ------------------------------------------------------------------ placement
	## The structure in region (rx, rz), or {} for none.
	func in_region(rx: int, rz: int) -> Dictionary:
		var key := Vector2i(rx, rz)
		_mutex.lock()
		var hit = _cache.get(key)
		_mutex.unlock()
		if hit != null:
			return hit
		var s := _pick(rx, rz)
		_mutex.lock()
		_cache[key] = s
		_mutex.unlock()
		return s


	func _pick(rx: int, rz: int) -> Dictionary:
		var s := pick_base(rx, rz)
		if s.is_empty() and (deep_gen.hush or deep_gen.tidewatch) and not (false) and enabled:
			var d := deep_gen.pick_deep(rx, rz)  # M147
			if not d.is_empty():
				return d
		if s.is_empty() and manor_gen.on and not (false) and enabled:
			var mn := manor_gen.pick_manor(rx, rz)  # M150
			if not mn.is_empty():
				return mn
		if s.is_empty() and sites and not (false) and enabled:
			return site_gen.pick(rx, rz)  # M143
		return s


	## Every kind but the M143 ones (SiteGen.keep_region asks this, so it never sees a keep).
	func pick_base(rx: int, rz: int) -> Dictionary:
		if false or not enabled:
			return {}
		var sd := gen.seed_value
		if WorldGen.hashf(rx, 501, rz, sd) > CHANCE:
			if hamlets:
				var hm := hamlet_gen.pick(rx, rz)
				if not hm.is_empty():
					return hm
			var ms := _pick_mineshaft(rx, rz) if mineshafts and not surface_only else {}
			if ms.is_empty() and witch_huts:
				return _pick_hut(rx, rz)  # M134
			return ms
		var h := WorldGen.hash3(rx, 502, rz, sd)
		var span := REGION - 2 * MARGIN
		var x := rx * REGION + MARGIN + h % span
		var z := rz * REGION + MARGIN + (h >> 8) % span
		var top := gen.height_at(x, z)
		var r := WorldGen.hashf(rx, 503, rz, sd)
		var kind := "ruin" if r < 0.3 else ("watchtower" if r < 0.5 else ("shrine" if r < 0.7 else "dungeon"))
		var bi := gen.biome_at(x, z, top)
		var dry := top > WorldGen.SEA_LEVEL + 1 and not WorldGen.is_ocean(bi) and top < 90
		if SURFACE.has(kind) and not dry:
			kind = "dungeon"
		var y := top + 1
		if kind == "dungeon" and surface_only:
			return {}
		if kind == "dungeon":
			y = clampi(top - 18, WorldGen.WORLD_BOTTOM + 8, 40)
			if top < WorldGen.SEA_LEVEL - 40:
				return {}
		var s := {"kind": kind, "x": x, "y": y, "z": z, "pos": Vector3i(x, y, z)}
		match kind:
			"ruin":
				s.chests = [Vector3i(x + 2, y, z - 2)]
			"watchtower":
				s.chests = [Vector3i(x, y + 11, z)]
				s.top = Vector3i(x, y + 11, z)
			"shrine":
				s.chests = []
				s.waystone = Vector3i(x, y, z)
			"dungeon":
				s.chests = [Vector3i(x + 3, y, z - 3), Vector3i(x - 3, y, z + 3)]
				s.cage = Vector3i(x, y, z)
		return s


	## M63: a mineshaft in a region with no other structure (a separate roll, so no other region changes).
	func _pick_mineshaft(rx: int, rz: int) -> Dictionary:
		var sd := gen.seed_value
		if WorldGen.hashf(rx, 504, rz, sd) > 0.45:
			return {}
		var h := WorldGen.hash3(rx, 505, rz, sd)
		var span := REGION - 2 * MARGIN
		var x := rx * REGION + MARGIN + h % span
		var z := rz * REGION + MARGIN + (h >> 8) % span
		var top := gen.height_at(x, z)
		if top < WorldGen.SEA_LEVEL - 30:
			return {}
		var y := clampi(top - 16, WorldGen.WORLD_BOTTOM + 8, 36)
		return {"kind": "mineshaft", "x": x, "y": y, "z": z, "pos": Vector3i(x, y, z),
			"chests": [Vector3i(x + SHAFT_LEN - 1, y, z + 1), Vector3i(x - 1, y, z - SHAFT_LEN + 1)]}


	## M134: a hedge witch's hut in a swamp region with no other structure: the first of a few seeded spots that is
	## swamp. Its floor stands HUT_FLOOR above the water (or the ground); "pos" is the floor's middle where she stands.
	func _pick_hut(rx: int, rz: int) -> Dictionary:
		var sd := gen.seed_value
		if WorldGen.hashf(rx, 506, rz, sd) > HUT_CHANCE:
			return {}
		var span := REGION - 2 * MARGIN
		for k in 6:
			var h := WorldGen.hash3(rx, 507 + k, rz, sd)
			var x := rx * REGION + MARGIN + h % span
			var z := rz * REGION + MARGIN + (h >> 8) % span
			var top := gen.height_at(x, z)
			if gen.biome_at(x, z, top) != WorldGen.Biome.SWAMP or top > WorldGen.SEA_LEVEL + 6:
				continue
			var y := maxi(top, WorldGen.SEA_LEVEL - 1) + HUT_FLOOR
			return {"kind": "witch_hut", "x": x, "y": y, "z": z, "pos": Vector3i(x, y + 1, z), "key": "%d,%d" % [rx, rz],
				"chests": [Vector3i(x - 1, y + 1, z - 1)]}
		return {}


	static func region_of(x: float, z: float) -> Vector2i:
		return Vector2i(floori(x / REGION), floori(z / REGION))


	## Structures whose origin lies within `r` blocks (horizontally) of `p`.
	func near(p: Vector3, r: float) -> Array:
		var out := []
		var a := region_of(p.x - r, p.z - r)
		var b := region_of(p.x + r, p.z + r)
		for rz in range(a.y, b.y + 1):
			for rx in range(a.x, b.x + 1):
				var s := in_region(rx, rz)
				if not s.is_empty() and Vector2(s.x, s.z).distance_to(Vector2(p.x, p.z)) <= r:
					out.append(s)
		return out


	## Nearest structure of `kind` from `p`, searching outwards up to `max_regions` rings. {} if none.
	func nearest(kind: String, p: Vector3, max_regions := 24) -> Dictionary:
		var c := region_of(p.x, p.z)
		var best := {}
		var best_d := INF
		for ring in max_regions + 1:
			for rz in range(c.y - ring, c.y + ring + 1):
				for rx in range(c.x - ring, c.x + ring + 1):
					if maxi(absi(rx - c.x), absi(rz - c.y)) != ring:
						continue
					var s := in_region(rx, rz)
					if s.is_empty() or s.kind != kind:
						continue
					var d := Vector2(s.x, s.z).distance_to(Vector2(p.x, p.z))
					if d < best_d:
						best_d = d
						best = s
			# Anything in a further ring is at least (ring) regions away.
			if not best.is_empty() and best_d < float(ring) * REGION:
				return best
		return best


	## Loot table for a generated chest at `pos` ("" when it is not one).
	func loot_at(pos: Vector3i) -> String:
		var r := region_of(pos.x, pos.z)
		var s := in_region(r.x, r.y)
		if not s.is_empty() and s.has("loot") and s.loot.has(pos):  # M143: each chest names its own table
			return str(s.loot[pos])
		if not s.is_empty() and LOOT.has(s.kind) and not s.has("loot") and pos in s.chests:
			return LOOT[s.kind]
		if sites or deep_gen.hush or deep_gen.tidewatch or manor_gen.on:  # M143: big halls and keeps reach past their region's edge (M147 too)
			for dz in range(-1, 2):
				for dx in range(-1, 2):
					var n := in_region(r.x + dx, r.y + dz)
					if (dx != 0 or dz != 0) and n.has("loot") and n.loot.has(pos):
						return str(n.loot[pos])
		return ""


	## M106: no tree grows in or right beside a hamlet.
	func blocks_tree(x: int, z: int) -> bool:
		if not hamlets and not witch_huts and not sites and not manor_gen.on:
			return false
		var reach := 20 if manor_gen.on else (14 if sites else 6)  # M143: a jungle shrine reaches 13 from its middle; M150 a manor 18
		var a := region_of(x - reach, z - reach)
		var b := region_of(x + reach, z + reach)
		for rz in range(a.y, b.y + 1):
			for rx in range(a.x, b.x + 1):
				var s := in_region(rx, rz)
				if not s.is_empty() and s.kind == "hamlet" and Hamlets.covers(s, x, z):
					return true
				if not s.is_empty() and s.kind == "witch_hut" and absi(x - int(s.x)) <= 5 and absi(z - int(s.z)) <= 5:
					return true  # M134
				if not s.is_empty() and site_gen.handles(s.kind) and site_gen.blocks_tree(s, x, z):
					return true  # M143 temples, shrines, camps, snow huts
				if not s.is_empty() and manor_gen.handles(s.kind) and manor_gen.blocks_tree(s, x, z):
					return true  # M150
		return false


	# ------------------------------------------------------------------ stamping
	func stamp_into(out: VoxelBuffer, origin: Vector3i) -> void:
		var size := out.get_size()
		var a := region_of(origin.x - REACH, origin.z - REACH)
		var b := region_of(origin.x + size.x + REACH, origin.z + size.z + REACH)
		for rz in range(a.y, b.y + 1):
			for rx in range(a.x, b.x + 1):
				var s := in_region(rx, rz)
				if s.is_empty():
					continue
				var rad: int = _radius[s.kind]
				if s.x + rad < origin.x or s.x - rad >= origin.x + size.x or s.z + rad < origin.z or s.z - rad >= origin.z + size.z:
					continue
				if deep_gen.handles(s.kind):  # M147
					deep_gen.stamp(out, origin, s)
					continue
				if manor_gen.handles(s.kind):  # M150
					manor_gen.stamp(out, origin, s)
					continue
				if site_gen.handles(s.kind):  # M143
					site_gen.stamp(out, origin, s)
					if deep_gen.mites and s.kind == "sunken_keep":  # M147: burrow mites in some of its bricks
						deep_gen.infest(out, origin, s)
					continue
				if s.kind == "hamlet":
					hamlet_gen.stamp(out, origin, s)
					if sifting:  # M143: sifting gravel round the well
						site_gen.hamlet_sifting(out, origin, s)
					continue
				if s.y + 14 < origin.y or s.y - 10 >= origin.y + size.y:
					continue
				_stamp(out, origin, s)


	func _stamp(out: VoxelBuffer, origin: Vector3i, s: Dictionary) -> void:
		var size := out.get_size()
		var sd := gen.seed_value
		var base := Vector3i(s.x, s.y, s.z)
		if s.kind == "witch_hut":  # M134: oak stilts at the corners, down into the water or ground
			for c: Vector2i in [Vector2i(-2, -2), Vector2i(2, -2), Vector2i(-2, 2), Vector2i(2, 2)]:
				var wx: int = s.x + c.x
				var wz: int = s.z + c.y
				for wy in range(gen.height_at(wx, wz) + 1, s.y):
					var l := Vector3i(wx, wy, wz) - origin
					if l.x >= 0 and l.y >= 0 and l.z >= 0 and l.x < size.x and l.y < size.y and l.z < size.z:
						out.set_voxel(_v.oak_log, l.x, l.y, l.z)
		if SURFACE.has(s.kind):  # foundations down to the ground
			var rad: int = _radius[s.kind]
			var fill: int = _v.cobblestone
			for dz in range(-rad, rad + 1):
				for dx in range(-rad, rad + 1):
					var wx: int = s.x + dx
					var wz: int = s.z + dz
					var ground := gen.height_at(wx, wz)
					for wy in range(ground + 1, s.y - 1):
						var l := Vector3i(wx, wy, wz) - origin
						if l.x >= 0 and l.y >= 0 and l.z >= 0 and l.x < size.x and l.y < size.y and l.z < size.z:
							out.set_voxel(fill, l.x, l.y, l.z)
		for e: Array in _templates[s.kind]:
			var w: Vector3i = base + Vector3i(e[0], e[1], e[2])
			var l := w - origin
			if l.x < 0 or l.y < 0 or l.z < 0 or l.x >= size.x or l.y >= size.y or l.z >= size.z:
				continue
			var keep: float = e[4]
			if keep < 1.0 and WorldGen.hashf(w.x, w.y, w.z, sd + 7) > keep:
				continue
			var v: int = e[3]
			if v == -1:
				var r := WorldGen.hashf(w.x, w.y, w.z, sd + 9)
				v = _v.stone_bricks if r < 0.5 else (_v.mossy_stone_bricks if r < 0.78 else _v.cracked_stone_bricks)
			elif v == -2:
				v = _v.mossy_cobblestone if WorldGen.hashf(w.x, w.y, w.z, sd + 11) < 0.4 else _v.cobblestone
			if out.get_voxel(l.x, l.y, l.z) == gen.BEDROCK:
				continue
			out.set_voxel(v, l.x, l.y, l.z)
		if sifting and s.kind == "ruin":  # M143
			site_gen.ruin_sifting(out, origin, s)


	# ------------------------------------------------------------------ templates
	func _build(kind: String) -> Array:
		var t := []
		var add := func(x: int, y: int, z: int, v: int, keep := 1.0): t.append([x, y, z, v, keep])
		match kind:
			"ruin":
				for x in range(-5, 6):
					for z in range(-5, 6):
						add.call(x, -1, z, -1, 0.9)
						for y in range(0, 5):
							var edge := absi(x) == 5 or absi(z) == 5
							if edge and y < 4:
								add.call(x, y, z, -1, [0.95, 0.75, 0.45, 0.2][y])
							elif not edge:
								add.call(x, y, z, _v.air)
				add.call(2, 0, -2, _v.chest)
				add.call(-2, 0, 2, _v.cobblestone)
				add.call(-2, 1, 2, _v.torch)
			"watchtower":
				var ring := []  # interior ring (radius 2) in walking order
				for x in range(-2, 3): ring.append(Vector2i(x, -2))
				for z in range(-1, 3): ring.append(Vector2i(2, z))
				for x in range(1, -3, -1): ring.append(Vector2i(x, 2))
				for z in range(1, -2, -1): ring.append(Vector2i(-2, z))
				for x in range(-3, 4):
					for z in range(-3, 4):
						add.call(x, -1, z, -2)
						var edge := absi(x) == 3 or absi(z) == 3
						for y in range(0, 10):
							add.call(x, y, z, -2 if edge else _v.air)
						# Top floor, open above the last steps.
						var hole := false
						for k in [7, 8, 9]:
							if ring[k] == Vector2i(x, z):
								hole = true
						add.call(x, 10, z, _v.air if hole else _v.oak_planks)
						for y in range(11, 13):
							add.call(x, y, z, _v.air)
						if edge and (x + z) % 2 == 0:
							add.call(x, 11, z, -2)
				for y in range(0, 10):  # stairs winding up the inside
					var c: Vector2i = ring[y % ring.size()]
					add.call(c.x, y, c.y, _v.cobblestone)
				add.call(0, 0, 3, _v.air)  # door
				add.call(0, 1, 3, _v.air)
				add.call(0, 11, 0, _v.chest)
			"shrine":
				for x in range(-3, 4):
					for z in range(-3, 4):
						add.call(x, -1, z, -1)
						for y in range(0, 4):
							add.call(x, y, z, _v.air)
						if absi(x) == 3 or absi(z) == 3:
							add.call(x, 4, z, -1, 0.85)
				for c in [Vector2i(-3, -3), Vector2i(3, -3), Vector2i(-3, 3), Vector2i(3, 3)]:
					for y in range(0, 4):
						add.call(c.x, y, c.y, -1)
				add.call(0, 0, 0, _v.waystone)
			"dungeon":
				for x in range(-4, 5):
					for z in range(-4, 5):
						for y in range(-1, 6):
							var shell := absi(x) == 4 or absi(z) == 4 or y == -1 or y == 5
							add.call(x, y, z, -2 if shell else _v.air)
				add.call(0, 0, 0, _v.monster_cage)
				add.call(3, 0, -3, _v.chest)
				add.call(-3, 0, 3, _v.chest)
			"mineshaft":
				# A hub room and four tunnels (3 wide, 3 high) with track down the middle, timber every 4 blocks.
				for x in range(-2, 3):
					for z in range(-2, 3):
						for y in range(0, 4):
							add.call(x, y, z, _v.air)
						add.call(x, -1, z, _v.oak_planks, 0.8)
				for arm in [Vector2i(1, 0), Vector2i(-1, 0), Vector2i(0, 1), Vector2i(0, -1)]:
					var side := Vector2i(arm.y, arm.x)  # across the tunnel
					for i in range(3, SHAFT_LEN + 1):
						for w in range(-1, 2):
							var c: Vector2i = arm * i + side * w
							for y in range(0, 3):
								add.call(c.x, y, c.y, _v.air)
							add.call(c.x, -1, c.y, _v.oak_planks, 0.55)
						var mid: Vector2i = arm * i
						add.call(mid.x, -1, mid.y, _v.oak_planks)  # track bed
						add.call(mid.x, 0, mid.y, _v.rail_ew if arm.x != 0 else _v.rail_ns, 0.85)
						if i % 4 == 0 and i < SHAFT_LEN:
							for w in [-1, 1]:
								var pc: Vector2i = arm * i + side * w
								add.call(pc.x, 0, pc.y, _v.oak_fence)
								add.call(pc.x, 1, pc.y, _v.oak_fence)
							for w in range(-1, 2):
								var bc: Vector2i = arm * i + side * w
								add.call(bc.x, 2, bc.y, _v.oak_log)
							if i % 8 == 0:
								var tc: Vector2i = arm * (i + 1) + side * -1
								add.call(tc.x, 0, tc.y, _v.torch, 0.7)
				add.call(SHAFT_LEN - 1, 0, 1, _v.chest)
				add.call(-1, 0, -SHAFT_LEN + 1, _v.chest)
			"witch_hut":
				# M134: a 5x5 plank hut on a plank deck (origin = the floor's middle), log corners, a mossy roof, a doorway
				# on the +Z side onto the deck, a window each side; a cauldron, a chest, mushrooms.
				for x in range(-3, 4):
					for z in range(-3, 4):
						add.call(x, 0, z, _v.oak_planks)  # deck and floor
						for y in range(1, 5):
							add.call(x, y, z, _v.air)
				for x in range(-2, 3):
					for z in range(-2, 3):
						var edge := absi(x) == 2 or absi(z) == 2
						var corner := absi(x) == 2 and absi(z) == 2
						for y in range(1, 4):
							if corner:
								add.call(x, y, z, _v.oak_log)
							elif edge:
								add.call(x, y, z, _v.oak_planks)
						add.call(x, 4, z, -2 if edge else _v.oak_planks)
				add.call(0, 1, 2, _v.air)  # the doorway
				add.call(0, 2, 2, _v.air)
				add.call(2, 2, 0, _v.air)  # windows
				add.call(-2, 2, 0, _v.air)
				add.call(0, 2, -2, _v.air)
				add.call(1, 1, -1, _v.cauldron)
				add.call(-1, 1, -1, _v.chest)
				add.call(1, 1, 1, _v.red_mushroom, 0.7)
				add.call(-1, 1, 1, _v.brown_mushroom, 0.7)
		return t


# ------------------------------------------------------------------ fixture: hamlets.gd (generation part)
class Hamlets:
	## M106 hamlets: small farming villages, worked out from the seed like the other structures (Structures picks
	## one for a region with no other structure, only in worlds made since; see World.FEATURES "hamlets").
	## A lane (footpath) runs through a well in the middle; lots of 14 x 9 blocks sit either side of it at 8 and 22
	## blocks along, each holding a cottage (its door to the lane) or the crop field. Every cottage stands on its own
	## level pad (filled under, cleared above), so nothing floats or is buried, and every chunk works out the same
	## blocks for itself (deterministic, chunk-edge safe). Lane coordinates: u along the lane, v across it.
	## Residents (HamletFolk, one per cottage) trade by role; their stock is picked by world, hamlet, role and day.

	const MARGIN := 32       ## from the region edge to the well: the whole hamlet (and its tree-free ring) stays inside
	const CHANCE := 0.5      ## of a structure-free region (in a fitting biome, on fitting ground) getting a hamlet
	const LOT_U := [8, 22]   ## lot centres along the lane (both sides, both directions)
	const RADIUS := 30       ## farthest block from the well along the lane
	const HOUSE_ROLES := ["grower", "smith", "weaver", "wayfinder", "cook"]  ## who the generator puts in cottages (never change)
	## M145: every trade, the cottage ones first (a trade key's y is the index + 1, so never reorder). The later ones
	## are taken up only at a workstation (HamletLife.WORKSTATIONS).
	const ROLES := ["grower", "smith", "weaver", "wayfinder", "cook", "mason", "herbalist", "scribe", "tanner", "fisher"]
	const ROLE_NAMES := {"grower": "Grower", "smith": "Smith", "weaver": "Weaver", "wayfinder": "Wayfinder",
		"cook": "Cook", "mason": "Mason", "herbalist": "Herbalist", "scribe": "Scribe", "tanner": "Tanner",
		"fisher": "Fisher", "": "Dweller"}
	## What each role sells, and the coin price. A day's stock is STOCK_SIZE of them.
	const STOCK := {
		"grower": {"wheat_seeds": 1, "carrot_seeds": 1, "potato_seeds": 1, "pumpkin_seeds": 2, "oak_sapling": 2,
			"apple": 1, "bread": 2, "egg": 1, "bone_meal": 1, "hay_bale": 4, "honey": 3},
		"smith": {"iron_ingot": 3, "iron_pickaxe": 10, "iron_axe": 9, "iron_shovel": 5, "iron_hoe": 5, "shears": 4,
			"bucket": 4, "lantern": 3, "iron_bars": 2, "rail": 1, "shield": 6, "iron_helmet": 12, "anvil": 24},
		"weaver": {"wool": 1, "string": 1, "white_carpet": 1, "red_dye": 1, "blue_dye": 1, "yellow_dye": 1,
			"green_dye": 1, "bed": 5, "leather": 2, "leather_helmet": 5, "leather_chestplate": 8, "leather_boots": 4,
			"name_tag": 4},
		"wayfinder": {"paper": 1, "book": 3, "compass": 6, "explorer_compass": 10, "survey_map": 10, "old_map": 12,
			"spyglass": 7, "waystone": 14, "lead": 3},
		"cook": {"bread": 2, "cookie": 1, "cake": 6, "fruit_pie": 4, "pumpkin_pie": 4, "vegetable_soup": 3,
			"beef_stew": 4, "cooked_fish": 2, "cheese": 3, "pancakes": 3},
		# M145: trades taken up at a workstation
		"mason": {"stone_bricks": 1, "bricks": 1, "polished_stone": 1, "chiseled_stone_bricks": 2, "mossy_stone_bricks": 2,
			"clay_ball": 1, "white_glazed_tile": 2, "blue_glazed_tile": 2},
		"herbalist": {"honey_base": 2, "ginger": 1, "garlic": 1, "chili_pepper": 1, "swift_tonic": 6, "mending_tonic": 7,
			"pearl_dust": 4},
		"scribe": {"paper": 1, "book": 3, "blank_scroll": 2, "black_dye": 1, "writable_book": 4, "bookshelf": 6},
		"tanner": {"leather": 2, "jerky": 2, "dried_fish": 2, "leather_boots": 4, "leather_helmet": 5,
			"leather_leggings": 7, "saddle": 9},
		"fisher": {"raw_fish": 1, "cooked_fish": 2, "raw_salmon": 2, "cooked_salmon": 3, "fishing_rod": 4,
			"fish_trap": 5, "river_pearl": 9},
	}
	## M145: better goods and their prices, sold only by folk of TIER's trade level or above (HamletLife.offers).
	const BETTER := {"iron_chestplate": 18, "iron_leggings": 15, "iron_boots": 9, "diamond": 20, "diamond_pickaxe": 40,
			"diamond_sword": 36, "survey_map": 9, "explorer_compass": 9, "rune_scroll": 24, "strong_tonic": 9,
			"night_eye_tonic": 8, "mending_tonic_strong": 14, "maple_syrup": 3, "syrup_pancakes": 4,
			"cooked_catfish": 3, "cooked_sunfish": 3, "red_wool": 1, "white_bed": 4, "saddle": 8}
	## M145: which trade sells each better good, and from which trade level (HamletLife.LEVELS).
	const TIER := {
		"grower": {"maple_syrup": 3}, "smith": {"iron_boots": 2, "iron_leggings": 3, "iron_chestplate": 3, "diamond": 4,
			"diamond_sword": 5, "diamond_pickaxe": 5}, "weaver": {"red_wool": 2, "white_bed": 3, "saddle": 4},
		"wayfinder": {"survey_map": 2, "explorer_compass": 3}, "cook": {"syrup_pancakes": 2},
		"mason": {}, "herbalist": {"night_eye_tonic": 2, "strong_tonic": 3, "mending_tonic_strong": 5},
		"scribe": {"rune_scroll": 3}, "tanner": {}, "fisher": {"cooked_catfish": 2, "cooked_sunfish": 3},
	}
	const STOCK_SIZE := 5
	## Building wood by biome: planks, log, stairs, slab, door, fence.
	const STYLES := {
		"oak": ["oak_planks", "oak_log", "oak_stairs", "oak_slab", "oak_door", "oak_fence"],
		"acacia": ["acacia_planks", "acacia_log", "acacia_stairs", "acacia_slab", "acacia_door", "acacia_fence"],
		"pine": ["pine_planks", "pine_log", "pine_stairs", "pine_slab", "pine_door", "pine_fence"],
		"maple": ["maple_planks", "birch_log", "maple_stairs", "maple_slab", "maple_door", "maple_fence"],
	}
	const DECOR := {"grower": "hay_bale", "smith": "furnace", "weaver": "red_wool", "wayfinder": "bookshelf",
		"cook": "barrel"}
	const BEDS := {"grower": "green_bed", "smith": "grey_bed", "weaver": "purple_bed", "wayfinder": "blue_bed",
		"cook": "bed"}
	const NO_LOT_BIOMES := [WorldGen.Biome.OCEAN, WorldGen.Biome.BEACH, WorldGen.Biome.SWAMP, WorldGen.Biome.DESERT,
		WorldGen.Biome.MOUNTAINS, WorldGen.Biome.JUNGLE, WorldGen.Biome.MANGROVE_MIRE, WorldGen.Biome.REDROCK_MESA,
		WorldGen.Biome.FUNGAL_ISLE, WorldGen.Biome.FROST_SPIRES, WorldGen.Biome.SHADE_WOOD,  # M141 new biomes too
		WorldGen.Biome.RIVER, WorldGen.Biome.DEEP_OCEAN, WorldGen.Biome.STONY_SHORE, WorldGen.Biome.WINDSWEPT_HILLS,
		WorldGen.Biome.SPARSE_JUNGLE]  # M156, M157, M159
	const NONE := -99999
	## M108: arrival greetings (local) and thanks after a raid is driven off.
	const GREET_COOLDOWN := 180.0  ## seconds before walking into the same hamlet greets again
	const GREET_TIME := 3.2        ## seconds the title stays up (fading in and out)
	const PLURAL := {"grower": "growers", "smith": "smiths", "weaver": "weavers", "wayfinder": "wayfinders",
		"cook": "cooks", "mason": "masons", "herbalist": "herbalists", "scribe": "scribes", "tanner": "tanners",
		"fisher": "fishers"}
	const THANKS_DAYS := 3         ## days the folk's goods cost less after their hamlet is defended

	static var Registry: Reg  ## fixture: set by WorldGen._init
	var gen: WorldGen
	var _v := {}          ## block id -> voxel (state 0)
	var _style := {}      ## style -> {planks, log, stairs, slab, door, fence: voxel}
	var _crop_states := {}  ## crop block id -> state count
	var _tpl := {}        ## "style|hw|q" -> Array of [dx, dy, dz, voxel]
	var _mutex := Mutex.new()


	func _init(p_gen: WorldGen) -> void:
		gen = p_gen
		for id in ["cobblestone", "dirt", "grass", "farmland", "footpath", "glass_pane", "chest", "wall_torch", "lantern",
				"oak_fence", "cobblestone_slab", "hay_bale", "furnace", "red_wool", "bookshelf", "barrel", "wheat_crop",
				"carrot_crop", "potato_crop", "beet_crop", "buckwheat_crop", "cabbage_crop", "bed", "green_bed",
				"grey_bed", "purple_bed", "blue_bed", "town_bell"]:
			_v[id] = Registry.voxel_id(id) if Registry.block_by_id.has(id) else -1
		_v["water"] = gen.WATER
		_v["farmland_wet"] = Registry.voxel_id("farmland", 1)
		_v["barrel_up"] = Registry.voxel_id("barrel", 2) if Registry.block_by_id.has("barrel") else -1
		for c in ["wheat_crop", "carrot_crop", "potato_crop", "beet_crop", "buckwheat_crop", "cabbage_crop"]:
			_crop_states[c] = int(Registry.ids.get("crop_states", {}).get(c, 1))  # fixture: from the table
		for st: String in STYLES:
			var names: Array = STYLES[st]
			_style[st] = {"planks": Registry.voxel_id(names[0]), "log": Registry.voxel_id(names[1]),
				"stairs": Registry.voxel_id(names[2]), "slab": Registry.voxel_id(names[3]),
				"door": Registry.voxel_id(names[4]), "fence": Registry.voxel_id(names[5])}


	static func style_for(biome: int) -> String:
		match biome:
			WorldGen.Biome.GRASSLAND, WorldGen.Biome.MEADOW, WorldGen.Biome.FLOWER_FIELD: return "oak"  # M159 too
			WorldGen.Biome.SAVANNA: return "acacia"
			WorldGen.Biome.CONIFEROUS, WorldGen.Biome.OLD_PINEWOOD, WorldGen.Biome.SNOWY_PINEWOOD: return "pine"
			WorldGen.Biome.MAPLE_FOREST: return "maple"
		return ""


	## Lane coordinates (u along, v across) to world x, z.
	static func lane_xz(cx: int, cz: int, axis: int, u: int, v: int) -> Vector2i:
		return Vector2i(cx + u, cz + v) if axis == 0 else Vector2i(cx + v, cz + u)


	## A local offset turned `q` quarter turns about +Y (as Basis(UP, q * PI / 2) turns it; FACING4 order).
	static func rot(dx: int, dz: int, q: int) -> Vector2i:
		var r := Vector2i(dx, dz)
		for i in posmod(q, 4):
			r = Vector2i(r.y, -r.x)
		return r


	## A FACING4 index turned `q` quarter turns.
	static func rot_face(i: int, q: int) -> int:
		return posmod(i - q, 4)


	# ------------------------------------------------------------------ placement
	## The hamlet for region (rx, rz) (one with no other structure), or {}.
	func pick(rx: int, rz: int) -> Dictionary:
		var sd := gen.seed_value
		if WorldGen.hashf(rx, 506, rz, sd) > CHANCE:
			return {}
		var h := WorldGen.hash3(rx, 507, rz, sd)
		var span := Structures.REGION - 2 * MARGIN
		var cx := rx * Structures.REGION + MARGIN + h % span
		var cz := rz * Structures.REGION + MARGIN + (h >> 8) % span
		var w := gen.height_at(cx, cz)
		if w <= WorldGen.SEA_LEVEL + 1 or w >= 70:
			return {}
		var style := style_for(gen.biome_at(cx, cz, w))
		if style == "":
			return {}
		var axis := (h >> 16) & 1
		var rng := RandomNumberGenerator.new()
		rng.seed = WorldGen.hash3(rx, 508, rz, sd)
		var lots := []
		for ring: int in LOT_U:
			var rl := [[-ring, -1], [-ring, 1], [ring, -1], [ring, 1]]
			for i in range(3, 0, -1):
				var j := rng.randi_range(0, i)
				var t = rl[i]
				rl[i] = rl[j]
				rl[j] = t
			lots.append_array(rl)
		var want := 3 + rng.randi_range(0, 3)
		var houses := []
		var field := {}
		var used_u := 0
		var lo := w
		var hi := w
		var role_at := rng.randi_range(0, HOUSE_ROLES.size() - 1)
		for lot: Array in lots:
			if houses.size() >= want and not field.is_empty():
				break
			var lu: int = lot[0]
			var s: int = lot[1]
			var make_field := field.is_empty() and houses.size() >= 1
			if not make_field and houses.size() >= want:
				continue
			var f := _lot_level(cx, cz, axis, lu, s, 6 if make_field else 2)
			if f == NONE:
				continue
			lo = mini(lo, f)
			hi = maxi(hi, f)
			used_u = maxi(used_u, absi(lu))
			if make_field:
				var cold := style == "pine"
				var crops: Array = ["buckwheat_crop", "cabbage_crop", "potato_crop"] if cold \
					else ["wheat_crop", "carrot_crop", "potato_crop", "beet_crop"]
				crops = crops.filter(func(c): return int(_v.get(c, -1)) >= 0)
				var a: String = crops[rng.randi_range(0, crops.size() - 1)]
				var b: String = crops[rng.randi_range(0, crops.size() - 1)]
				field = {"lu": lu, "s": s, "f": f, "crops": [a, b]}
				continue
			var role: String = HOUSE_ROLES[(role_at + houses.size()) % HOUSE_ROLES.size()]
			houses.append(_house(cx, cz, axis, lu, s, f, 3 + (rng.randi_range(0, 2) >> 1), role))
		if houses.size() < 3:
			return {}
		var umax := used_u + 5
		var chests := []
		var spots := []
		for hs: Dictionary in houses:
			chests.append(hs.chest)
			spots.append(hs.door_out)
		for c in [Vector2i(-2, -2), Vector2i(2, 2), Vector2i(-2, 2), Vector2i(2, -2)]:
			var p := lane_xz(cx, cz, axis, c.x, c.y)
			spots.append(Vector3i(p.x, w + 1, p.y))
		for u in [-umax + 2, -(umax >> 1), umax >> 1, umax - 2]:
			var p := lane_xz(cx, cz, axis, u, 0)
			spots.append(Vector3i(p.x, gen.height_at(p.x, p.y) + 1, p.y))
		var a := lane_xz(cx, cz, axis, -umax - 1, -10)
		var b := lane_xz(cx, cz, axis, umax + 1, 10)
		var nh := WorldGen.hash3(rx, 509, rz, sd)
		var bp := lane_xz(cx, cz, axis, 0, 3 if (h >> 17) & 1 == 1 else -3)  # M108: the town bell beside the well
		return {"kind": "hamlet", "x": cx, "y": w + 1, "z": cz, "pos": Vector3i(cx, w + 1, cz),
			"key": "%d,%d" % [rx, rz], "name": "",  # fixture: the name (from Exploration) is left out
			"style": style, "axis": axis, "umax": umax, "houses": houses, "field": field, "chests": chests,
			"spots": spots, "bell": Vector3i(bp.x, w + 1, bp.y), "ylo": lo - 12, "yhi": hi + 12,
			"box": [mini(a.x, b.x), mini(a.y, b.y), maxi(a.x, b.x), maxi(a.y, b.y)]}


	## The level of a lot's pad (the ground at row v = s * k), or NONE when the lot is too steep, wet or wild.
	func _lot_level(cx: int, cz: int, axis: int, lu: int, s: int, k: int) -> int:
		var m := lane_xz(cx, cz, axis, lu, s * k)
		var f := gen.height_at(m.x, m.y)
		for du in [-5, 0, 5]:
			for kv in [2, 6, 10]:
				var p := lane_xz(cx, cz, axis, lu + du, s * kv)
				var hp := gen.height_at(p.x, p.y)
				if absi(hp - f) > 3 or hp <= WorldGen.SEA_LEVEL + 1 or hp >= 70:
					return NONE
				if gen.biome_at(p.x, p.y, hp) in NO_LOT_BIOMES:
					return NONE
		return f


	func _house(cx: int, cz: int, axis: int, lu: int, s: int, f: int, hw: int, role: String) -> Dictionary:
		var q := axis + (2 if s > 0 else 0)  # the door (local +z) faces the lane
		var c := lane_xz(cx, cz, axis, lu, s * 6)
		return {"c": c, "f": f, "q": q, "hw": hw, "role": role,
			"door": _at(c, f, Vector3i(0, 1, 3), q), "door_out": _at(c, f, Vector3i(0, 1, 4), q),
			"home": _at(c, f, Vector3i(0, 1, 0), q), "chest": _at(c, f, Vector3i(hw - 1, 1, -2), q),
			"bed": _at(c, f, Vector3i(-hw + 1, 1, -2), q)}


	static func _at(c: Vector2i, f: int, l: Vector3i, q: int) -> Vector3i:
		var r := rot(l.x, l.z, q)
		return Vector3i(c.x + r.x, f + l.y, c.y + r.y)


	## True when (x, z) is in or within a few blocks of a hamlet (trees are not grown there).
	static func covers(s: Dictionary, x: int, z: int, pad := 5) -> bool:
		var b: Array = s.box
		return x >= int(b[0]) - pad and x <= int(b[2]) + pad and z >= int(b[1]) - pad and z <= int(b[3]) + pad


	# ------------------------------------------------------------------ stamping
	func stamp(out: VoxelBuffer, origin: Vector3i, s: Dictionary) -> void:
		var size := out.get_size()
		if s.yhi + 4 < origin.y or s.ylo >= origin.y + size.y:
			return
		var cx: int = s.x
		var cz: int = s.z
		var axis: int = s.axis
		var umax: int = s.umax
		var w: int = s.y - 1
		var path: int = _v.footpath if int(_v.footpath) >= 0 else gen.GRAVEL
		# The lane, at the ground's own height (only the plants above it go).
		for u in range(-umax, umax + 1):
			for v in range(-1, 2):
				if absi(u) <= 2:
					continue
				var p := lane_xz(cx, cz, axis, u, v)
				if _outside(out, origin, p):
					continue
				var g := gen.height_at(p.x, p.y)
				_col(out, origin, p.x, p.y, g, path, -1, g + 3)
		# The square round the well, level with it.
		for u in range(-2, 3):
			for v in range(-2, 3):
				if absi(u) <= 1 and absi(v) <= 1:
					continue
				var p := lane_xz(cx, cz, axis, u, v)
				if not _outside(out, origin, p):
					_col(out, origin, p.x, p.y, w, path, gen.DIRT, w + 4)
		if not s.field.is_empty():
			_stamp_field(out, origin, s)
		for hs: Dictionary in s.houses:
			_stamp_house(out, origin, s, hs, path)
		_stamp_well(out, origin, s)
		_stamp_bell(out, origin, s, path)
		# Lamp posts at the lane ends (and between the lots on a long lane).
		var lamps := [[-umax - 1, 0], [umax + 1, 0]]
		if umax > 20:
			lamps.append_array([[-15, 2], [15, -2]])
		var fence: int = _style[s.style].fence
		for l: Array in lamps:
			var p := lane_xz(cx, cz, axis, l[0], l[1])
			if _outside(out, origin, p):
				continue
			var g := gen.height_at(p.x, p.y)
			_col(out, origin, p.x, p.y, g, -1, -1, g + 4)
			_put(out, origin, Vector3i(p.x, g + 1, p.y), fence)
			_put(out, origin, Vector3i(p.x, g + 2, p.y), fence)
			_put(out, origin, Vector3i(p.x, g + 3, p.y), _v.lantern)


	func _stamp_field(out: VoxelBuffer, origin: Vector3i, s: Dictionary) -> void:
		var fd: Dictionary = s.field
		var lu: int = fd.lu
		var sv: int = fd.s
		var f: int = fd.f
		var sd := gen.seed_value
		for du in range(-5, 6):
			for k in range(2, 11):
				var p := lane_xz(s.x, s.z, s.axis, lu + du, sv * k)
				if _outside(out, origin, p):
					continue
				if absi(du) == 5 or k == 2 or k == 10:
					_col(out, origin, p.x, p.y, f, _v.grass, gen.DIRT, f + 5)
					if k == 10 and du >= 4:
						_put(out, origin, Vector3i(p.x, f + 1, p.y), _v.hay_bale)
				elif k == 6:
					_col(out, origin, p.x, p.y, f, _v.water, gen.DIRT, f + 5)
				else:
					_col(out, origin, p.x, p.y, f, _v.farmland_wet, gen.DIRT, f + 5)
					var crop: String = fd.crops[0] if k < 6 else fd.crops[1]
					var n: int = _crop_states.get(crop, 1)
					_put(out, origin, Vector3i(p.x, f + 1, p.y), int(_v[crop]) + WorldGen.hash3(p.x, f, p.y, sd + 31) % n)


	func _stamp_house(out: VoxelBuffer, origin: Vector3i, s: Dictionary, hs: Dictionary, path: int) -> void:
		var size := out.get_size()
		var c: Vector2i = hs.c
		var f: int = hs.f
		var q: int = hs.q
		var hw: int = hs.hw
		if c.x + 7 < origin.x or c.x - 7 >= origin.x + size.x or c.y + 7 < origin.z or c.y - 7 >= origin.z + size.z:
			return
		if f + 10 < origin.y or f - 8 >= origin.y + size.y:
			return
		var st: Dictionary = _style[s.style]
		# The pad: floor inside, a stone footing under the walls, grass round about, the path to the door.
		for dz in range(-4, 5):
			for dx in range(-hw - 1, hw + 2):
				var r := rot(dx, dz, q)
				var p := Vector2i(c.x + r.x, c.y + r.y)
				if _outside(out, origin, p):
					continue
				var inside := absi(dx) <= hw and absi(dz) <= 3
				var perim := inside and (absi(dx) == hw or absi(dz) == 3)
				var top: int = _v.grass
				if inside:
					top = _v.cobblestone if perim else st.planks
				elif dz == 4 and absi(dx) <= 1:
					top = path
				_col(out, origin, p.x, p.y, f, top, _v.cobblestone if perim else gen.DIRT, f + 10)
		for e: Array in _template(s.style, hw, q):
			_put(out, origin, Vector3i(c.x + e[0], f + e[1], c.y + e[2]), e[3])
		var role: String = hs.role
		_put(out, origin, hs.bed, int(_v.get(BEDS[role], _v.bed)) + rot_face(2, q))
		var dv: int = _v.get(DECOR[role], -1)
		if dv >= 0:
			var dp := _at(c, f, Vector3i(hw - 1, 1, 0), q)
			if DECOR[role] == "furnace":
				dv += rot_face(1, q)
			elif DECOR[role] == "barrel":
				dv = _v.barrel_up
			_put(out, origin, dp, dv)


	func _stamp_well(out: VoxelBuffer, origin: Vector3i, s: Dictionary) -> void:
		var w: int = s.y - 1
		var fence: int = _style[s.style].fence
		var slab: int = _style[s.style].slab
		for u in range(-1, 2):
			for v in range(-1, 2):
				var p := lane_xz(s.x, s.z, s.axis, u, v)
				if _outside(out, origin, p):
					continue
				if u == 0 and v == 0:
					_put(out, origin, Vector3i(p.x, w - 3, p.y), _v.cobblestone)
					for y in range(w - 2, w + 1):
						_put(out, origin, Vector3i(p.x, y, p.y), _v.water)
					for y in range(w + 1, w + 4):
						_put(out, origin, Vector3i(p.x, y, p.y), Registry.AIR)
					_put(out, origin, Vector3i(p.x, w + 5, p.y), _v.lantern)
				else:
					for y in range(w - 3, w + 2):
						_put(out, origin, Vector3i(p.x, y, p.y), _v.cobblestone)
					var corner := absi(u) == 1 and absi(v) == 1
					for y in range(w + 2, w + 4):
						_put(out, origin, Vector3i(p.x, y, p.y), fence if corner else Registry.AIR)
				_put(out, origin, Vector3i(p.x, w + 4, p.y), slab)


	## M108: the town bell on a little paved spot beside the well square (its own column, so chunk-edge safe).
	func _stamp_bell(out: VoxelBuffer, origin: Vector3i, s: Dictionary, path: int) -> void:
		var bp: Vector3i = s.bell
		var p := Vector2i(bp.x, bp.z)
		if int(_v.town_bell) < 0 or _outside(out, origin, p):
			return
		_col(out, origin, p.x, p.y, bp.y - 1, path, gen.DIRT, bp.y + 3)
		_put(out, origin, bp, _v.town_bell)


	## A cottage's walls, windows, door, roof and fittings (not the floor), turned to face q. Cached.
	func _template(style: String, hw: int, q: int) -> Array:
		var key := "%s|%d|%d" % [style, hw, q]
		_mutex.lock()
		var hit = _tpl.get(key)
		_mutex.unlock()
		if hit != null:
			return hit
		var st: Dictionary = _style[style]
		var t := []
		var put := func(x: int, y: int, z: int, v: int) -> void:
			var r := rot(x, z, q)
			t.append([r.x, y, r.y, v])
		for y in range(1, 4):
			for dz in range(-3, 4):
				for dx in range(-hw, hw + 1):
					if absi(dx) != hw and absi(dz) != 3:
						continue
					put.call(dx, y, dz, st.log if absi(dx) == hw and absi(dz) == 3 else st.planks)
		var pane: int = _v.glass_pane
		var along_x := 10 if q % 2 == 0 else 5   # a pane's arms run along its wall (mask: -Z 1, +X 2, +Z 4, -X 8)
		var along_z := 5 if q % 2 == 0 else 10
		if pane >= 0:
			for dx in [-2, 2]:
				put.call(dx, 2, 3, pane + along_x)
				put.call(dx, 2, -3, pane + along_x)
			put.call(-hw, 2, 0, pane + along_z)
			put.call(hw, 2, 0, pane + along_z)
		put.call(0, 1, 3, st.door + rot_face(0, q))
		put.call(0, 2, 3, st.door + (rot_face(0, q) | 8))
		for dx in range(-hw, hw + 1):  # wall plates under the eaves
			put.call(dx, 4, 3, st.planks)
			put.call(dx, 4, -3, st.planks)
		for k in 4:  # gable ends
			for dz in range(-(3 - k), 4 - k):
				put.call(-hw, 4 + k, dz, st.planks)
				put.call(hw, 4 + k, dz, st.planks)
		for dx in range(-hw - 1, hw + 2):  # roof: stairs rising from both eaves to a slab ridge
			for k in 4:
				put.call(dx, 4 + k, -(4 - k), st.stairs + rot_face(2, q))
				put.call(dx, 4 + k, 4 - k, st.stairs + rot_face(0, q))
			put.call(dx, 8, 0, st.slab)
		if int(_v.chest) >= 0:
			put.call(hw - 1, 1, -2, _v.chest + rot_face(0, q))
		put.call(0, 3, -2, _v.wall_torch + rot_face(0, q))  # inside, on the back wall
		put.call(1, 2, 4, _v.wall_torch + rot_face(0, q))   # outside, beside the door
		_mutex.lock()
		_tpl[key] = t
		_mutex.unlock()
		return t


	static func _outside(out: VoxelBuffer, origin: Vector3i, p: Vector2i) -> bool:
		var size := out.get_size()
		return p.x < origin.x or p.y < origin.z or p.x >= origin.x + size.x or p.y >= origin.z + size.z


	func _put(out: VoxelBuffer, origin: Vector3i, w: Vector3i, v: int) -> void:
		if v < 0:
			return
		var l := w - origin
		var size := out.get_size()
		if l.x < 0 or l.y < 0 or l.z < 0 or l.x >= size.x or l.y >= size.y or l.z >= size.z:
			return
		if out.get_voxel(l.x, l.y, l.z) == gen.BEDROCK:
			return
		out.set_voxel(v, l.x, l.y, l.z)


	## One column: `top_v` at `top` (none if < 0), `fill_v` from the ground up to it (none if < 0), air above up to
	## `clear_to`.
	func _col(out: VoxelBuffer, origin: Vector3i, x: int, z: int, top: int, top_v: int, fill_v: int, clear_to: int) -> void:
		var size := out.get_size()
		var lx := x - origin.x
		var lz := z - origin.z
		var y0 := origin.y
		var y1 := origin.y + size.y
		if fill_v >= 0:
			var ground := gen.height_at(x, z)
			for y in range(maxi(ground + 1, y0), mini(top, y1)):
				out.set_voxel(fill_v, lx, y - y0, lz)
		if top_v >= 0 and top >= y0 and top < y1:
			out.set_voxel(top_v, lx, top - y0, lz)
		for y in range(maxi(top + 1, y0), mini(clear_to + 1, y1)):
			out.set_voxel(Registry.AIR, lx, y - y0, lz)


# ------------------------------------------------------------------ fixture: stubs for the generators of #26
class SiteGen:
	## Fixture stub for `site_gen.gd` (explorer sites, sifting; ported in #26): no kinds, never places anything.
	const KINDS := []
	const RADIUS := {}
	func _init(_s) -> void:
		pass
	func pick(_rx: int, _rz: int) -> Dictionary:
		return {}
	func handles(_kind: String) -> bool:
		return false
	func blocks_tree(_s: Dictionary, _x: int, _z: int) -> bool:
		return false
	func stamp(_out: VoxelBuffer, _origin: Vector3i, _s: Dictionary) -> void:
		pass
	func ruin_sifting(_out: VoxelBuffer, _origin: Vector3i, _s: Dictionary) -> void:
		pass
	func hamlet_sifting(_out: VoxelBuffer, _origin: Vector3i, _s: Dictionary) -> void:
		pass


class DeepGen:
	## Fixture stub for `deep_gen.gd` (Hushed Halls, Tidewatch Temples, burrow mites; ported in #26): all off.
	const DEEP_KINDS := []
	const D_RADIUS := {}
	var hush := false
	var tidewatch := false
	var mites := false
	func _init(_s) -> void:
		pass
	func handles(_kind: String) -> bool:
		return false
	func pick_deep(_rx: int, _rz: int) -> Dictionary:
		return {}
	func stamp(_out: VoxelBuffer, _origin: Vector3i, _s: Dictionary) -> void:
		pass
	func infest(_out: VoxelBuffer, _origin: Vector3i, _s: Dictionary) -> void:
		pass


class ManorGen:
	## Fixture stub for `manor_gen.gd` (Old Manors; ported in #26): off.
	const MANOR_KINDS := []
	const M_RADIUS := {}
	var on := false
	func _init(_s) -> void:
		pass
	func handles(_kind: String) -> bool:
		return false
	func pick_manor(_rx: int, _rz: int) -> Dictionary:
		return {}
	func blocks_tree(_s: Dictionary, _x: int, _z: int) -> bool:
		return false
	func stamp(_out: VoxelBuffer, _origin: Vector3i, _s: Dictionary) -> void:
		pass
