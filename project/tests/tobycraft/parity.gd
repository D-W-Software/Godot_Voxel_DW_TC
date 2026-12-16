extends SceneTree
## Parity harness for VoxelGeneratorTobyCraft (fork addition, see FORK.md): generates fixed blocks with the native
## generator and with the GDScript reference (worldgen_reference.gd, a test fixture) and compares every voxel, then
## compares height_at / biome_at on more columns. Exits with 1 if anything differs.
##   godot --headless --path project -s res://tests/tobycraft/parity.gd

const Reference = preload("res://tests/tobycraft/worldgen_reference.gd")

const SEEDS := [12345, -987654321, 20261215]
## Block origins: a 4 x 4 grid of columns 848 voxels apart, each at 4 heights: bedrock (-64), sea floor (-16), sea
## level (0) and the block holding the ground at the column's middle (16 if that is one of the others).
const GRID_X0 := -1600
const GRID_STEP := 848
const BLOCK_YS := [-64, -16, 0, "surface"]
const COLUMN_SAMPLES := 4096

## Every feature flag the native generator reads ("glow_pods" is `seabed_gen.pods` in the reference).
const FLAGS := ["new_biomes", "more_biomes", "rivers", "deep_ocean", "swamp_clay", "cave_biomes", "ravines",
	"stone_palette", "aquifers", "more_flowers", "cold_fruit", "seabed", "hush", "pale_hollows", "reedwood", "tall_flora"]
## Extra blocks per seed through the middle of a ravine (ravines are too rare for the grid to be sure to meet one),
## and likewise through Chime Geodes, round Pale Hollow trees and on the first tree of each kind in TREE_KINDS.
const RAVINE_BLOCKS := 8
const GEODE_BLOCKS := 8
const PALE_BLOCKS := 8
const TREE_KINDS := ["mangrove", "ice_spike", "acacia", "red_cap", "brown_cap", "poplar", "blossom", "jungle"]
## Blocks the generator places, given stand-in voxel ids from 100 up in this order (the game passes its Registry's).
const NAMED := ["tall_grass", "fern", "dead_bush", "cactus", "reeds", "reedwood_cane",
	"dandelion", "poppy", "cornflower", "daisy", "tulip", "lavender", "brown_mushroom", "red_mushroom",
	"marsh_orchid", "globe_thistle", "starlet", "bellflower", "rose_tulip", "duskbloom",
	"oak_log", "birch_log", "pine_log", "jungle_log", "acacia_log", "maple_log", "poplar_log", "blossom_log",
	"mangrove_log", "dusk_log", "ember_log", "gloom_log",
	"oak_leaves", "birch_leaves", "pine_leaves", "jungle_leaves", "acacia_leaves", "maple_leaves", "poplar_leaves",
	"blossom_leaves", "mangrove_leaves", "dusk_leaves", "ember_leaves", "gloom_leaves",
	"garden_temperate", "garden_warm", "garden_arid", "garden_cold", "garden_wet",
	"mangrove_roots", "packed_ice", "blue_ice", "blossom_petals", "leaf_litter", "mushroom_stem",
	"brown_mushroom_cap", "red_mushroom_cap", "ember_turf", "gloom_turf",
	"moss_block", "moss_carpet", "glow_vine", "glow_vine_berries", "spire_stone", "spire", "hanging_spire",
	"sulfur_rock", "cinnabar", "sulfur_spike", "geode_crust", "geode_rind", "chime_crystal", "budding_chime",
	"chime_bud", "chime_cluster",
	"hushmoss", "listener", "wailer", "hush_heart", "pale_moss", "stillwood_heart",
	"kelpweed", "seagrass", "glow_pod", "dead_reef_coral", "rose_reef_coral", "amber_reef_coral",
	"violet_reef_coral", "rose_coral_fan", "amber_coral_fan", "violet_coral_fan",
	"violet_plume", "briar_rose", "cloudbloom", "sunturner"]
