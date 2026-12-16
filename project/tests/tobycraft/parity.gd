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

## Every feature flag the native generator reads.
const FLAGS := ["new_biomes", "more_biomes", "rivers", "deep_ocean", "swamp_clay", "cave_biomes", "ravines",
	"stone_palette", "aquifers"]
## Extra blocks per seed through the middle of a ravine (ravines are too rare for the grid to be sure to meet one).
const RAVINE_BLOCKS := 8
## [world type, feature flags on]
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


func _initialize() -> void:
	var failed := false
	for cfg: Array in CONFIGS:
		var total_diff := 0
		var col_diff := 0
		var t_gd := 0
		var t_cpp := 0
		var nonempty := 0
		var special := 0  # voxels of lava, ores and stone blobs in the reference
		var nblocks := 0
		for s: int in SEEDS:
			var ref = Reference.new(s, ids, cfg[0], false)
			var gen := VoxelGeneratorTobyCraft.new()
			gen.block_ids = ids
			gen.world_seed = s
			gen.world_type = cfg[0]
			gen.ores = ids.ores
			gen.stone_blobs = ids.stone_blobs
			gen.underrock_ores = ids.underrock_ores
			for f: String in FLAGS:
				ref.set(f, cfg[1])
				gen.set(f, cfg[1])
			var origins := []
			for by in BLOCK_YS:
				for i in 16:
					var origin := Vector3i(GRID_X0 + (i % 4) * GRID_STEP, 0, GRID_X0 + (i / 4) * GRID_STEP)
					origin.y = _surface_block_y(ref, origin) if by is String else by
					origins.append(origin)
			origins.append_array(_ravine_origins(ref))
			for origin: Vector3i in origins:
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
							if va == 19 or va >= 30:
								special += 1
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
		print("%-12s flags %-5s: %d blocks (%d not empty, %d lava/ore/blob voxels): %d differing voxels, %d differing columns of %d; per block GDScript %.3f ms, C++ %.3f ms" % [
			cfg[0], str(cfg[1]), nblocks, nonempty, special, total_diff, col_diff,
			SEEDS.size() * COLUMN_SAMPLES, t_gd / 1000.0 / blocks, t_cpp / 1000.0 / blocks])
		if total_diff > 0 or col_diff > 0:
			failed = true
	print("PARITY FAILED" if failed else "PARITY OK")
	quit(1 if failed else 0)