## The game's berry and fruit crops at the fixture's commit (data/crops.json): [id, climate, wood or "" for a berry].
const CROPS := [["blackberry", "temperate", ""], ["blueberry", "cold", ""], ["raspberry", "temperate", ""],
	["elderberry", "temperate", ""], ["huckleberry", "cold", ""], ["juniper_berry", "cold", ""],
	["mulberry", "warm", ""], ["gooseberry", "cold", ""], ["cloudberry", "cold", ""], ["lingonberry", "cold", ""],
	["cranberry", "wet", ""],
	["apple", "temperate", "oak"], ["cherry", "temperate", "oak"], ["pear", "temperate", "oak"],
	["plum", "temperate", "oak"], ["peach", "temperate", "oak"], ["apricot", "temperate", "oak"],
	["quince", "temperate", "oak"], ["persimmon", "temperate", "oak"], ["pawpaw", "temperate", "oak"],
	["walnut", "temperate", "oak"], ["chestnut", "temperate", "oak"], ["hazelnut", "temperate", "birch"],
	["candlenut", "wet", "oak"], ["banana", "warm", "jungle"], ["coconut", "warm", "jungle"],
	["mango", "warm", "jungle"], ["papaya", "warm", "jungle"], ["lychee", "warm", "jungle"],
	["starfruit", "warm", "jungle"], ["durian", "warm", "jungle"], ["jackfruit", "warm", "jungle"],
	["breadfruit", "warm", "jungle"], ["rambutan", "warm", "jungle"], ["guava", "warm", "jungle"],
	["passionfruit", "warm", "jungle"], ["dragonfruit", "warm", "jungle"], ["avocado", "warm", "jungle"],
	["cacao", "warm", "jungle"], ["cinnamon", "warm", "jungle"], ["nutmeg", "warm", "jungle"],
	["cashew", "warm", "jungle"], ["peppercorn", "warm", "jungle"], ["almond", "arid", "acacia"],
	["date", "arid", "acacia"], ["fig", "arid", "acacia"], ["pomegranate", "arid", "acacia"],
	["olive", "arid", "acacia"], ["pistachio", "arid", "acacia"], ["lemon", "arid", "acacia"],
	["lime", "arid", "acacia"], ["orange", "arid", "acacia"], ["grapefruit", "arid", "acacia"],
	["tamarind", "arid", "acacia"], ["pine_nut", "cold", "pine"], ["sea_buckthorn", "cold", "birch"],
	["maple_sap", "cold", "maple"]]
## Structure blocks (structures.gd, hamlets.gd), given stand-in voxel ids 16 apart from 400 up in this order, so a
## block's states (facing, crop stage, pane arms) stay apart; "rail:1", "farmland:1" and "barrel:2" are the states the
## generators place by name. Blocks already in `ids` (oak_log, birch_log, mushrooms, dirt, grass) keep theirs.
const STRUCT_NAMED := ["stone_bricks", "mossy_stone_bricks", "cracked_stone_bricks", "cobblestone",
	"mossy_cobblestone", "chest", "waystone", "monster_cage", "torch", "cauldron", "rail", "rail:1",
	"farmland", "farmland:1", "footpath", "glass_pane", "wall_torch", "lantern", "cobblestone_slab", "hay_bale",
	"furnace", "red_wool", "bookshelf", "barrel", "barrel:2", "wheat_crop", "carrot_crop", "potato_crop", "beet_crop",
	"buckwheat_crop", "cabbage_crop", "bed", "green_bed", "grey_bed", "purple_bed", "blue_bed", "town_bell",
	"oak_planks", "oak_stairs", "oak_slab", "oak_door", "oak_fence",
	"acacia_planks", "acacia_stairs", "acacia_slab", "acacia_door", "acacia_fence",
	"pine_planks", "pine_stairs", "pine_slab", "pine_door", "pine_fence",
	"maple_planks", "maple_stairs", "maple_slab", "maple_door", "maple_fence",
	# explorer sites, deep halls and manors (site_gen.gd, deep_gen.gd, manor_gen.gd); "flinger:1", "ladder:2" and
	# "oak_trapdoor:4" are the states they place by name ("wailer" is already the wild state, 1, as for the Hush)
	"chiseled_stone_bricks", "cut_sandstone", "stone_pressure_plate", "powder_keg", "flinger", "flinger:1", "lever",
	"ladder", "ladder:2", "oak_trapdoor", "oak_trapdoor:4", "white_carpet", "workbench", "iron_bars", "campfire_cold",
	"lectern", "trial_cage", "vault", "star_gate_frame", "polished_stone", "polished_underrock", "cut_copper",
	"weathered_cut_copper", "verdigris_cut_copper", "yellow_fired_clay", "orange_fired_clay", "blue_fired_clay",
	"sifting_sand", "sifting_gravel", "star_gate_frame_worn", "basalt", "underrock_bricks", "cobbled_underrock",
	"candle", "tidestone", "tidestone_bricks", "dark_tidestone", "tide_lamp", "sop_block", "gold_block",
	"infested_stone_bricks", "infested_mossy_stone_bricks", "infested_cracked_stone_bricks", "dusk_planks", "glass",
	"red_carpet", "jungle_planks", "wool", "green_wool", "brown_wool", "orange_wool", "yellow_wool", "pink_wool",
	"grey_wool", "green_carpet", "brown_carpet", "orange_carpet", "yellow_carpet", "pink_carpet", "grey_carpet"]
## Crop state counts (the game's Registry "state_count"; stand-ins).
const CROP_STATES := {"wheat_crop": 8, "carrot_crop": 4, "potato_crop": 4, "beet_crop": 4, "buckwheat_crop": 4,
	"cabbage_crop": 4}
## Structure families the world turns on by feature (World sets them from the save's "features").
const STRUCT_FLAGS := ["mineshafts", "hamlets", "witch_huts"]
## The others, as [native property, path of the reference's flag under `structures`] (Hushed Halls follow `hush`).
const SITE_FLAGS := [["explorer_sites", "sites"], ["sifting", "sifting"], ["fallen_gates", "site_gen:fallen_gates"],
	["hush", "deep_gen:hush"], ["tidewatch", "deep_gen:tidewatch"], ["burrow_mites", "deep_gen:mites"],
	["old_manors", "manor_gen:on"]]
## One small pack structure template (docs/PACKS.md's example, as the game's Packs.structures passes it on), given to
## both generators in every configuration.
const PACK_STRUCTURES := [{"id": "old_well", "name": "Old Well", "biomes": ["grassland", "meadow"], "chance": 0.3,
	"foundation": "cobblestone",
	"palette": {"C": "cobblestone", "W": "water", "P": "oak_planks", "c": "chest"},
	"loot": {"c": "ruin"},
	"layers": [
		["CCCCC", "CCCCC", "CCWCC", "CCCCC", "CCCCc"],
		["C...C", ".....", "..W..", ".....", "C...C"],
		["P...P", ".....", ".....", ".....", "P...P"],
		["PPPPP", "PPPPP", "PPPPP", "PPPPP", "PPPPP"]]}]
## The kinds of explorer sites, deep halls, manors and pack structures; with the flags on, each gets 2 blocks
## centred on it and on a corner of it for its first SITE_COUNT sites per seed (region scan over -SCAN..SCAN). The
## harness fails if it finds fewer than SITE_COUNT of a kind over all seeds of a world type (a seed may have fewer: Old
## Manors are rare on islands), except the kinds a flat world cannot have (FLAT_NONE) in flat worlds.
const SITE_KINDS := ["sand_temple", "jungle_shrine", "proving_halls", "sunken_keep", "abandoned_camp", "snow_hut",
	"shipwreck", "ocean_ruin", "fallen_gate", "hushed_hall", "tidewatch_temple", "old_manor", "pack:old_well"]
const FLAT_NONE := ["proving_halls", "sunken_keep", "shipwreck", "ocean_ruin", "hushed_hall", "tidewatch_temple",
	"old_manor"]
const SITE_COUNT := 2
const SCAN := 300
## Extra blocks per seed centred on the first STRUCTURE_BLOCKS structures (and the first of each kind, if later) and
## on the first HAMLET_BLOCKS hamlets (region scan over -40..40, z then x): a hamlet gets one on its well, its field,
## each cottage and just outside two corners of the land kept free of trees.
const STRUCTURE_BLOCKS := 8
const HAMLET_BLOCKS := 4
const STRUCT_KINDS := ["ruin", "watchtower", "shrine", "dungeon", "mineshaft", "witch_hut"]
## [world type, feature flags on (with them, flat worlds get flat_structures)]
const CONFIGS := [
	["default", true],
	["default", false],
	["large_biomes", true],
	["tall_peaks", true],
	["islands", true],
	["flat", true],
]

var ids := {
	"stone": 1, "dirt": 2, "grass": 3, "snowy_grass": 4, "sand": 5, "desert_sand": 6, "gravel": 7, "clay": 8,
	"sandstone": 9, "desert_stone": 10, "bedrock": 11, "ice": 12, "water": 13, "snow_block": 14, "underrock": 15,
	"mud": 16, "fungal_turf": 17, "red_sand": 18,
	"mesa_bands": PackedInt32Array([20, 21, 20, 22, 23, 20, 24, 25, 23, 20, 21, 23]),
	"lava": 19,
	# WorldGen.ORES as the game's Registry makes it (blocks.json at the fixture's commit): the six built in, then the
	# blocks with an "ore" rule.
	"ores": [[30, 6, 8, -64, 128], [31, 4, 6, -40, 64], [32, 3, 5, -40, 48], [33, 4, 6, -64, 48],
		[34, 1, 5, -64, -16], [35, 1, 4, -64, -40], [36, 2, 5, -48, 32], [37, 3, 5, -48, 40], [38, 2, 5, -56, 24],
		[39, 3, 5, -40, 56], [40, 3, 6, 0, 80], [41, 1, 4, -64, -30], [42, 1, 4, -64, -20]],
	"stone_blobs": [[50, 22, 0, 160], [51, 16, 0, 160], [52, 22, -48, 32], [53, 20, -64, 0], [54, 14, -64, -16]],
	"underrock_ores": {30: 60, 31: 61, 32: 62, 33: 63, 34: 64, 35: 65, 36: 66, 37: 67, 38: 68, 39: 69, 41: 70, 42: 71},
}


## Origins of blocks through the middle of the first RAVINE_BLOCKS ravines near the world's origin.
func _ravine_origins(ref) -> Array:
	var res := []
	for cz in range(-20, 21):
		for cx in range(-20, 21):
			var rv: Dictionary = ref.ravine_in_cell(cx, cz)
			if rv.is_empty():
				continue
			var m: Vector2 = rv.a + rv.dir * float(rv.len) * 0.5
			res.append(Vector3i(floori(m.x / 16.0) * 16 - 8, floori((rv.bottom + 6) / 16.0) * 16, floori(m.y / 16.0) * 16 - 8))
			if res.size() == RAVINE_BLOCKS:
				return res
	return res


func _surface_block_y(ref, origin: Vector3i) -> int:
	var y := floori(ref.height_at(origin.x + 8, origin.z + 8) / 16.0) * 16
	return 16 if y in [-64, -16, 0] else y


## Adds the decoration blocks, crops and replaceable blocks to `ids`.
func _add_decoration_ids() -> void:
	for i in NAMED.size():
		ids[NAMED[i]] = 100 + i
	var berries := {}
	var trees := {}
	var pods := {}
	for i in CROPS.size():
		var c: Array = CROPS[i]
		if c[2] == "":  # a berry bush: its mature state (3), as WorldGen places it
			if not berries.has(c[1]):
				berries[c[1]] = []
			berries[c[1]].append(300 + i * 4 + 3)
		else:  # a fruit tree crop: the stage-0 pod (the next two ids are the riper stages)
			var key: String = c[2] + "|" + c[1]
			if not trees.has(key):
				trees[key] = []
			trees[key].append(c[0])
			pods[c[0]] = 300 + i * 4
	ids["wild_berries"] = berries
	ids["fruit_trees"] = trees
	ids["fruit_pods"] = pods
	# Registry.is_replaceable: the fluids and the blocks marked "replaceable" (a stand-in set)
	for i in STRUCT_NAMED.size():
		ids[STRUCT_NAMED[i]] = 400 + i * 16
	ids["crop_states"] = CROP_STATES
	ids["pack_structures"] = PACK_STRUCTURES
	ids["replaceable"] = PackedInt32Array([ids.water, ids.lava, ids.tall_grass, ids.fern, ids.dead_bush,
		ids.leaf_litter, ids.blossom_petals, ids.seagrass])


## Origins of blocks through the first GEODE_BLOCKS Chime Geodes, round the first PALE_BLOCKS Pale Hollow trees and at
## the foot of the first tree of each kind in TREE_KINDS (every 7th tree cell in -1000..1000, z then x).
func _feature_origins(ref) -> Array:
	var res := []
	var n := 0
	for cz in range(-10, 11):
		for cx in range(-10, 11):
			var g: Dictionary = ref.caves.geode_in_cell(cx, cz)
			if g.is_empty() or n == GEODE_BLOCKS:
				continue
			var c: Vector3i = g.c
			res.append(Vector3i(floori(c.x / 16.0) * 16, floori(c.y / 16.0) * 16, floori(c.z / 16.0) * 16))
			n += 1
	n = 0
	for cz in range(-25, 26):
		for cx in range(-25, 26):
			var hp: Vector3i = ref.hush_gen.pale_heart_in_cell(ref, cx, cz)
			if hp == Vector3i.MIN or n == PALE_BLOCKS:
				continue
			res.append(Vector3i(floori(hp.x / 16.0) * 16, floori(hp.y / 16.0) * 16, floori(hp.z / 16.0) * 16))
			n += 1
	var kinds := TREE_KINDS.duplicate()
	for cz in range(-1000, 1001, 7):
		for cx in range(-1000, 1001, 7):
			if kinds.is_empty():
				return res
			var t = ref.tree_in_cell(cx, cz)
			if t == null or not t.kind in kinds:
				continue
			kinds.erase(t.kind)
			res.append(Vector3i(floori(t.x / 16.0) * 16, floori((t.y - 4) / 16.0) * 16, floori(t.z / 16.0) * 16))
	return res


## Structures and hamlets _structure_origins found for the last seed, and sites by kind.
var _found_structures := 0
var _found_hamlets := 0
var _found_sites := {}


## Origins of blocks centred on structures and hamlets (see STRUCTURE_BLOCKS).
func _structure_origins(ref, sites: bool, flat: bool) -> Array:
	var res := []
	var kinds := STRUCT_KINDS.duplicate()
	var n := 0
	var nh := 0
	_found_sites = {}
	for k: String in SITE_KINDS:
		_found_sites[k] = 0
	var sites_left := (SITE_KINDS.size() - (FLAT_NONE.size() if flat else 0)) * SITE_COUNT if sites else 0
	for rz in range(-SCAN, SCAN + 1):
		for rx in range(-SCAN, SCAN + 1):
			if n >= STRUCTURE_BLOCKS and kinds.is_empty() and nh == HAMLET_BLOCKS and sites_left == 0:
				break
			if absi(rx) > 40 or absi(rz) > 40:  # the wider scan only looks for sites
				if sites_left == 0:
					continue
			var s: Dictionary = ref.structures.in_region(rx, rz)
			if s.is_empty():
				continue
			if _found_sites.has(s.kind):
				if not sites or _found_sites[s.kind] == SITE_COUNT:
					continue
				_found_sites[s.kind] += 1
				sites_left -= 1
				var rad: int = ref.structures._radius[s.kind]
				res.append(Vector3i(s.x - 8, s.y - 8, s.z - 8))
				res.append(Vector3i(s.x + rad - 12, s.y - 4, s.z - rad - 4))
				continue
			if absi(rx) > 40 or absi(rz) > 40:
				continue
			if s.kind == "hamlet":
				if nh == HAMLET_BLOCKS:
					continue
				nh += 1
				var at := [Vector3i(s.x, s.y, s.z)]
				if not s.field.is_empty():
					var fp: Vector2i = ref.structures.hamlet_gen.lane_xz(s.x, s.z, s.axis, s.field.lu, s.field.s * 6)
					at.append(Vector3i(fp.x, s.field.f, fp.y))
				for hs: Dictionary in s.houses:
					at.append(Vector3i(hs.c.x, hs.f + 3, hs.c.y))
				var b: Array = s.box
				for c: Vector2i in [Vector2i(b[0] - 6, b[1] - 6), Vector2i(b[2] + 6, b[3] + 6)]:
					at.append(Vector3i(c.x, ref.height_at(c.x, c.y), c.y))
				for p: Vector3i in at:
					res.append(p - Vector3i(8, 8, 8))
				continue
			if n < STRUCTURE_BLOCKS or s.kind in kinds:
				n += 1
				kinds.erase(s.kind)
				res.append(Vector3i(s.x - 8, s.y - 8 + (4 if s.kind == "watchtower" else 0), s.z - 8))
	_found_structures = n
	_found_hamlets = nh
	return res


func _initialize() -> void:
	_add_decoration_ids()
	var failed := false
	for cfg: Array in CONFIGS:
		var total_diff := 0
		var col_diff := 0
		var t_gd := 0
		var t_cpp := 0
		var nonempty := 0
		var special := 0  # voxels of lava, ores and stone blobs in the reference
		var deco := 0  # voxels of decoration blocks (plants, trees, cave and sea floor blocks) in the reference
		var nblocks := 0
		var nstruct := 0
		var svox := 0  # voxels of structure blocks in the reference
		var ts_gd := 0  # time on the blocks centred on structures
		var ts_cpp := 0
		var nsites := {}  # sites found by kind (flags on)
		for s: int in SEEDS:
			var ref = Reference.new(s, ids, cfg[0], cfg[1])
			var gen := VoxelGeneratorTobyCraft.new()
			gen.flat_structures = cfg[1]
			gen.block_ids = ids
			gen.world_seed = s
			gen.world_type = cfg[0]
			gen.ores = ids.ores
			gen.stone_blobs = ids.stone_blobs
			gen.underrock_ores = ids.underrock_ores
			for f: String in FLAGS:
				ref.set(f, cfg[1])
				gen.set(f, cfg[1])
			ref.seabed_gen.pods = cfg[1]
			for f: String in STRUCT_FLAGS:
				ref.structures.set(f, cfg[1])
				gen.set(f, cfg[1])
			gen.glow_pods = cfg[1]
			for f: Array in SITE_FLAGS:
				var path: PackedStringArray = str(f[1]).split(":")
				if path.size() == 1:
					ref.structures.set(path[0], cfg[1])
				else:
					ref.structures.get(path[0]).set(path[1], cfg[1])
				gen.set(f[0], cfg[1])
			gen.pack_structures = PACK_STRUCTURES
			var origins := []
			for by in BLOCK_YS:
				for i in 16:
					var origin := Vector3i(GRID_X0 + (i % 4) * GRID_STEP, 0, GRID_X0 + (i / 4) * GRID_STEP)
					origin.y = _surface_block_y(ref, origin) if by is String else by
					origins.append(origin)
			origins.append_array(_ravine_origins(ref))
			if cfg[1]:
				origins.append_array(_feature_origins(ref))
			var so := _structure_origins(ref, cfg[1], cfg[0] == "flat")
			if _found_structures < STRUCTURE_BLOCKS or (cfg[1] and _found_hamlets < HAMLET_BLOCKS):
				print("  TOO FEW seed %d %s: %d structures, %d hamlets" % [s, cfg[0], _found_structures, _found_hamlets])
				failed = true
			if cfg[1]:
				for k: String in SITE_KINDS:
					nsites[k] = int(nsites.get(k, 0)) + _found_sites[k]
			# Both generators start the blocks below with the same caches: drop what the scan put in the reference's.
			ref.structures._cache.clear()
			for g in [ref.structures.site_gen, ref.structures.deep_gen, ref.structures.manor_gen]:
				g._keep_cells.clear()
			ref.structures.deep_gen._cells.clear()
			ref.structures.manor_gen._cells.clear()
			nstruct += so.size()
			var first_struct := origins.size()
			origins.append_array(so)
			for oi in origins.size():
				var origin: Vector3i = origins[oi]
				nblocks += 1
				var a := VoxelBuffer.new()
				a.create(16, 16, 16)
				var b := VoxelBuffer.new()
				b.create(16, 16, 16)
				var t0 := Time.get_ticks_usec()
				ref._generate_block(a, origin, 0)
				var t1 := Time.get_ticks_usec()
				gen.generate_block(b, origin, 0)
				var t2 := Time.get_ticks_usec()
				t_gd += t1 - t0
				t_cpp += t2 - t1
				if oi >= first_struct:
					ts_gd += t1 - t0
					ts_cpp += t2 - t1
				var d := 0
				var solid := false
				for z in 16:
					for yy in 16:
						for x in 16:
							var va := a.get_voxel(x, yy, z, VoxelBuffer.CHANNEL_TYPE)
							if va != b.get_voxel(x, yy, z, VoxelBuffer.CHANNEL_TYPE):
								d += 1
							if va != 0:
								solid = true
							if va == 19 or (va >= 30 and va < 100):
								special += 1
							elif va >= 400:
								svox += 1
							elif va >= 100:
								deco += 1
				if solid:
					nonempty += 1
				if d > 0:
					print("  DIFF seed %d %s block %s: %d voxels" % [s, cfg[0], origin, d])
				total_diff += d
			# Columns: heights and biomes on a wider spread.
			var rng := RandomNumberGenerator.new()
			rng.seed = s
			for k in COLUMN_SAMPLES:
				var x := rng.randi_range(-20000, 20000)
				var z := rng.randi_range(-20000, 20000)
				var h: int = ref.height_at(x, z)
				if h != gen.height_at(x, z) or ref.biome_at(x, z, h) != gen.biome_at(x, z, h):
					col_diff += 1
		var blocks := nblocks
		print("%-12s flags %-5s: %d blocks (%d on structures, %d not empty, %d lava/ore/blob voxels, %d decoration voxels, %d structure voxels): %d differing voxels, %d differing columns of %d; per block GDScript %.3f ms, C++ %.3f ms (on structures %.3f ms, %.3f ms)" % [
			cfg[0], str(cfg[1]), nblocks, nstruct, nonempty, special, deco, svox, total_diff, col_diff,
			SEEDS.size() * COLUMN_SAMPLES, t_gd / 1000.0 / blocks, t_cpp / 1000.0 / blocks,
			ts_gd / 1000.0 / maxi(nstruct, 1), ts_cpp / 1000.0 / maxi(nstruct, 1)])
		if cfg[1]:
			var parts := []
			for k: String in SITE_KINDS:
				parts.append("%s %d" % [k, nsites[k]])
			print("             sites: " + ", ".join(parts))
			for k: String in SITE_KINDS:
				if nsites[k] < SITE_COUNT and not (cfg[0] == "flat" and k in FLAT_NONE):
					print("  TOO FEW %s: %d %s" % [cfg[0], nsites[k], k])
					failed = true
		if total_diff > 0 or col_diff > 0:
			failed = true
	print("PARITY FAILED" if failed else "PARITY OK")
	quit(1 if failed else 0)
