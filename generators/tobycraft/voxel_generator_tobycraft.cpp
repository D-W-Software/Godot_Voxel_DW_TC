#include "voxel_generator_tobycraft.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/funcs.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace zylann::voxel {

// Constants of `worldgen.gd`.
namespace {

constexpr int SEA_LEVEL = 0;
constexpr int WORLD_BOTTOM = -64;
constexpr int WORLD_TOP = 192;
constexpr int FLAT_TOP = 4;
constexpr double TALL_CAP = 170.0;
constexpr double TALL_GAIN = 2.2;
constexpr double FUNGAL_V = 0.62;
constexpr double MESA_V = 0.3;
constexpr double MESA_LIFT = 28.0;
constexpr int UNDERROCK_TOP = -8;
constexpr double RIVER_W = 0.045;
constexpr int DEEP_OCEAN_H = -24;
constexpr int AIR = 0;
constexpr int RAVINE_CELL = 96;
constexpr double RAVINE_CHANCE = 0.3;
constexpr double AQUI_N = 0.3;
constexpr int BLOB_R = 6;
constexpr int TREE_CELL = 6;
constexpr double PI = 3.1415926535897932384626433833;

// Keys of the `block_ids` dictionary, in `BlockKey` order.
const char *const BLOCK_KEYS[VoxelGeneratorTobyCraft::B_COUNT] = {
	"stone", //
	"dirt", //
	"grass", //
	"snowy_grass", //
	"sand", //
	"desert_sand", //
	"gravel", //
	"clay", //
	"sandstone", //
	"desert_stone", //
	"bedrock", //
	"ice", //
	"water", //
	"snow_block", //
	"underrock", //
	"mud", //
	"fungal_turf", //
	"red_sand", //
	"lava", //
	"tall_grass", //
	"fern", //
	"dead_bush", //
	"cactus", //
	"reeds", //
	"reedwood_cane", //
	"mangrove_roots", //
	"packed_ice", //
	"blue_ice", //
	"blossom_petals", //
	"leaf_litter", //
	"mushroom_stem", //
	"brown_mushroom_cap", //
	"red_mushroom_cap", //
	"ember_turf", //
	"gloom_turf", //
	"moss_block", //
	"moss_carpet", //
	"glow_vine", //
	"glow_vine_berries", //
	"spire_stone", //
	"spire", //
	"hanging_spire", //
	"sulfur_rock", //
	"cinnabar", //
	"sulfur_spike", //
	"geode_crust", //
	"geode_rind", //
	"chime_crystal", //
	"budding_chime", //
	"chime_bud", //
	"chime_cluster", //
	"hushmoss", //
	"listener", //
	"wailer", //
	"hush_heart", //
	"pale_moss", //
	"stillwood_heart", //
	"kelpweed", //
	"seagrass", //
	"glow_pod", //
};

const char *const WORLD_TYPE_NAMES[] = { "default", "flat", "large_biomes", "tall_peaks", "islands" };

// Godot's math functions, as GDScript calls them (doubles).
inline double clampf(double v, double lo, double hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}

inline double smoothstep(double from, double to, double s) {
	// `from != to` everywhere this generator calls it, so Godot's equal-bounds branch is not needed.
	const double t = clampf((s - from) / (to - from), 0.0, 1.0);
	return t * t * (3.0 - 2.0 * t);
}

inline double lerpf(double from, double to, double weight) {
	return from + (to - from) * weight;
}

inline int64_t floori(double v) {
	return static_cast<int64_t>(std::floor(v));
}

inline int64_t posmod(int64_t a, int64_t b) {
	int64_t value = a % b;
	if ((value < 0 && b > 0) || (value > 0 && b < 0)) {
		value += b;
	}
	return value;
}

// `WorldGen.hash3`: 64-bit integer arithmetic that wraps on overflow, like GDScript's.
inline int64_t hash3(int64_t x, int64_t y, int64_t z, int64_t s) {
	int64_t h =
			static_cast<int64_t>((static_cast<uint64_t>(x) * 73856093ull) ^ (static_cast<uint64_t>(y) * 19349663ull) ^
								 (static_cast<uint64_t>(z) * 83492791ull) ^ (static_cast<uint64_t>(s) * 2654435761ull));
	h = static_cast<int64_t>(static_cast<uint64_t>(h ^ (h >> 13)) * 1274126177ull);
	return (h ^ (h >> 16)) & 0x7fffffff;
}

inline bool is_ocean(int b) {
	return b == VoxelGeneratorTobyCraft::OCEAN || b == VoxelGeneratorTobyCraft::DEEP_OCEAN;
}

} // namespace

struct VoxelGeneratorTobyCraft::State {
	int64_t seed = 12345;
	WorldType world_type = WORLD_DEFAULT;
	bool new_biomes = false;
	bool more_biomes = false;
	bool rivers = false;
	bool deep_ocean = false;
	bool swamp_clay = false;
	bool cave_biomes = false;
	bool ravines = false;
	bool stone_palette = false;
	bool aquifers = false;
	bool more_flowers = false;
	bool cold_fruit = false;
	bool seabed = false;
	bool glow_pods = false;
	bool hush = false;
	bool pale_hollows = false;
	bool reedwood = false;
	bool tall_flora = false;

	std::array<int, B_COUNT> ids;

	// `WorldGen.biome_climate`, in the order of `GARDENS`.
	enum Climate { CL_TEMPERATE, CL_WARM, CL_ARID, CL_COLD, CL_WET, CL_COUNT };
	// Tree kinds: the woods (keys of `WorldGen.LOG`), then the kinds with no wood.
	enum TreeKind {
		T_OAK,
		T_BIRCH,
		T_PINE,
		T_JUNGLE,
		T_ACACIA,
		T_MAPLE,
		T_POPLAR,
		T_BLOSSOM,
		T_MANGROVE,
		T_DUSK,
		T_EMBER,
		T_GLOOM,
		T_WOOD_COUNT,
		T_ICE_SPIKE = T_WOOD_COUNT,
		T_BROWN_CAP,
		T_RED_CAP
	};
	// Decoration blocks (registry lookups of the script, passed in `block_ids`).
	std::vector<int> flowers; // FLOWERS
	std::vector<int> flowers_more; // FLOWERS_MORE
	std::vector<int> mushrooms; // MUSHROOMS
	std::array<int, T_WOOD_COUNT> logs; // LOG
	std::array<int, T_WOOD_COUNT> leaves; // LEAVES
	std::array<int, CL_COUNT> gardens; // GARDENS
	std::array<std::vector<int>, CL_COUNT> wild_berries; // WILD_BERRIES
	// FRUIT_TREES["wood|climate"], as the stage-0 pod voxel (FRUIT_POD) of each fruit (-1 if it has none).
	std::array<std::array<std::vector<int>, CL_COUNT>, T_WOOD_COUNT> fruit_pods;
	std::array<int, 3> corals; // Seabed.CORALS
	std::array<int, 3> coral_fans; // Seabed.FANS
	std::array<int, 4> tall_flowers; // Flora._ids
	std::vector<int> ground_ok_ids; // WorldGen._ground_ok
	std::vector<int> log_ids; // WorldGen._is_log
	std::vector<uint8_t> replaceable; // Registry.is_replaceable, by voxel

	// `WorldGen.ORES` ([voxel, clusters per 16^3, cluster size, y_min, y_max]), with the ore's Underrock twin from
	// `UNDER_ORE` (-1 if it has none).
	struct Ore {
		int voxel;
		int clusters;
		int size;
		int y_min;
		int y_max;
		int under;
	};
	std::vector<Ore> ores;
	// `WorldGen.STONE_BLOBS`: [voxel, chance in 100 per 16^3 cell, y_min, y_max].
	struct StoneBlob {
		int voxel;
		int chance;
		int y_min;
		int y_max;
	};
	std::vector<StoneBlob> stone_blobs;

	// The result of `ravine_in_cell`. Vector2 fields of the script are 32-bit floats, its floats are doubles.
	struct Ravine {
		bool valid = false;
		float ax, ay; // "a"
		float dx, dy; // "dir"
		double len;
		int bottom;
		int tall;
		double phase;
	};
	std::array<int, MESA_BAND_COUNT> mesa_bands;

	Ref<FastNoiseLite> n_cont;
	Ref<FastNoiseLite> n_hill;
	Ref<FastNoiseLite> n_mount;
	Ref<FastNoiseLite> n_temp;
	Ref<FastNoiseLite> n_humid;
	Ref<FastNoiseLite> n_var;
	Ref<FastNoiseLite> n_var2;
	Ref<FastNoiseLite> n_river;
	Ref<FastNoiseLite> n_cave_a;
	Ref<FastNoiseLite> n_cave_b;
	Ref<FastNoiseLite> n_aqui;
	Ref<FastNoiseLite> n_cbio;
	Ref<FastNoiseLite> n_hush; // HushGen._n

	static inline double noise(const Ref<FastNoiseLite> &n, double x, double z) {
		// GDScript passes its doubles as real_t and gets real_t back.
		return n->get_noise_2d(static_cast<real_t>(x), static_cast<real_t>(z));
	}

	static int id_in(const Dictionary &d, const char *name) {
		return d.get(String(name), 0);
	}

	// The decoration blocks of `WorldGen._init` and its helpers, from `block_ids` (block id -> voxel, as the
	// script's `Registry.voxel_id`), plus the lists the script builds from its Registry's crops and blocks.
	void load_decoration(const Dictionary &d) {
		const char *const flower_names[] = { "dandelion", "poppy", "cornflower", "daisy", "tulip", "lavender" };
		const char *const newer_names[] = { "marsh_orchid", "globe_thistle", "starlet", "bellflower", "rose_tulip",
			"duskbloom" };
		for (const char *n : flower_names) {
			flowers.push_back(id_in(d, n));
		}
		flowers_more = flowers;
		for (const char *n : newer_names) {
			const int v = id_in(d, n);
			if (v > 0) {
				flowers_more.push_back(v);
			}
		}
		mushrooms = { id_in(d, "brown_mushroom"), id_in(d, "red_mushroom") };
		const char *const woods[T_WOOD_COUNT] = { "oak", "birch", "pine", "jungle", "acacia", "maple", "poplar",
			"blossom", "mangrove", "dusk", "ember", "gloom" };
		const char *const climates[CL_COUNT] = { "temperate", "warm", "arid", "cold", "wet" };
		for (int i = 0; i < T_WOOD_COUNT; ++i) {
			logs[i] = d.get(String(woods[i]) + "_log", 0);
			leaves[i] = d.get(String(woods[i]) + "_leaves", 0);
		}
		const Dictionary berries = d.get(String("wild_berries"), Dictionary());
		const Dictionary fruit_trees = d.get(String("fruit_trees"), Dictionary());
		const Dictionary pods = d.get(String("fruit_pods"), Dictionary());
		for (int c = 0; c < CL_COUNT; ++c) {
			gardens[c] = d.get(String("garden_") + climates[c], 0);
			const Array list = berries.get(String(climates[c]), Array());
			for (int i = 0; i < list.size(); ++i) {
				wild_berries[c].push_back(list[i]);
			}
			for (int w = 0; w < T_WOOD_COUNT; ++w) {
				const Array fruits = fruit_trees.get(String(woods[w]) + "|" + climates[c], Array());
				for (int i = 0; i < fruits.size(); ++i) {
					fruit_pods[w][c].push_back(pods.get(fruits[i], -1));
				}
			}
		}
		corals = { id_in(d, "rose_reef_coral"), id_in(d, "amber_reef_coral"), id_in(d, "violet_reef_coral") };
		coral_fans = { id_in(d, "rose_coral_fan"), id_in(d, "amber_coral_fan"), id_in(d, "violet_coral_fan") };
		tall_flowers = { id_in(d, "violet_plume"), id_in(d, "briar_rose"), id_in(d, "cloudbloom"),
			id_in(d, "sunturner") };
		ground_ok_ids = { ids[B_GRASS], ids[B_DIRT], ids[B_SNOWY_GRASS], ids[B_MUD], ids[B_FUNGAL_TURF],
			ids[B_SNOW_BLOCK], ids[B_EMBER_TURF], ids[B_GLOOM_TURF] };
		log_ids.assign(logs.begin(), logs.end());
		log_ids.push_back(ids[B_MANGROVE_ROOTS]);
		log_ids.push_back(ids[B_MUSHROOM_STEM]);
		const PackedInt32Array rep = d.get(String("replaceable"), PackedInt32Array());
		for (int i = 0; i < rep.size(); ++i) {
			const int v = rep[i];
			ERR_CONTINUE(v < 0 || v > 0xffff);
			if (v >= static_cast<int>(replaceable.size())) {
				replaceable.resize(v + 1, 0);
			}
			replaceable[v] = 1;
		}
	}

	// `_setup_noise`, for the noises the terrain and the caves use.
	void setup_noise() {
		Ref<FastNoiseLite> loop[7];
		for (int i = 0; i < 7; ++i) {
			loop[i].instantiate();
			loop[i]->set_seed(static_cast<int>(seed + i * 7919));
			loop[i]->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		}
		n_cont = loop[0];
		n_hill = loop[1];
		n_mount = loop[2];
		n_temp = loop[3];
		n_humid = loop[4];
		n_cave_a = loop[5];
		n_cave_b = loop[6];

		n_cont->set_frequency(static_cast<real_t>(0.0018));
		n_cont->set_fractal_type(FastNoiseLite::FRACTAL_FBM);
		n_cont->set_fractal_octaves(4);
		n_hill->set_frequency(static_cast<real_t>(0.012));
		n_hill->set_fractal_octaves(3);
		n_mount->set_frequency(static_cast<real_t>(0.004));
		n_mount->set_fractal_type(FastNoiseLite::FRACTAL_RIDGED);
		n_mount->set_fractal_octaves(4);
		n_temp->set_frequency(static_cast<real_t>(0.0012));
		n_humid->set_frequency(static_cast<real_t>(0.0015));
		n_cave_a->set_frequency(static_cast<real_t>(0.03));
		n_cave_b->set_frequency(static_cast<real_t>(0.03));
		if (world_type == WORLD_LARGE_BIOMES) {
			n_temp->set_frequency(static_cast<real_t>(static_cast<double>(n_temp->get_frequency()) * 0.25));
			n_humid->set_frequency(static_cast<real_t>(static_cast<double>(n_humid->get_frequency()) * 0.25));
		}

		n_var2.instantiate();
		n_var2->set_seed(static_cast<int>(seed + 13 * 7919));
		n_var2->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		n_var2->set_frequency(static_cast<real_t>(0.004));
		n_var2->set_fractal_octaves(2);

		n_aqui.instantiate();
		n_aqui->set_seed(static_cast<int>(seed + 12 * 7919));
		n_aqui->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		n_aqui->set_frequency(static_cast<real_t>(0.008));

		n_river.instantiate();
		n_river->set_seed(static_cast<int>(seed + 11 * 7919));
		n_river->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		n_river->set_frequency(static_cast<real_t>(0.0022));
		n_river->set_fractal_octaves(2);
		n_river->set_offset(Vector3( //
				static_cast<real_t>(4100.5 + static_cast<double>(seed % 997) * 3.1),
				0.f,
				static_cast<real_t>(-2900.5 - static_cast<double>(seed % 991) * 2.7)));

		n_var.instantiate();
		n_var->set_seed(static_cast<int>(seed + 8 * 7919));
		n_var->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		n_var->set_fractal_octaves(2);
		n_var->set_frequency(static_cast<real_t>(0.0035 * (world_type == WORLD_LARGE_BIOMES ? 0.25 : 1.0)));

		n_cbio.instantiate();
		n_cbio->set_seed(static_cast<int>(seed + 9 * 7919));
		n_cbio->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		n_cbio->set_fractal_octaves(1);
		n_cbio->set_frequency(static_cast<real_t>(0.006));

		n_hush.instantiate();
		n_hush->set_seed(static_cast<int>(seed + 147 * 7919));
		n_hush->set_noise_type(FastNoiseLite::TYPE_SIMPLEX_SMOOTH);
		n_hush->set_fractal_octaves(1);
		n_hush->set_frequency(static_cast<real_t>(0.005));
	}

	inline bool default_terrain() const {
		return world_type == WORLD_DEFAULT || world_type == WORLD_LARGE_BIOMES;
	}

	inline int peak_lift() const {
		return world_type == WORLD_TALL_PEAKS ? 50 : 0;
	}

	inline Vector2 climate(double x, double z) const {
		return Vector2(static_cast<real_t>(noise(n_temp, x, z)), static_cast<real_t>(noise(n_humid, x, z)));
	}

	int height_at(double x, double z) const {
		if (new_biomes && world_type != WORLD_FLAT) {
			const int h = lifted(x, z, base_height(x, z));
			return rivers ? river_cut(x, z, h) : h;
		}
		return base_height(x, z);
	}

	double river_t(double x, double z) const {
		const double n = std::abs(noise(n_river, x, z));
		return n < RIVER_W ? 1.0 - n / RIVER_W : 0.0;
	}

	int river_cut(double x, double z, int h) const {
		if (!default_terrain() || h < SEA_LEVEL - 2) {
			return h;
		}
		const double t = river_t(x, z);
		if (t <= 0.0) {
			return h;
		}
		const double fade = clampf(static_cast<double>(SEA_LEVEL + 50 - h) / 30.0, 0.0, 1.0);
		const double blend = smoothstep(0.0, 0.55, t) * fade;
		const double bed = static_cast<double>(SEA_LEVEL - 1) - 3.0 * t;
		return static_cast<int>(floori(lerpf(static_cast<double>(h), bed, blend)));
	}

	int lifted(double x, double z, int h) const {
		const double v = noise(n_var, x, z);
		if (v > FUNGAL_V && h < SEA_LEVEL - 10) {
			const double t = smoothstep(FUNGAL_V, FUNGAL_V + 0.1, v) *
					clampf(static_cast<double>(SEA_LEVEL - 10 - h) / 8.0, 0.0, 1.0);
			return static_cast<int>(floori(lerpf(h, SEA_LEVEL + 4 + (v - FUNGAL_V) * 20.0, t)));
		}
		if (v > MESA_V && h > SEA_LEVEL + 1) {
			const Vector2 cl = climate(x, z);
			if (cl.x > 0.4 && cl.y < -0.05) {
				const double lift = smoothstep(MESA_V, MESA_V + 0.22, v) * MESA_LIFT;
				return h + static_cast<int>(floori(lift / 5.0)) * 5;
			}
		}
		return h;
	}

	double shape_height(double x, double z, double c) const {
		double h = c * 60.0 + 6.0;
		h += noise(n_hill, x, z) * 8.0 * clampf(c + 0.6, 0.0, 1.0);
		const double m = noise(n_mount, x, z);
		const double mount = clampf((m - 0.2) / 0.8, 0.0, 1.0);
		h += mount * mount * 90.0 * clampf(c + 0.3, 0.0, 1.0);
		return h;
	}

	int base_height(double x, double z) const {
		if (!default_terrain()) {
			return typed_height(x, z);
		}
		// Same formula as `shape_height` (the script keeps its own copy for default worlds).
		return static_cast<int>(floori(shape_height(x, z, noise(n_cont, x, z))));
	}

	int typed_height(double x, double z) const {
		switch (world_type) {
			case WORLD_FLAT:
				return FLAT_TOP;
			case WORLD_ISLANDS: {
				const double c = noise(n_cont, x * 2.5, z * 2.5) - 0.3;
				return static_cast<int>(floori(shape_height(x, z, c)));
			}
			case WORLD_TALL_PEAKS: {
				double h = shape_height(x, z, noise(n_cont, x, z));
				if (h > 0.0) {
					h = TALL_CAP * std::tanh(h * TALL_GAIN / TALL_CAP);
				}
				return static_cast<int>(floori(h));
			}
			default:
				return static_cast<int>(floori(shape_height(x, z, noise(n_cont, x, z))));
		}
	}

	int biome_at(double x, double z, int h) const {
		if (new_biomes) {
			return more_biomes ? split(biome_new(x, z, h), x, z, h) : biome_new(x, z, h);
		}
		if (h < SEA_LEVEL - 3) {
			return OCEAN;
		}
		if (h <= SEA_LEVEL + 1) {
			const Vector2 cl0 = climate(x, z);
			return cl0.y > 0.35 && cl0.x > -0.2 ? SWAMP : BEACH;
		}
		if (h > 70 + peak_lift()) {
			return MOUNTAINS;
		}
		const Vector2 cl = climate(x, z);
		const double t = cl.x;
		const double hu = cl.y;
		if (t < -0.38) {
			return hu < 0.1 ? TUNDRA : CONIFEROUS;
		}
		if (t < -0.12) {
			return hu > -0.1 ? CONIFEROUS : MAPLE_FOREST;
		}
		if (t > 0.4) {
			if (hu < -0.05) {
				return DESERT;
			}
			return hu > 0.3 ? JUNGLE : SAVANNA;
		}
		if (hu > 0.25) {
			return t < 0.15 ? FOREST : (hu > 0.5 ? SWAMP : FOREST);
		}
		if (hu > 0.0) {
			return t < 0.05 ? BIRCH_FOREST : FOREST;
		}
		return GRASSLAND;
	}

	int biome_new(double x, double z, int h) const {
		const double v = noise(n_var, x, z);
		if (rivers && h < SEA_LEVEL && h >= SEA_LEVEL - 4 && river_t(x, z) > 0.35) {
			return RIVER;
		}
		if (v > FUNGAL_V && h >= SEA_LEVEL - 2 && base_height(x, z) < SEA_LEVEL - 10) {
			return FUNGAL_ISLE;
		}
		if (h < SEA_LEVEL - 3) {
			return deep_ocean && h < DEEP_OCEAN_H ? DEEP_OCEAN : OCEAN;
		}
		const Vector2 cl = climate(x, z);
		const double t = cl.x;
		const double hu = cl.y;
		if (h <= SEA_LEVEL + 1) {
			if (hu > 0.35 && t > -0.2) {
				return v > 0.1 && t > 0.15 ? MANGROVE_MIRE : SWAMP;
			}
			return BEACH;
		}
		if (t > 0.4 && hu < -0.05 && v > MESA_V) {
			return REDROCK_MESA;
		}
		if (h > 70 + peak_lift()) {
			return MOUNTAINS;
		}
		if (t < -0.38) {
			if (hu < 0.1) {
				return v > 0.25 ? FROST_SPIRES : TUNDRA;
			}
			return CONIFEROUS;
		}
		if (t < -0.12) {
			return hu > -0.1 ? CONIFEROUS : MAPLE_FOREST;
		}
		if (t > 0.4) {
			if (hu < -0.05) {
				return DESERT;
			}
			return hu > 0.3 ? JUNGLE : SAVANNA;
		}
		if (hu > 0.25) {
			if (t >= 0.15 && hu > 0.5) {
				return v > 0.1 && t > 0.25 ? MANGROVE_MIRE : SWAMP;
			}
			return v > 0.3 ? SHADE_WOOD : (v < -0.35 ? DAPPLED_FOREST : FOREST);
		}
		if (hu > 0.0) {
			if (t < 0.05) {
				return v < -0.3 ? BLOSSOM_GROVE : BIRCH_FOREST;
			}
			return v > 0.3 ? SHADE_WOOD : (v < -0.35 ? DAPPLED_FOREST : FOREST);
		}
		return v < -0.5 ? DAPPLED_FOREST : GRASSLAND;
	}

	int split(int b, double x, double z, int h) const {
		switch (b) {
			case GRASSLAND:
				if (h > 28 + peak_lift() / 2) {
					return MEADOW;
				}
				return noise(n_var2, x, z) > 0.4 ? FLOWER_FIELD : b;
			case MOUNTAINS:
				return noise(n_var2, x, z) < -0.3 ? WINDSWEPT_HILLS : b;
			case CONIFEROUS:
				if (climate(x, z).x < -0.33) {
					return SNOWY_PINEWOOD;
				}
				return noise(n_var2, x, z) > 0.35 ? OLD_PINEWOOD : b;
			case BEACH:
				return noise(n_var2, x, z) < -0.35 ? STONY_SHORE : b;
			case JUNGLE:
				return noise(n_var2, x, z) < -0.25 ? SPARSE_JUNGLE : b;
			default:
				return b;
		}
	}

	// [top, filler, deep] voxel ids.
	void surface_blocks(int biome, int h, int out[3]) const {
		const std::array<int, B_COUNT> &B = ids;
		auto set = [out](int a, int b, int c) {
			out[0] = a;
			out[1] = b;
			out[2] = c;
		};
		switch (biome) {
			case OCEAN:
				set(h > -12 ? B[B_SAND] : B[B_GRAVEL], B[B_SAND], B[B_STONE]);
				break;
			case DEEP_OCEAN:
				set((h & 3) != 0 ? B[B_GRAVEL] : B[B_CLAY], B[B_GRAVEL], B[B_STONE]);
				break;
			case BEACH:
				set(B[B_SAND], B[B_SAND], B[B_SANDSTONE]);
				break;
			case DESERT:
				set(B[B_DESERT_SAND], B[B_DESERT_SAND], B[B_DESERT_STONE]);
				break;
			case TUNDRA:
				set(B[B_SNOWY_GRASS], B[B_DIRT], B[B_STONE]);
				break;
			case MOUNTAINS: {
				const int lift = peak_lift();
				set(h > 95 + lift ? B[B_SNOWY_GRASS] : (h > 82 + lift ? B[B_STONE] : B[B_GRASS]),
					h <= 82 + lift ? B[B_DIRT] : B[B_STONE],
					B[B_STONE]);
			} break;
			case SWAMP:
				set(B[B_GRASS], B[B_DIRT], B[B_CLAY]);
				break;
			case MANGROVE_MIRE:
				set(B[B_MUD], B[B_MUD], B[B_CLAY]);
				break;
			case FUNGAL_ISLE:
				set(h >= SEA_LEVEL ? B[B_FUNGAL_TURF] : B[B_SAND], B[B_DIRT], B[B_STONE]);
				break;
			case FROST_SPIRES:
				set(B[B_SNOW_BLOCK], B[B_DIRT], B[B_STONE]);
				break;
			case REDROCK_MESA:
				set(B[B_RED_SAND], B[B_RED_SAND], B[B_STONE]);
				break;
			case SNOWY_PINEWOOD:
				set(B[B_SNOWY_GRASS], B[B_DIRT], B[B_STONE]);
				break;
			case STONY_SHORE:
				set(h >= SEA_LEVEL - 1 ? B[B_STONE] : B[B_GRAVEL], B[B_GRAVEL], B[B_STONE]);
				break;
			case WINDSWEPT_HILLS:
				set((h * 7) % 5 < 2 ? B[B_STONE] : ((h * 3) % 7 == 0 ? B[B_GRAVEL] : B[B_GRASS]),
					B[B_DIRT],
					B[B_STONE]);
				break;
			default:
				set(B[B_GRASS], B[B_DIRT], B[B_STONE]);
				break;
		}
	}

	// `_fill_column`.
	void fill_column(VoxelBuffer &out, Vector3i origin, int lx, int lz, int h, int bi, int sy) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const int oy = origin.y;
		const int top_local = h - oy;
		int sb[3];
		surface_blocks(bi, h, sb);

		const int stone_top = math::min(top_local - 4, sy);
		if (stone_top > 0) {
			out.fill_area(bi == DESERT || bi == BEACH ? sb[2] : B[B_STONE],
						  Vector3i(lx, 0, lz),
						  Vector3i(lx + 1, stone_top, lz + 1),
						  ch);
			if (cave_biomes) {
				const int under_hi = math::min(
						static_cast<int>(UNDERROCK_TOP - hash3(origin.x + lx, 3, origin.z + lz, seed) % 3 - oy),
						stone_top);
				if (under_hi > 0) {
					out.fill_area(B[B_UNDERROCK], Vector3i(lx, 0, lz), Vector3i(lx + 1, under_hi, lz + 1), ch);
				}
			}
		}
		const int filler_lo = math::max(top_local - 4, 0);
		const int filler_hi = math::min(top_local, sy);
		if (filler_hi > filler_lo) {
			out.fill_area(sb[1], Vector3i(lx, filler_lo, lz), Vector3i(lx + 1, filler_hi, lz + 1), ch);
		}
		bool clay_bed = false;
		bool gravel_bed = false;
		if (swamp_clay) {
			if (bi == SWAMP) {
				const int clay_hi = math::min(top_local - 1, sy);
				if (clay_hi > filler_lo) {
					out.fill_area(B[B_CLAY], Vector3i(lx, filler_lo, lz), Vector3i(lx + 1, clay_hi, lz + 1), ch);
				}
			} else if (h < SEA_LEVEL && h >= SEA_LEVEL - 6 && !is_ocean(bi) && bi != DESERT) {
				const int gx = origin.x + lx;
				const int gz = origin.z + lz;
				const int64_t patch = hash3(floori(gx / 4.0), 7, floori(gz / 4.0), seed) % 4;
				clay_bed = patch == 0;
				gravel_bed = patch == 1;
				const int bed_lo = math::max(top_local - 2, 0);
				if ((clay_bed || gravel_bed) && filler_hi > bed_lo) {
					out.fill_area(clay_bed ? B[B_CLAY] : B[B_GRAVEL],
								  Vector3i(lx, bed_lo, lz),
								  Vector3i(lx + 1, filler_hi, lz + 1),
								  ch);
				}
			}
		}
		if (top_local >= 0 && top_local < sy) {
			int top = sb[0];
			if (h < SEA_LEVEL && top == B[B_GRASS]) {
				top = clay_bed ? B[B_CLAY] : (gravel_bed ? B[B_GRAVEL] : B[B_DIRT]);
			}
			out.set_voxel(top, lx, top_local, lz, ch);
		}
		if (h < SEA_LEVEL) {
			const int w_lo = math::max(top_local + 1, 0);
			const int w_hi = math::min(SEA_LEVEL - oy + 1, sy);
			if (w_hi > w_lo) {
				out.fill_area(B[B_WATER], Vector3i(lx, w_lo, lz), Vector3i(lx + 1, w_hi, lz + 1), ch);
			}
			if (bi == TUNDRA || bi == FROST_SPIRES ||
				(is_ocean(bi) && climate(origin.x + lx, origin.z + lz).x < -0.45)) {
				const int ice_y = SEA_LEVEL - oy;
				if (ice_y >= 0 && ice_y < sy) {
					out.set_voxel(B[B_ICE], lx, ice_y, lz, ch);
				}
			}
		}
		if (bi == REDROCK_MESA) {
			const int y0 = math::max(oy, SEA_LEVEL - 6);
			const int y1 = math::min(h - 2, oy + sy - 1);
			for (int y = y0; y <= y1; ++y) {
				out.set_voxel(mesa_bands[posmod(y, MESA_BAND_COUNT)], lx, y - oy, lz, ch);
			}
		}
		const int b_y = WORLD_BOTTOM - oy;
		if (b_y >= 0 && b_y < sy) {
			out.fill_area(B[B_BEDROCK], Vector3i(lx, b_y, lz), Vector3i(lx + 1, b_y + 1, lz + 1), ch);
			const int r = static_cast<int>(hash3(origin.x + lx, 0, origin.z + lz, seed) % 3);
			if (b_y + 1 + r <= sy && r > 0) {
				out.fill_area(B[B_BEDROCK], Vector3i(lx, b_y + 1, lz), Vector3i(lx + 1, b_y + 1 + r, lz + 1), ch);
			}
		}
		if (b_y > 0) {
			out.fill_area(AIR, Vector3i(lx, 0, lz), Vector3i(lx + 1, math::min(b_y, sy), lz + 1), ch);
		}
	}

	// `_generate_flat`.
	void generate_flat(VoxelBuffer &out, Vector3i origin, Vector3i size) const {
		const std::array<int, B_COUNT> &B = ids;
		const int oy = origin.y;
		const int layers[6][2] = {
			{ FLAT_TOP - 5, B[B_BEDROCK] }, //
			{ FLAT_TOP - 4, B[B_STONE] }, //
			{ FLAT_TOP - 3, B[B_DIRT] }, //
			{ FLAT_TOP - 2, B[B_DIRT] }, //
			{ FLAT_TOP - 1, B[B_DIRT] }, //
			{ FLAT_TOP, B[B_GRASS] }, //
		};
		for (const auto &layer : layers) {
			const int ly = layer[0] - oy;
			if (ly >= 0 && ly < size.y) {
				out.fill_area(
						layer[1], Vector3i(0, ly, 0), Vector3i(size.x, ly + 1, size.z), VoxelBuffer::CHANNEL_TYPE);
			}
		}
		// Plants and trees on every flat world; structures only with flat_structures.
		if (oy <= FLAT_TOP + 1 && oy + size.y > FLAT_TOP) {
			std::vector<int> heights(size.x * size.z, FLAT_TOP);
			std::vector<int> biomes(size.x * size.z);
			for (int lz = 0; lz < size.z; ++lz) {
				for (int lx = 0; lx < size.x; ++lx) {
					biomes[lz * size.x + lx] = biome_at(origin.x + lx, origin.z + lz, FLAT_TOP);
				}
			}
			decorate(out, origin, size, heights, biomes);
		}
		if (oy + size.y > FLAT_TOP && oy <= FLAT_TOP + 16) {
			place_trees(out, origin, size);
		}
		stamp_structures(out, origin); // only surface ones, and only with flat_structures (see make_state)
	}

	// `_carve_caves`, with the cave biome and Hush floors and roofs it dresses (`caves.decorate`, `hush_gen.decorate`).
	void carve_caves(VoxelBuffer &out, Vector3i origin, Vector3i size, const std::vector<int> &heights) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const int S = 4;
		const int nx = size.x / S + 1;
		const int ny = size.y / S + 1;
		const int nz = size.z / S + 1;
		// PackedFloat32Array in the script.
		std::vector<float> va(nx * ny * nz);
		std::vector<float> vb(nx * ny * nz);
		for (int iz = 0; iz < nz; ++iz) {
			for (int iy = 0; iy < ny; ++iy) {
				for (int ix = 0; ix < nx; ++ix) {
					const real_t wx = static_cast<real_t>(origin.x + ix * S);
					const real_t wy = static_cast<real_t>(static_cast<double>(origin.y + iy * S) * 1.6);
					const real_t wz = static_cast<real_t>(origin.z + iz * S);
					const int i = (iz * ny + iy) * nx + ix;
					va[i] = static_cast<float>(n_cave_a->get_noise_3d(wx, wy, wz));
					vb[i] = static_cast<float>(n_cave_b->get_noise_3d(wx, wy, wz));
				}
			}
		}
		const int WATER = ids[B_WATER];
		const int BEDROCK = ids[B_BEDROCK];
		const int LAVA = ids[B_LAVA];
		const int lava_y = WORLD_BOTTOM + 10;
		// Cave biomes: the floors and roofs these caves leave, in columns where a cave biome may be.
		std::vector<int> floors;
		std::vector<int> roofs;
		std::vector<float> col_s; // PackedFloat32Array in the script
		std::vector<uint8_t> hush_cols; // columns of this block that hold the Hush
		const bool in_hush = hush && cave_biomes && origin.y + size.y <= HUSH_TOP;
		if (cave_biomes) {
			col_s.resize(size.x * size.z);
		}
		if (in_hush) {
			hush_cols.resize(size.x * size.z);
		}
		for (int lz = 0; lz < size.z; ++lz) {
			const double fz = static_cast<double>(lz) / S;
			const int iz0 = lz / S;
			const double tz = fz - iz0;
			for (int lx = 0; lx < size.x; ++lx) {
				const double fx = static_cast<double>(lx) / S;
				const int ix0 = lx / S;
				const double tx = fx - ix0;
				const int col_top = heights[lz * size.x + lx] - origin.y - 3;
				const int ymax = math::min(size.y, col_top);
				int table = -100000; // cave air at or below this y fills with water
				if (aquifers) {
					const double an = noise(n_aqui, origin.x + lx, origin.z + lz);
					if (an > AQUI_N) {
						table = -10 - static_cast<int>((an - AQUI_N) * 70.0);
					}
				}
				bool deco = false;
				int last = -10;
				if (cave_biomes) {
					double cs = noise(n_cbio, origin.x + lx, origin.z + lz);
					if (in_hush && is_hush_col(origin.x + lx, origin.z + lz)) { // the Hush instead
						cs = HUSH_NEUTRAL;
						hush_cols[lz * size.x + lx] = 1;
					}
					col_s[lz * size.x + lx] = static_cast<float>(cs);
					deco = column_has_biome(cs) || (in_hush && hush_cols[lz * size.x + lx] == 1);
				}
				for (int ly = 0; ly < ymax; ++ly) {
					const int wy = origin.y + ly;
					if (wy <= WORLD_BOTTOM + 3) {
						continue;
					}
					const int iy0 = ly / S;
					const double ty = static_cast<double>(ly) / S - iy0;
					const double a = tri(va, nx, ny, ix0, iy0, iz0, tx, ty, tz);
					if (std::abs(a) > 0.09) {
						continue;
					}
					const double b = tri(vb, nx, ny, ix0, iy0, iz0, tx, ty, tz);
					if (std::abs(b) > 0.09) {
						continue;
					}
					const int cur = out.get_voxel(lx, ly, lz, ch);
					if (cur == WATER || cur == BEDROCK) {
						continue;
					}
					if (wy <= table && wy > lava_y + 4) {
						out.set_voxel(WATER, lx, ly, lz, ch);
						continue;
					}
					out.set_voxel(wy <= lava_y ? LAVA : AIR, lx, ly, lz, ch);
					if (deco && wy > lava_y + 1) {
						const int key = lx | (lz << 8);
						if (ly >= 1 && last != ly - 1) {
							floors.push_back(key | ((ly - 1) << 4));
						}
						if (last >= 0 && last != ly - 1) {
							roofs.push_back(key | ((last + 1) << 4));
						}
						last = ly;
					}
				}
				if (deco && last >= 0 && last + 1 < size.y) {
					roofs.push_back(lx | (lz << 8) | ((last + 1) << 4));
				}
			}
		}
		if (!floors.empty() || !roofs.empty()) {
			cave_decorate(out, origin, floors, roofs, col_s);
			if (in_hush) {
				hush_decorate(out, origin, floors, roofs, hush_cols);
			}
		}
	}

	static inline double tri(
			const std::vector<float> &v, int nx, int ny, int x, int y, int z, double tx, double ty, double tz) {
		const int i000 = (z * ny + y) * nx + x;
		const int i100 = i000 + 1;
		const int i010 = i000 + nx;
		const int i110 = i010 + 1;
		const int i001 = i000 + nx * ny;
		const int i101 = i001 + 1;
		const int i011 = i001 + nx;
		const int i111 = i011 + 1;
		const double a = lerpf(lerpf(v[i000], v[i100], tx), lerpf(v[i010], v[i110], tx), ty);
		const double b = lerpf(lerpf(v[i001], v[i101], tx), lerpf(v[i011], v[i111], tx), ty);
		return lerpf(a, b, tz);
	}

	// `ravine_in_cell`.
	Ravine ravine_in_cell(int64_t cx, int64_t cz) const {
		Ravine rv;
		const int64_t h = hash3(cx, 61, cz, seed);
		if (static_cast<double>(h % 1000) / 1000.0 >= RAVINE_CHANCE) {
			return rv;
		}
		rv.valid = true;
		rv.ax = static_cast<float>(cx * RAVINE_CELL + (h >> 4) % RAVINE_CELL);
		rv.ay = static_cast<float>(cz * RAVINE_CELL + (h >> 11) % RAVINE_CELL);
		const double ang = static_cast<double>((h >> 18) % 628) / 100.0;
		rv.len = 50.0 + static_cast<double>(hash3(cx, 62, cz, seed) % 40);
		rv.bottom = static_cast<int>(-30 + hash3(cx, 63, cz, seed) % 45);
		rv.tall = static_cast<int>(22 + hash3(cx, 64, cz, seed) % 14);
		rv.dx = static_cast<float>(std::cos(ang));
		rv.dy = static_cast<float>(std::sin(ang));
		rv.phase = static_cast<double>(h % 97) / 10.0;
		return rv;
	}

	// `_carve_ravines`.
	void carve_ravines(VoxelBuffer &out, Vector3i origin, Vector3i size, const std::vector<int> &heights) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const int reach = RAVINE_CELL + 100;
		const int64_t c0x = floori(static_cast<double>(origin.x - reach) / RAVINE_CELL);
		const int64_t c0z = floori(static_cast<double>(origin.z - reach) / RAVINE_CELL);
		const int64_t c1x = floori(static_cast<double>(origin.x + size.x + reach) / RAVINE_CELL);
		const int64_t c1z = floori(static_cast<double>(origin.z + size.z + reach) / RAVINE_CELL);
		for (int64_t cz = c0z; cz <= c1z; ++cz) {
			for (int64_t cx = c0x; cx <= c1x; ++cx) {
				const Ravine rv = ravine_in_cell(cx, cz);
				if (!rv.valid) {
					continue;
				}
				const int bottom = rv.bottom;
				const int top = bottom + rv.tall;
				if (origin.y > top || origin.y + size.y <= bottom) {
					continue;
				}
				// Vector2 arithmetic, in 32-bit floats.
				const float lenf = static_cast<float>(rv.len);
				const float bx = rv.ax + rv.dx * lenf;
				const float by = rv.ay + rv.dy * lenf;
				const float lo_x = static_cast<float>(math::min<double>(rv.ax, bx)) - 8.f;
				const float lo_y = static_cast<float>(math::min<double>(rv.ay, by)) - 8.f;
				const float hi_x = static_cast<float>(math::max<double>(rv.ax, bx)) + 8.f;
				const float hi_y = static_cast<float>(math::max<double>(rv.ay, by)) + 8.f;
				if (hi_x < origin.x || lo_x > origin.x + size.x || hi_y < origin.z || lo_y > origin.z + size.z) {
					continue;
				}
				for (int lz = 0; lz < size.z; ++lz) {
					for (int lx = 0; lx < size.x; ++lx) {
						const float px = static_cast<float>(origin.x + lx) - rv.ax;
						const float py = static_cast<float>(origin.z + lz) - rv.ay;
						const float along = px * rv.dx + py * rv.dy;
						if (along < 0.0 || along > rv.len) {
							continue;
						}
						const double t = static_cast<double>(along) / rv.len;
						const double side = static_cast<double>(rv.dx) * static_cast<double>(py) -
								static_cast<double>(rv.dy) * static_cast<double>(px) - 3.0 * std::sin(t * 5.0 + rv.phase);
						const double w = 1.0 + 3.2 * std::sin(PI * t);
						if (std::abs(side) > w) {
							continue;
						}
						const int col_top = math::min(top, heights[lz * size.x + lx] - 6);
						const double mid = (bottom + col_top) * 0.5;
						const double half = math::max(1.0, (col_top - bottom) * 0.5);
						const int y_end = math::min(col_top, origin.y + size.y - 1);
						for (int y = math::max(bottom, origin.y); y <= y_end; ++y) {
							const double k = (static_cast<double>(y) - mid) / half;
							if (std::abs(side) > w * (1.0 - 0.55 * k * k)) {
								continue;
							}
							const int ly = y - origin.y;
							const int cur = out.get_voxel(lx, ly, lz, ch);
							if (cur == B[B_STONE] || cur == B[B_UNDERROCK] || cur == B[B_DIRT] || cur == B[B_GRAVEL] ||
									cur == B[B_CLAY] || cur == B[B_DESERT_STONE] || cur == B[B_SANDSTONE]) {
								out.set_voxel(y > -52 ? AIR : B[B_LAVA], lx, ly, lz, ch);
							}
						}
					}
				}
			}
		}
	}

	// `_place_stone_blobs`.
	void place_stone_blobs(VoxelBuffer &out, Vector3i origin, Vector3i size) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const int STONE = ids[B_STONE];
		if (out.is_uniform(ch) && out.get_voxel(0, 0, 0, ch) != STONE) {
			return; // all air (or all water): nothing to replace
		}
		const Vector3i c0((origin.x - BLOB_R) >> 4, (origin.y - BLOB_R) >> 4, (origin.z - BLOB_R) >> 4);
		const Vector3i c1((origin.x + size.x + BLOB_R) >> 4, (origin.y + size.y + BLOB_R) >> 4,
				(origin.z + size.z + BLOB_R) >> 4);
		for (int cz = c0.z; cz <= c1.z; ++cz) {
			for (int cy = c0.y; cy <= c1.y; ++cy) {
				for (int cx = c0.x; cx <= c1.x; ++cx) {
					int k = 0;
					for (const StoneBlob &o : stone_blobs) {
						k += 1;
						const int64_t h = hash3(cx, cy, cz, seed + 9001 + k * 37);
						if (h % 100 >= o.chance) {
							continue;
						}
						const int wy = static_cast<int>(cy * 16 + (h >> 8) % 16);
						if (wy < o.y_min || wy > o.y_max) {
							continue;
						}
						const Vector3i ctr(static_cast<int>(cx * 16 + (h >> 12) % 16), wy,
								static_cast<int>(cz * 16 + (h >> 16) % 16));
						const int r = static_cast<int>(3 + (h >> 20) % 4);
						const double r2 = static_cast<double>(r * r);
						const Vector3i lo = math::max(ctr - Vector3i(r, r, r) - origin, Vector3i(0, 0, 0));
						const Vector3i hi = math::min(ctr + Vector3i(r, r, r) - origin, size - Vector3i(1, 1, 1));
						for (int z = lo.z; z <= hi.z; ++z) {
							for (int y = lo.y; y <= hi.y; ++y) {
								for (int x = lo.x; x <= hi.x; ++x) {
									// Vector3 of 32-bit floats, and its length_squared() in 32 bits.
									const float dx = static_cast<float>(x + origin.x - ctr.x);
									const float dy = static_cast<float>(static_cast<double>(y + origin.y - ctr.y) * 1.4);
									const float dz = static_cast<float>(z + origin.z - ctr.z);
									const float len2 = dx * dx + dy * dy + dz * dz;
									const int64_t wob = posmod(static_cast<int64_t>(x + origin.x) * 7 +
													static_cast<int64_t>(y + origin.y) * 13 +
													static_cast<int64_t>(z + origin.z) * 5 + h,
											5);
									if (len2 > r2 - static_cast<double>(wob)) {
										continue;
									}
									if (out.get_voxel(x, y, z, ch) == STONE) {
										out.set_voxel(o.voxel, x, y, z, ch);
									}
								}
							}
						}
					}
				}
			}
		}
	}

	// `_place_ores`.
	void place_ores(VoxelBuffer &out, Vector3i origin, Vector3i size) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const int STONE = ids[B_STONE];
		const int UNDERROCK = ids[B_UNDERROCK];
		const int bx = origin.x >> 4;
		const int by = origin.y >> 4;
		const int bz = origin.z >> 4;
		int k = 0;
		for (const Ore &o : ores) {
			k += 1;
			if (origin.y + size.y < o.y_min || origin.y > o.y_max) {
				continue;
			}
			for (int c = 0; c < o.clusters; ++c) {
				const int64_t hsh = hash3(bx, by, bz, seed + k * 131 + c * 17);
				const int x = static_cast<int>(hsh % 16);
				const int y = static_cast<int>((hsh >> 4) % 16);
				const int z = static_cast<int>((hsh >> 8) % 16);
				if (origin.y + y < o.y_min || origin.y + y > o.y_max) {
					continue;
				}
				for (int n = 0; n < o.size; ++n) {
					const int64_t hh = hash3(static_cast<int64_t>(bx) * 31 + c, static_cast<int64_t>(by) * 17 + n, bz,
							seed + k);
					const int px = math::clamp(static_cast<int>(x + (hh % 3) - 1 + (n % 2)), 0, 15);
					const int py = math::clamp(static_cast<int>(y + ((hh >> 3) % 3) - 1), 0, 15);
					const int pz = math::clamp(static_cast<int>(z + ((hh >> 6) % 3) - 1 + (n / 3) % 2), 0, 15);
					const int cur = out.get_voxel(px, py, pz, ch);
					if (cur == STONE) {
						out.set_voxel(o.voxel, px, py, pz, ch);
					} else if (cur == UNDERROCK && o.under >= 0) {
						out.set_voxel(o.under, px, py, pz, ch);
					}
				}
			}
		}
	}

	// ---------------------------------------------------------------- decoration (worldgen.gd from l.870)

	static inline double hashf(int64_t x, int64_t y, int64_t z, int64_t s) {
		return static_cast<double>(hash3(x, y, z, s) % 100000) / 100000.0;
	}

	inline int64_t pick(const std::vector<int> &list, int64_t h) const {
		return list[h % static_cast<int64_t>(list.size())];
	}

	inline bool ground_ok(int v) const {
		return std::find(ground_ok_ids.begin(), ground_ok_ids.end(), v) != ground_ok_ids.end();
	}

	inline bool is_log(int v) const {
		return std::find(log_ids.begin(), log_ids.end(), v) != log_ids.end();
	}

	inline bool is_replaceable(int v) const {
		return v >= 0 && v < static_cast<int>(replaceable.size()) && replaceable[v] != 0;
	}

	// `WorldGen.biome_climate`.
	static Climate biome_climate(int b) {
		switch (b) {
			case JUNGLE:
				return CL_WARM;
			case DESERT:
			case SAVANNA:
			case REDROCK_MESA:
				return CL_ARID;
			case TUNDRA:
			case CONIFEROUS:
			case MOUNTAINS:
			case FROST_SPIRES:
			case WINDSWEPT_HILLS:
			case OLD_PINEWOOD:
			case SNOWY_PINEWOOD:
				return CL_COLD;
			case SPARSE_JUNGLE:
				return CL_WARM;
			case SWAMP:
			case BEACH:
			case OCEAN:
			case DEEP_OCEAN:
			case MANGROVE_MIRE:
			case FUNGAL_ISLE:
			case RIVER:
				return CL_WET;
			default:
				return CL_TEMPERATE;
		}
	}

	bool near_water(const VoxelBuffer &out, int x, int y, int z) const {
		const int d[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
		for (const auto &o : d) {
			const int px = x + o[0];
			const int pz = z + o[1];
			if (px >= 0 && px < 16 && pz >= 0 && pz < 16 &&
					out.get_voxel(px, y, pz, VoxelBuffer::CHANNEL_TYPE) == ids[B_WATER]) {
				return true;
			}
		}
		return false;
	}

	// `_decorate`.
	void decorate(VoxelBuffer &out, Vector3i origin, Vector3i size, const std::vector<int> &heights,
			const std::vector<int> &biomes) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const std::vector<int> &fls_any = more_flowers ? flowers_more : flowers;
		for (int lz = 0; lz < size.z; ++lz) {
			for (int lx = 0; lx < size.x; ++lx) {
				const int h = heights[lz * size.x + lx];
				const int ly = h + 1 - origin.y;
				if (ly < 0 || ly >= size.y || h < SEA_LEVEL) {
					continue;
				}
				const int ground = ly >= 1 ? static_cast<int>(out.get_voxel(lx, ly - 1, lz, ch)) : -1;
				const int64_t wx = origin.x + lx;
				const int64_t wz = origin.z + lz;
				const double r = hashf(wx, 7, wz, seed);
				const int bi = biomes[lz * size.x + lx];
				int64_t v = AIR;
				switch (bi) {
					case DESERT:
						if (ground == B[B_DESERT_SAND]) {
							if (r < 0.004 && ly + 3 < size.y) {
								const int tall = 1 + static_cast<int>(hash3(wx, 1, wz, seed) % 3);
								out.fill_area(B[B_CACTUS], Vector3i(lx, ly, lz), Vector3i(lx + 1, ly + tall, lz + 1), ch);
							} else if (r < 0.012) {
								v = B[B_DEAD_BUSH];
							}
						}
						break;
					case BEACH:
					case OCEAN:
					case DEEP_OCEAN:
						if (r < 0.02 && ground == B[B_SAND] && near_water(out, lx, ly - 1, lz) && ly + 3 < size.y) {
							out.fill_area(B[B_REEDS], Vector3i(lx, ly, lz),
									Vector3i(lx + 1, ly + 1 + static_cast<int>(hash3(wx, 2, wz, seed) % 3), lz + 1), ch);
						}
						break;
					case SWAMP:
						if (ground == B[B_GRASS]) {
							if (r < 0.25) {
								v = B[B_TALL_GRASS];
							} else if (r < 0.28) {
								v = mushrooms[hash3(wx, 3, wz, seed) % 2];
							}
						}
						break;
					case TUNDRA:
					case MOUNTAINS:
						if (ground == B[B_GRASS] && r < 0.1) {
							v = B[B_TALL_GRASS];
						}
						break;
					case BLOSSOM_GROVE:
					case DAPPLED_FOREST:
						if (ground == B[B_GRASS]) {
							const int litter = bi == BLOSSOM_GROVE ? B[B_BLOSSOM_PETALS] : B[B_LEAF_LITTER];
							if (r < 0.18) {
								v = B[B_TALL_GRASS];
							} else if (r < 0.32) {
								v = litter;
							} else if (r < 0.37) {
								v = pick(flowers, hash3(wx >> 3, 4, wz >> 3, seed));
							}
						}
						break;
					case SHADE_WOOD:
						if (ground == B[B_GRASS]) {
							if (r < 0.12) {
								v = B[B_FERN];
							} else if (r < 0.17) {
								v = mushrooms[hash3(wx, 6, wz, seed) % 2];
							}
						}
						break;
					case FUNGAL_ISLE:
						if (ground == B[B_FUNGAL_TURF] && r < 0.08) {
							v = mushrooms[hash3(wx, 6, wz, seed) % 2];
						}
						break;
					case REDROCK_MESA:
						if (ground == B[B_RED_SAND]) {
							if (r < 0.003 && ly + 3 < size.y) {
								out.fill_area(B[B_CACTUS], Vector3i(lx, ly, lz),
										Vector3i(lx + 1, ly + 1 + static_cast<int>(hash3(wx, 1, wz, seed) % 2), lz + 1),
										ch);
							} else if (r < 0.012) {
								v = B[B_DEAD_BUSH];
							}
						}
						break;
					case MANGROVE_MIRE:
					case FROST_SPIRES:
					case STONY_SHORE:
						break;
					case MEADOW:
					case FLOWER_FIELD:
						if (ground == B[B_GRASS]) {
							const double fl_p = bi == MEADOW ? 0.16 : 0.4;
							if (r < fl_p) {
								v = r < fl_p * 0.7 ? pick(fls_any, hash3(wx >> 2, 4, wz >> 2, seed))
												   : pick(fls_any, hash3(wx, 5, wz, seed));
							} else if (r < fl_p + 0.3) {
								v = B[B_TALL_GRASS];
							}
						}
						break;
					default:
						if (ground == B[B_GRASS]) {
							double grass_p = (bi == GRASSLAND || bi == SAVANNA) ? 0.35 : 0.18;
							if (bi == JUNGLE) {
								grass_p = 0.45;
							}
							if (r < grass_p) {
								v = (bi == CONIFEROUS || bi == JUNGLE || bi == OLD_PINEWOOD || bi == SPARSE_JUNGLE) &&
												r < grass_p * 0.4
										? B[B_FERN]
										: B[B_TALL_GRASS];
							} else if (r < grass_p + 0.03) {
								const int64_t n = static_cast<int64_t>(fls_any.size());
								const int64_t fl = hash3(wx, 4, wz, seed) % n;
								// flower patches: favour one colour per area
								const int64_t patch = hash3(wx >> 4, 5, wz >> 4, seed) % n;
								v = fls_any[fl % 3 != 0 ? patch : fl];
							} else if (r < grass_p + 0.035 && (bi == FOREST || bi == CONIFEROUS || bi == MAPLE_FOREST)) {
								v = mushrooms[hash3(wx, 6, wz, seed) % 2];
							}
						}
						break;
				}
				if (v == AIR && r > 0.997 &&
						(ground == B[B_GRASS] || ground == B[B_SNOWY_GRASS] || ground == B[B_DESERT_SAND])) {
					const Climate cl = biome_climate(bi);
					const int64_t pk = hash3(wx, 8, wz, seed);
					if (r > 0.9988 || wild_berries[cl].empty() || ground == B[B_DESERT_SAND]) {
						v = gardens[cl];
					} else {
						v = pick(wild_berries[cl], pk);
					}
				}
				if (v != AIR && out.get_voxel(lx, ly, lz, ch) == AIR) {
					out.set_voxel(v, lx, ly, lz, ch);
				}
			}
		}
	}

	// ---------------------------------------------------------------- trees

	static double tree_density(int bi) {
		switch (bi) {
			case FOREST:
			case BIRCH_FOREST:
			case MAPLE_FOREST:
				return 0.55;
			case CONIFEROUS:
				return 0.6;
			case JUNGLE:
				return 0.85;
			case SWAMP:
				return 0.2;
			case SAVANNA:
				return 0.06;
			case GRASSLAND:
				return 0.04;
			case TUNDRA:
				return 0.05;
			case MOUNTAINS:
				return 0.08;
			case BLOSSOM_GROVE:
				return 0.3;
			case DAPPLED_FOREST:
				return 0.38;
			case SHADE_WOOD:
				return 0.9;
			case MANGROVE_MIRE:
				return 0.45;
			case FUNGAL_ISLE:
				return 0.1;
			case FROST_SPIRES:
				return 0.16;
			case MEADOW:
				return 0.015;
			case FLOWER_FIELD:
				return 0.03;
			case WINDSWEPT_HILLS:
				return 0.1;
			case OLD_PINEWOOD:
				return 0.75;
			case SNOWY_PINEWOOD:
				return 0.45;
			case SPARSE_JUNGLE:
				return 0.25;
			default:
				return 0.0;
		}
	}

	static TreeKind tree_kind(int bi, double r) {
		switch (bi) {
			case BIRCH_FOREST:
				return r < 0.8 ? T_BIRCH : T_OAK;
			case CONIFEROUS:
			case TUNDRA:
			case MOUNTAINS:
			case OLD_PINEWOOD:
			case SNOWY_PINEWOOD:
				return T_PINE;
			case WINDSWEPT_HILLS:
				return r < 0.6 ? T_PINE : T_OAK;
			case SPARSE_JUNGLE:
				return r < 0.6 ? T_JUNGLE : T_OAK;
			case MEADOW:
			case FLOWER_FIELD:
				return r < 0.4 ? T_BIRCH : T_OAK;
			case JUNGLE:
				return T_JUNGLE;
			case SAVANNA:
				return T_ACACIA;
			case MAPLE_FOREST:
				return r < 0.7 ? T_MAPLE : T_BIRCH;
			case FOREST:
				return r < 0.75 ? T_OAK : T_BIRCH;
			case BLOSSOM_GROVE:
				return r < 0.85 ? T_BLOSSOM : T_BIRCH;
			case DAPPLED_FOREST:
				return r < 0.6 ? T_POPLAR : (r < 0.8 ? T_BIRCH : T_OAK);
			case SHADE_WOOD:
				return r < 0.8 ? T_DUSK : (r < 0.9 ? T_BROWN_CAP : T_RED_CAP);
			case MANGROVE_MIRE:
				return T_MANGROVE;
			case FUNGAL_ISLE:
				return r < 0.55 ? T_BROWN_CAP : T_RED_CAP;
			case FROST_SPIRES:
				return T_ICE_SPIKE;
			default:
				return T_OAK;
		}
	}

	// `kind_extra_height`.
	static int kind_extra_height(TreeKind kind, int64_t r) {
		switch (kind) {
			case T_POPLAR:
				return static_cast<int>(4 + r % 3);
			case T_DUSK:
				return static_cast<int>(1 + r % 2);
			case T_EMBER:
			case T_GLOOM:
				return static_cast<int>(r % 4);
			case T_MANGROVE:
				return static_cast<int>(2 + r % 2);
			case T_ICE_SPIKE:
				return static_cast<int>(3 + r % 6 + (r % 7 == 0 ? 10 : 0));
			case T_BROWN_CAP:
			case T_RED_CAP:
				return static_cast<int>(r % 2);
			default:
				return 0;
		}
	}

	// The tree descriptor of `tree_in_cell`.
	struct Tree {
		int x, y, z;
		TreeKind kind;
		int height;
		int pod; // the fruit's stage-0 pod voxel; -1 without fruit (or a fruit with no pod)
		bool fruit;
	};

	bool tree_in_cell(int64_t cx, int64_t cz, Tree &t) const {
		const int64_t hsh = hash3(cx, 11, cz, seed);
		const int64_t x = cx * TREE_CELL + hsh % TREE_CELL;
		const int64_t z = cz * TREE_CELL + (hsh >> 5) % TREE_CELL;
		const int h = height_at(x, z);
		if (h < SEA_LEVEL + 1 && !(new_biomes && h >= SEA_LEVEL - 3)) {
			return false;
		}
		const int bi = biome_at(x, z, h);
		if (h < SEA_LEVEL + 1 && bi != MANGROVE_MIRE) {
			return false;
		}
		if (hashf(cx, 12, cz, seed) >= tree_density(bi)) {
			return false;
		}
		if (bi == MOUNTAINS && h > 82 + peak_lift()) {
			return false;
		}
		if (hamlets && blocks_tree(x, z)) {
			return false; // hamlets are cleared land
		}
		const TreeKind kind = tree_kind(bi, hashf(cx, 13, cz, seed));
		int height = static_cast<int>(4 + hash3(cx, 14, cz, seed) % 3);
		if (kind == T_PINE) {
			height += 2;
		}
		if (kind == T_JUNGLE) {
			height += static_cast<int>(4 + hash3(cx, 15, cz, seed) % 5);
		}
		if (bi == OLD_PINEWOOD && kind == T_PINE) {
			height += static_cast<int>(5 + hash3(cx, 18, cz, seed) % 4);
		}
		height += kind_extra_height(kind, hash3(cx, 15, cz, seed));
		t = Tree{ static_cast<int>(x), h + 1, static_cast<int>(z), kind, height, -1, false };
		if (kind == T_ICE_SPIKE || kind == T_BROWN_CAP || kind == T_RED_CAP) {
			return true;
		}
		const std::vector<int> &own = fruit_pods[kind][biome_climate(bi)];
		const bool cold = cold_fruit && bi == MAPLE_FOREST;
		const size_t n = own.size() + (cold ? fruit_pods[kind][CL_COLD].size() : 0);
		if (n > 0 && hashf(cx, 16, cz, seed) < 0.12) {
			const size_t i = static_cast<size_t>(hash3(cx, 17, cz, seed) % static_cast<int64_t>(n));
			t.fruit = true;
			t.pod = i < own.size() ? own[i] : fruit_pods[kind][CL_COLD][i - own.size()];
			t.height = height + 2;
		}
		return true;
	}

	void place_trees(VoxelBuffer &out, Vector3i origin, Vector3i size) const {
		const int64_t c0x = floori(static_cast<double>(origin.x - 4) / TREE_CELL);
		const int64_t c1x = floori(static_cast<double>(origin.x + size.x + 4) / TREE_CELL);
		const int64_t c0z = floori(static_cast<double>(origin.z - 4) / TREE_CELL);
		const int64_t c1z = floori(static_cast<double>(origin.z + size.z + 4) / TREE_CELL);
		for (int64_t cz = c0z; cz <= c1z; ++cz) {
			for (int64_t cx = c0x; cx <= c1x; ++cx) {
				Tree t;
				if (tree_in_cell(cx, cz, t)) {
					stamp_tree(out, origin, t);
				}
			}
		}
	}

	// `stamp_tree` with from_gen.
	void stamp_tree(VoxelBuffer &out, Vector3i origin, const Tree &t) const {
		const Vector3i size = out.get_size();
		const int bx = t.x - origin.x;
		const int by = t.y - origin.y;
		const int bz = t.z - origin.z;
		if (by - 1 >= 0 && by - 1 < size.y && bx >= 0 && bx < size.x && bz >= 0 && bz < size.z) {
			if (!ground_ok(out.get_voxel(bx, by - 1, bz, VoxelBuffer::CHANNEL_TYPE))) {
				return;
			}
		}
		const TreeKind kind = t.kind;
		const int hgt = t.height;
		const int64_t seedh = hash3(t.x, t.y, t.z, seed);
		if (kind >= T_WOOD_COUNT) {
			stamp_other(out, bx, by, bz, kind, hgt, seedh);
			return;
		}
		const int logv = logs[kind];
		const int leafv = leaves[kind];
		if (kind == T_POPLAR || kind == T_BLOSSOM || kind == T_MANGROVE || kind == T_DUSK) {
			stamp_new_tree(out, bx, by, bz, kind, hgt, logv, leafv, seedh, t.y);
			return;
		}
		if (kind == T_EMBER || kind == T_GLOOM) {
			stamp_fungus(out, bx, by, bz, hgt, logv, leafv, seedh);
			return;
		}
		switch (kind) {
			case T_PINE:
				for (int ly = 2; ly < hgt + 2; ++ly) {
					int rad = math::max(0, (hgt + 1 - ly) / 2);
					if (ly == hgt + 1) {
						rad = 0;
					}
					if (ly % 2 == 1 && rad > 1) {
						rad -= 1;
					}
					leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, false);
				}
				break;
			case T_ACACIA:
				leaf_disc(out, bx + 1, by + hgt, bz + 1, 3, leafv, seedh, true);
				leaf_disc(out, bx + 1, by + hgt + 1, bz + 1, 2, leafv, seedh, true);
				break;
			case T_JUNGLE:
				for (int ly = hgt - 3; ly < hgt + 1; ++ly) {
					leaf_disc(out, bx, by + ly, bz, ly < hgt - 1 ? 3 : 2, leafv, seedh, true);
				}
				leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false);
				break;
			default:
				for (int ly = hgt - 3; ly < hgt + 1; ++ly) {
					leaf_disc(out, bx, by + ly, bz, ly < hgt - 1 ? 2 : 1, leafv, seedh, true);
				}
				leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false);
				break;
		}
		// trunk (overrides leaves)
		for (int ly = 0; ly < hgt + (kind == T_PINE ? 1 : 0); ++ly) {
			int tx = bx;
			int tz = bz;
			if (kind == T_ACACIA && ly >= hgt - 2) {
				tx += 1;
				tz += 1;
			}
			set_if(out, tx, by + ly, tz, logv, true);
		}
		if (t.fruit && t.pod >= 0) {
			hang_fruit(out, bx, by, bz, hgt, leafv, t.pod, seedh, true);
		}
	}

	void stamp_new_tree(VoxelBuffer &out, int bx, int by, int bz, TreeKind kind, int hgt, int logv, int leafv,
			int64_t seedh, int wy) const {
		switch (kind) {
			case T_POPLAR:
				for (int ly = 2; ly < hgt + 1; ++ly) {
					leaf_disc(out, bx, by + ly, bz, ly < hgt - 1 ? 1 : 0, leafv, seedh, false);
					if (ly > 3 && ly < hgt - 2 && ((seedh >> (ly & 15)) & 1)) {
						leaf_disc(out, bx, by + ly, bz, 2, leafv, seedh, true);
					}
				}
				leaf_disc(out, bx, by + hgt + 1, bz, 0, leafv, seedh, false);
				for (int ly = 0; ly < hgt; ++ly) {
					set_if(out, bx, by + ly, bz, logv, true);
				}
				break;
			case T_BLOSSOM: {
				const int dx = (seedh & 1) ? 1 : -1;
				const int dz = (seedh & 2) ? 1 : -1;
				for (int ly = hgt - 2; ly < hgt; ++ly) {
					leaf_disc(out, bx, by + ly, bz, 3, leafv, seedh, true);
				}
				leaf_disc(out, bx, by + hgt, bz, 2, leafv, seedh, true);
				for (int ly = 0; ly < hgt - 1; ++ly) {
					set_if(out, bx, by + ly, bz, logv, true);
				}
				set_if(out, bx + dx, by + hgt - 2, bz, logv, true); // forks
				set_if(out, bx, by + hgt - 2, bz + dz, logv, true);
			} break;
			case T_MANGROVE: {
				// Godot's clampi
				int lift = SEA_LEVEL + 2 - wy;
				lift = lift < 3 ? 3 : (lift > hgt - 3 ? hgt - 3 : lift);
				for (int ly = hgt - 2; ly < hgt + 1; ++ly) {
					leaf_disc(out, bx, by + ly, bz, ly < hgt ? 2 : 1, leafv, seedh, true);
				}
				leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false);
				for (int ly = lift - 1; ly < hgt; ++ly) {
					set_if(out, bx, by + ly, bz, logv, true);
				}
				const int d[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
				for (const auto &o : d) {
					// an arch: out one and down to two out, then on down to the bed
					root(out, bx + o[0], by + lift - 1, bz + o[1]);
					root(out, bx + o[0], by + lift - 2, bz + o[1]);
					for (int y = lift - 2; y > -5; --y) {
						if (!root(out, bx + o[0] * 2, by + y, bz + o[1] * 2)) {
							break;
						}
					}
				}
			} break;
			case T_DUSK: {
				for (int ly = hgt - 3; ly < hgt + 1; ++ly) {
					const int rad = ly < hgt - 1 ? 3 : 2;
					leaf_disc(out, bx, by + ly, bz, rad, leafv, seedh, true);
					leaf_disc(out, bx + 1, by + ly, bz + 1, rad, leafv, seedh, true);
				}
				leaf_disc(out, bx, by + hgt + 1, bz, 1, leafv, seedh, false);
				const int o[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
				for (int ly = 0; ly < hgt; ++ly) {
					for (const auto &p : o) {
						set_if(out, bx + p[0], by + ly, bz + p[1], logv, true);
					}
				}
			} break;
			default:
				break;
		}
	}

	// `_root`: a mangrove root voxel (it may stand in water); false once it meets solid ground.
	bool root(VoxelBuffer &out, int x, int y, int z) const {
		const Vector3i s = out.get_size();
		if (x < 0 || y < 0 || z < 0 || x >= s.x || y >= s.y || z >= s.z) {
			return y >= s.y; // above this buffer: keep going down
		}
		const int cur = out.get_voxel(x, y, z, VoxelBuffer::CHANNEL_TYPE);
		if (cur == AIR || cur == ids[B_WATER] || cur == ids[B_TALL_GRASS] || cur == leaves[T_MANGROVE]) {
			out.set_voxel(ids[B_MANGROVE_ROOTS], x, y, z, VoxelBuffer::CHANNEL_TYPE);
			return true;
		}
		return false;
	}

	// `_stamp_other`: ice spikes and giant mushrooms.
	void stamp_other(VoxelBuffer &out, int bx, int by, int bz, TreeKind kind, int hgt, int64_t seedh) const {
		switch (kind) {
			case T_ICE_SPIKE: {
				const int base_r = hgt > 9 ? 2 : 1;
				for (int ly = -1; ly < hgt; ++ly) {
					const int rad = ly < hgt / 3 ? base_r : (ly < hgt * 2 / 3 ? 1 : 0);
					const int v = (hgt > 12 && ly < hgt / 2 && rad == 0) ? ids[B_BLUE_ICE] : ids[B_PACKED_ICE];
					for (int dz = -rad; dz <= rad; ++dz) {
						for (int dx = -rad; dx <= rad; ++dx) {
							const int m = std::abs(dx) + std::abs(dz);
							if (m <= rad) {
								set_if(out, bx + dx, by + ly, bz + dz, v, ly < 1 || m == 0);
							}
						}
					}
				}
			} break;
			case T_BROWN_CAP:
				for (int ly = 0; ly < hgt; ++ly) {
					set_if(out, bx, by + ly, bz, ids[B_MUSHROOM_STEM], true);
				}
				leaf_disc(out, bx, by + hgt, bz, 3, ids[B_BROWN_MUSHROOM_CAP], seedh, true);
				break;
			case T_RED_CAP: {
				const int red = ids[B_RED_MUSHROOM_CAP];
				for (int ly = 0; ly < hgt; ++ly) {
					set_if(out, bx, by + ly, bz, ids[B_MUSHROOM_STEM], true);
				}
				for (int ly = hgt - 2; ly < hgt; ++ly) {
					for (int dz = -2; dz < 3; ++dz) {
						for (int dx = -2; dx < 3; ++dx) {
							if (std::abs(dx) == 2 || std::abs(dz) == 2) {
								if (!(std::abs(dx) == 2 && std::abs(dz) == 2)) {
									set_if(out, bx + dx, by + ly, bz + dz, red, false);
								}
							}
						}
					}
				}
				leaf_disc(out, bx, by + hgt, bz, 1, red, seedh, false);
				leaf_disc(out, bx, by + hgt, bz, 2, red, seedh, true);
			} break;
			default:
				break;
		}
	}

	// `_hang_fruit`: fruit pods under the lowest leaves of some canopy columns.
	void hang_fruit(VoxelBuffer &out, int bx, int by, int bz, int hgt, int leafv, int pod, int64_t seedh,
			bool ripe_mix) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const Vector3i s = out.get_size();
		for (int dz = -3; dz < 4; ++dz) {
			for (int dx = -3; dx < 4; ++dx) {
				if (dx == 0 && dz == 0) {
					continue;
				}
				const int64_t hh = (seedh * 31 + (dx + 4) * 7 + (dz + 4) * 131) & 0xFFFF;
				if (hh % 100 >= 35) {
					continue;
				}
				const int x = bx + dx;
				const int z = bz + dz;
				if (x < 0 || z < 0 || x >= s.x || z >= s.z) {
					continue;
				}
				for (int ly = 3; ly < hgt + 3; ++ly) {
					const int y = by + ly;
					if (y < 1 || y >= s.y) {
						continue;
					}
					if (static_cast<int>(out.get_voxel(x, y, z, ch)) == leafv) {
						if (out.get_voxel(x, y - 1, z, ch) == AIR) {
							out.set_voxel(pod + (ripe_mix ? static_cast<int>(hh % 3) : 0), x, y - 1, z, ch);
						}
						break;
					}
				}
			}
		}
	}

	void leaf_disc(VoxelBuffer &out, int cx, int y, int cz, int rad, int v, int64_t seedh, bool round_corners) const {
		if (y < 0 || y >= out.get_size().y) {
			return;
		}
		for (int dz = -rad; dz <= rad; ++dz) {
			for (int dx = -rad; dx <= rad; ++dx) {
				if (round_corners && rad > 1 && std::abs(dx) == rad && std::abs(dz) == rad) {
					if ((seedh >> ((dx + dz + 8) & 15)) & 1) {
						continue;
					}
				}
				set_if(out, cx + dx, y, cz + dz, v, false);
			}
		}
	}

	// `_stamp_fungus`: a giant Cinder fungus.
	void stamp_fungus(VoxelBuffer &out, int bx, int by, int bz, int hgt, int logv, int leafv, int64_t seedh) const {
		for (int ly = 0; ly < hgt; ++ly) {
			set_if(out, bx, by + ly, bz, logv, true);
		}
		for (int dz = -2; dz < 3; ++dz) {
			for (int dx = -2; dx < 3; ++dx) {
				const int d = dx * dx + dz * dz;
				if (d > 5) {
					continue;
				}
				set_if(out, bx + dx, by + hgt, bz + dz, leafv, false);
				if (d >= 4 && ((seedh >> ((dx + 2) * 5 + dz + 2)) & 1) == 1) {
					set_if(out, bx + dx, by + hgt - 1, bz + dz, leafv, false);
				}
				if (d <= 2) {
					set_if(out, bx + dx, by + hgt + 1, bz + dz, leafv, false);
				}
			}
		}
	}

	void set_if(VoxelBuffer &out, int x, int y, int z, int v, bool force) const {
		const Vector3i s = out.get_size();
		if (x < 0 || y < 0 || z < 0 || x >= s.x || y >= s.y || z >= s.z) {
			return;
		}
		const int cur = out.get_voxel(x, y, z, VoxelBuffer::CHANNEL_TYPE);
		if (cur == AIR || (force && cur != ids[B_BEDROCK] && cur != ids[B_WATER] && !is_log(cur)) ||
				cur == ids[B_TALL_GRASS] || cur == ids[B_FERN]) {
			out.set_voxel(v, x, y, z, VoxelBuffer::CHANNEL_TYPE);
		}
	}

	// ---------------------------------------------------------------- cave biomes (cave_gen.gd, hush_gen.gd)

	static constexpr double MOSS_S = 0.38;
	static constexpr double SULFUR_S = 0.07;
	static constexpr int MOSS_FLOOR = -40;
	static constexpr int SPIRE_FLOOR = -56;
	static constexpr int SULFUR_TOP = -20;
	static constexpr int GEODE_TOP = 0;
	static constexpr int GEODE_CELL = 48;
	static constexpr double GEODE_CHANCE = 0.4;
	static constexpr int GEODE_Y_MIN = -52;
	static constexpr int GEODE_Y_MAX = -14;
	static constexpr int HUSH_TOP = -32;
	static constexpr double HUSH_S = 0.38;
	static constexpr double HUSH_NEUTRAL = 0.2;
	static constexpr int PALE_CELL = 40;
	static constexpr double PALE_CHANCE = 0.5;
	static constexpr int PALE_R = 9;
	static constexpr double LISTENER_CHANCE = 0.035;
	static constexpr double WAILER_CHANCE = 0.006;
	static constexpr double HEART_CHANCE = 0.003;

	enum CaveKind { CK_NONE, CK_MOSSDEEP, CK_SPIRE, CK_SULFUR };

	static bool column_has_biome(double s) {
		return std::abs(s) > MOSS_S || std::abs(s) < SULFUR_S;
	}

	static CaveKind cave_kind_at(double s, int wy) {
		if (s > MOSS_S && wy > MOSS_FLOOR) {
			return CK_MOSSDEEP;
		}
		if (s < -MOSS_S && wy > SPIRE_FLOOR) {
			return CK_SPIRE;
		}
		if (std::abs(s) < SULFUR_S && wy < SULFUR_TOP) {
			return CK_SULFUR;
		}
		return CK_NONE;
	}

	inline bool cave_rock(int v) const {
		return v == ids[B_STONE] || v == ids[B_UNDERROCK] || v == ids[B_DIRT] || v == ids[B_GRAVEL];
	}

	inline bool is_hush_col(int64_t x, int64_t z) const {
		return noise(n_hush, x, z) > HUSH_S;
	}

	// `CaveGen.decorate`. Keys: lx | ly << 4 | lz << 8.
	void cave_decorate(VoxelBuffer &out, Vector3i origin, const std::vector<int> &floors, const std::vector<int> &roofs,
			const std::vector<float> &col_s) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const int sy = out.get_size().y;
		for (const int key : floors) {
			const int lx = key & 15;
			const int ly = (key >> 4) & 15;
			const int lz = key >> 8;
			const int wy = origin.y + ly;
			const CaveKind kind = cave_kind_at(col_s[lz * 16 + lx], wy);
			if (kind == CK_NONE || !cave_rock(out.get_voxel(lx, ly, lz, ch))) {
				continue;
			}
			const int64_t wx = origin.x + lx;
			const int64_t wz = origin.z + lz;
			const double r = hashf(wx, wy, wz, seed + 41);
			const bool up_ok = ly + 1 < sy && out.get_voxel(lx, ly + 1, lz, ch) == AIR;
			switch (kind) {
				case CK_MOSSDEEP:
					// clay pools in patches about 5 blocks across, moss everywhere else
					if (ly >= 1 &&
							hash3(floori(static_cast<double>(wx) / 5.0), wy, floori(static_cast<double>(wz) / 5.0),
									seed + 43) % 5 ==
									0 &&
							cave_rock(out.get_voxel(lx, ly - 1, lz, ch))) {
						out.set_voxel(B[B_WATER], lx, ly, lz, ch);
						out.set_voxel(B[B_CLAY], lx, ly - 1, lz, ch);
					} else {
						out.set_voxel(B[B_MOSS_BLOCK], lx, ly, lz, ch);
						if (up_ok && r < 0.22) {
							out.set_voxel(r < 0.08 ? B[B_MOSS_CARPET] : B[B_TALL_GRASS], lx, ly + 1, lz, ch);
						}
					}
					break;
				case CK_SPIRE:
					out.set_voxel(B[B_SPIRE_STONE], lx, ly, lz, ch);
					if (up_ok && r < 0.14) {
						out.set_voxel(B[B_SPIRE], lx, ly + 1, lz, ch);
					}
					break;
				case CK_SULFUR: {
					const bool cin = hash3(wx >> 2, wy >> 2, wz >> 2, seed + 47) % 3 == 0;
					out.set_voxel(cin ? B[B_CINNABAR] : B[B_SULFUR_ROCK], lx, ly, lz, ch);
					if (up_ok && r < 0.1) {
						out.set_voxel(B[B_SULFUR_SPIKE], lx, ly + 1, lz, ch);
					}
				} break;
				default:
					break;
			}
		}
		for (const int key : roofs) {
			const int lx = key & 15;
			const int ly = (key >> 4) & 15;
			const int lz = key >> 8;
			const int wy = origin.y + ly;
			const CaveKind kind = cave_kind_at(col_s[lz * 16 + lx], wy);
			if (kind == CK_NONE || !cave_rock(out.get_voxel(lx, ly, lz, ch))) {
				continue;
			}
			const int64_t wx = origin.x + lx;
			const int64_t wz = origin.z + lz;
			const int64_t hh = hash3(wx, wy, wz, seed + 53);
			const double r = static_cast<double>(hh % 1000) / 1000.0;
			switch (kind) {
				case CK_MOSSDEEP:
					out.set_voxel(B[B_MOSS_BLOCK], lx, ly, lz, ch);
					if (r < 0.2) { // glow vines 1-4 long, some with berries at the tip
						const int n = static_cast<int>(1 + (hh >> 10) % 4);
						for (int i = 1; i <= n; ++i) {
							if (ly - i < 0 || out.get_voxel(lx, ly - i, lz, ch) != AIR) {
								break;
							}
							const bool tip = i == n || ly - i - 1 < 0 || out.get_voxel(lx, ly - i - 1, lz, ch) != AIR;
							out.set_voxel(tip && ((hh >> 14) & 1) ? B[B_GLOW_VINE_BERRIES] : B[B_GLOW_VINE], lx, ly - i,
									lz, ch);
						}
					}
					break;
				case CK_SPIRE:
					out.set_voxel(B[B_SPIRE_STONE], lx, ly, lz, ch);
					if (r < 0.18) {
						const int n = static_cast<int>(2 + (hh >> 10) % 2);
						for (int i = 1; i < n; ++i) {
							if (ly - i < 0 || out.get_voxel(lx, ly - i, lz, ch) != AIR) {
								break;
							}
							out.set_voxel(B[B_HANGING_SPIRE], lx, ly - i, lz, ch);
						}
					}
					break;
				case CK_SULFUR:
					out.set_voxel(B[B_SULFUR_ROCK], lx, ly, lz, ch);
					break;
				default:
					break;
			}
		}
	}

	inline bool hush_ground(int v) const {
		return v != AIR && v != ids[B_WATER] && v != ids[B_LAVA] && v != ids[B_BEDROCK];
	}

	// `HushGen.decorate`.
	void hush_decorate(VoxelBuffer &out, Vector3i origin, const std::vector<int> &floors, const std::vector<int> &roofs,
			const std::vector<uint8_t> &cols) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const int sy = out.get_size().y;
		const int sx = out.get_size().x;
		for (const int key : floors) {
			const int lx = key & 15;
			const int ly = (key >> 4) & 15;
			const int lz = key >> 8;
			if (cols[lz * sx + lx] == 0 || origin.y + ly >= HUSH_TOP || !hush_ground(out.get_voxel(lx, ly, lz, ch))) {
				continue;
			}
			const double r = hashf(origin.x + lx, origin.y + ly, origin.z + lz, seed + 147);
			const bool up_ok = ly + 1 < sy && out.get_voxel(lx, ly + 1, lz, ch) == AIR;
			if (up_ok && r < HEART_CHANCE) {
				out.set_voxel(B[B_HUSH_HEART], lx, ly, lz, ch);
				continue;
			}
			out.set_voxel(B[B_HUSHMOSS], lx, ly, lz, ch);
			if (!up_ok) {
				continue;
			}
			if (r < HEART_CHANCE + WAILER_CHANCE) {
				out.set_voxel(B[B_WAILER], lx, ly + 1, lz, ch);
			} else if (r < HEART_CHANCE + WAILER_CHANCE + LISTENER_CHANCE) {
				out.set_voxel(B[B_LISTENER], lx, ly + 1, lz, ch);
			}
		}
		for (const int key : roofs) {
			const int lx = key & 15;
			const int ly = (key >> 4) & 15;
			const int lz = key >> 8;
			if (cols[lz * sx + lx] == 0 || origin.y + ly >= HUSH_TOP || !hush_ground(out.get_voxel(lx, ly, lz, ch))) {
				continue;
			}
			out.set_voxel(B[B_HUSHMOSS], lx, ly, lz, ch);
		}
	}

	// `CaveGen.geodes`: the parts of Chime Geodes that fall in this block.
	void geodes(VoxelBuffer &out, Vector3i origin, Vector3i size) const {
		if (origin.y + size.y <= GEODE_Y_MIN - 7 || origin.y > GEODE_Y_MAX + 7) {
			return;
		}
		const int64_t c0x = floori(static_cast<double>(origin.x - 8) / GEODE_CELL);
		const int64_t c1x = floori(static_cast<double>(origin.x + size.x + 8) / GEODE_CELL);
		const int64_t c0z = floori(static_cast<double>(origin.z - 8) / GEODE_CELL);
		const int64_t c1z = floori(static_cast<double>(origin.z + size.z + 8) / GEODE_CELL);
		for (int64_t cz = c0z; cz <= c1z; ++cz) {
			for (int64_t cx = c0x; cx <= c1x; ++cx) {
				if (hashf(cx, 77, cz, seed) >= GEODE_CHANCE) {
					continue;
				}
				const int64_t h = hash3(cx, 78, cz, seed);
				const Vector3i c(static_cast<int>(cx * GEODE_CELL + 8 + h % (GEODE_CELL - 16)),
						static_cast<int>(GEODE_Y_MIN + (h >> 6) % (GEODE_Y_MAX - GEODE_Y_MIN)),
						static_cast<int>(cz * GEODE_CELL + 8 + (h >> 13) % (GEODE_CELL - 16)));
				const double rad = 4.5 + static_cast<double>((h >> 20) % 3) * 0.5;
				const int ri = static_cast<int>(std::ceil(rad + 0.5));
				const Vector3i lo = math::clamp(c - Vector3i(ri, ri, ri) - origin, Vector3i(), size);
				const Vector3i hi = math::clamp(c + Vector3i(ri + 1, ri + 1, ri + 1) - origin, Vector3i(), size);
				if (lo.x >= hi.x || lo.y >= hi.y || lo.z >= hi.z) {
					continue;
				}
				if (height_at(c.x, c.z) < c.y + ri + 5) {
					continue; // too near the surface or the sea floor
				}
				geode_shell(out, origin, c, rad, lo, hi);
			}
		}
	}

	static inline int signi(int v) {
		return v > 0 ? 1 : (v < 0 ? -1 : 0);
	}

	void geode_shell(VoxelBuffer &out, Vector3i origin, Vector3i c, double rad, Vector3i lo, Vector3i hi) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const double r_air = (rad - 2.2) * (rad - 2.2);
		const double r_lin = (rad - 1.2) * (rad - 1.2);
		const double r_rind = (rad - 0.4) * (rad - 0.4);
		const double r_out = (rad + 0.5) * (rad + 0.5);
		std::vector<Vector3i> buds;
		for (int ly = lo.y; ly < hi.y; ++ly) {
			for (int lz = lo.z; lz < hi.z; ++lz) {
				for (int lx = lo.x; lx < hi.x; ++lx) {
					const Vector3i d = Vector3i(lx, ly, lz) + origin - c;
					const double d2 = static_cast<double>(d.x * d.x + d.y * d.y + d.z * d.z);
					if (d2 > r_out) {
						continue;
					}
					if (out.get_voxel(lx, ly, lz, ch) == static_cast<uint64_t>(B[B_BEDROCK])) {
						continue;
					}
					int v = B[B_GEODE_CRUST];
					if (d2 < r_air) {
						v = AIR;
					} else if (d2 < r_lin) {
						const Vector3i w = origin + Vector3i(lx, ly, lz);
						if (hash3(w.x, w.y, w.z, seed + 91) % 8 == 0) {
							v = B[B_BUDDING_CHIME];
							buds.push_back(Vector3i(lx, ly, lz));
						} else {
							v = B[B_CHIME_CRYSTAL];
						}
					} else if (d2 < r_rind) {
						v = B[B_GEODE_RIND];
					}
					out.set_voxel(v, lx, ly, lz, ch);
				}
			}
		}
		// A bud or a cluster on the inner face of each budding block (towards the middle), where that is in this block.
		const Vector3i s = out.get_size();
		for (const Vector3i &b : buds) {
			const Vector3i d = c - (b + origin);
			Vector3i step(signi(d.x), 0, 0);
			if (std::abs(d.y) >= std::abs(d.x) && std::abs(d.y) >= std::abs(d.z)) {
				step = Vector3i(0, signi(d.y), 0);
			} else if (std::abs(d.z) >= std::abs(d.x)) {
				step = Vector3i(0, 0, signi(d.z));
			}
			const Vector3i p = b + step;
			if (p.x < 0 || p.y < 0 || p.z < 0 || p.x >= s.x || p.y >= s.y || p.z >= s.z ||
					out.get_voxel(p.x, p.y, p.z, ch) != AIR) {
				continue;
			}
			const Vector3i w = origin + b;
			out.set_voxel(hash3(w.x, w.y, w.z, seed + 93) % 3 ? B[B_CHIME_CLUSTER] : B[B_CHIME_BUD], p.x, p.y, p.z, ch);
		}
	}

	// ---------------------------------------------------------------- Pale Hollows (hush_gen.gd)

	bool pale_heart_in_cell(int64_t cx, int64_t cz, Vector3i &hp) const {
		if (hashf(cx, 147, cz, seed) >= PALE_CHANCE) {
			return false;
		}
		const int64_t h = hash3(cx, 148, cz, seed);
		const int x = static_cast<int>(cx * PALE_CELL + 8 + h % (PALE_CELL - 16));
		const int z = static_cast<int>(cz * PALE_CELL + 8 + (h >> 8) % (PALE_CELL - 16));
		const int g = height_at(x, z);
		if (g <= SEA_LEVEL + 1 || biome_at(x, z, g) != SHADE_WOOD) {
			return false;
		}
		hp = Vector3i(x, g + 3, z);
		return true;
	}

	void pale(VoxelBuffer &out, Vector3i origin, Vector3i size) const {
		const int reach = PALE_R + 1;
		const int64_t c0x = floori(static_cast<double>(origin.x - reach) / PALE_CELL);
		const int64_t c1x = floori(static_cast<double>(origin.x + size.x + reach) / PALE_CELL);
		const int64_t c0z = floori(static_cast<double>(origin.z - reach) / PALE_CELL);
		const int64_t c1z = floori(static_cast<double>(origin.z + size.z + reach) / PALE_CELL);
		for (int64_t cz = c0z; cz <= c1z; ++cz) {
			for (int64_t cx = c0x; cx <= c1x; ++cx) {
				Vector3i hp;
				if (!pale_heart_in_cell(cx, cz, hp)) {
					continue;
				}
				pale_ground(out, origin, size, hp);
				pale_tree(out, origin, size, hp);
			}
		}
	}

	void pale_ground(VoxelBuffer &out, Vector3i origin, Vector3i size, Vector3i hp) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const int litter = ids[B_LEAF_LITTER];
		for (int dz = -PALE_R; dz <= PALE_R; ++dz) {
			for (int dx = -PALE_R; dx <= PALE_R; ++dx) {
				if (dx * dx + dz * dz > PALE_R * PALE_R) {
					continue;
				}
				const int x = hp.x + dx;
				const int z = hp.z + dz;
				if (x < origin.x || z < origin.z || x >= origin.x + size.x || z >= origin.z + size.z) {
					continue;
				}
				const int y = height_at(x, z) - origin.y;
				if (y < 0 || y >= size.y) {
					continue;
				}
				const int v = out.get_voxel(x - origin.x, y, z - origin.z, ch);
				if (v == ids[B_GRASS] || v == ids[B_DIRT] || v == litter) {
					out.set_voxel(ids[B_PALE_MOSS], x - origin.x, y, z - origin.z, ch);
					if (y + 1 < size.y && static_cast<int>(out.get_voxel(x - origin.x, y + 1, z - origin.z, ch)) == litter) {
						out.set_voxel(AIR, x - origin.x, y + 1, z - origin.z, ch);
					}
				}
			}
		}
	}

	static void put(VoxelBuffer &out, Vector3i origin, Vector3i size, Vector3i w, int v, bool only_air) {
		const Vector3i l = w - origin;
		if (l.x < 0 || l.y < 0 || l.z < 0 || l.x >= size.x || l.y >= size.y || l.z >= size.z) {
			return;
		}
		if (only_air && out.get_voxel(l.x, l.y, l.z, VoxelBuffer::CHANNEL_TYPE) != AIR) {
			return;
		}
		out.set_voxel(v, l.x, l.y, l.z, VoxelBuffer::CHANNEL_TYPE);
	}

	void pale_tree(VoxelBuffer &out, Vector3i origin, Vector3i size, Vector3i hp) const {
		const int ground = hp.y - 3;
		for (int y = ground + 1; y < ground + 8; ++y) {
			put(out, origin, size, Vector3i(hp.x, y, hp.z), y == hp.y ? ids[B_STILLWOOD_HEART] : logs[T_DUSK], false);
		}
		for (int dy = 5; dy < 10; ++dy) {
			const int r = dy < 8 ? 3 : 2;
			for (int dz = -r; dz <= r; ++dz) {
				for (int dx = -r; dx <= r; ++dx) {
					if (std::abs(dx) + std::abs(dz) > r + 1 || (dx == 0 && dz == 0 && dy < 8)) {
						continue;
					}
					put(out, origin, size, Vector3i(hp.x + dx, ground + dy, hp.z + dz), leaves[T_DUSK], true);
				}
			}
		}
	}

	// ---------------------------------------------------------------- Reedwood (canes.gd)

	void canes_decorate(VoxelBuffer &out, Vector3i origin, Vector3i size, const std::vector<int> &heights,
			const std::vector<int> &biomes, int cane) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		for (int lz = 0; lz < size.z; ++lz) {
			for (int lx = 0; lx < size.x; ++lx) {
				if (biomes[lz * size.x + lx] != JUNGLE) {
					continue;
				}
				const int64_t wx = origin.x + lx;
				const int64_t wz = origin.z + lz;
				// Canes.in_thicket, Canes.DENSITY
				if (hash3(floori(static_cast<double>(wx) / 6.0), 152, floori(static_cast<double>(wz) / 6.0), seed) % 3 !=
								0 ||
						hashf(wx, 153, wz, seed) >= 0.45) {
					continue;
				}
				const int h = heights[lz * size.x + lx];
				const int ly = h + 1 - origin.y;
				if (ly < 1 || ly >= size.y || h < SEA_LEVEL) {
					continue;
				}
				if (static_cast<int>(out.get_voxel(lx, ly - 1, lz, ch)) != ids[B_GRASS]) {
					continue;
				}
				// Canes.height_at: MIN_H 6 .. MAX_H 14
				const int top = math::min(ly + static_cast<int>(6 + hash3(wx, 151, wz, seed) % 9), size.y);
				for (int y = ly; y < top; ++y) {
					const int cur = out.get_voxel(lx, y, lz, ch);
					if (cur != AIR && cur != ids[B_TALL_GRASS] && cur != ids[B_FERN]) {
						break;
					}
					out.set_voxel(cane, lx, y, lz, ch);
				}
			}
		}
	}

	// ---------------------------------------------------------------- the seabed (seabed.gd)

	static constexpr int KELP_MAX = 16;

	void seabed_put(VoxelBuffer &out, int x, int y, int z, int v) const {
		if (y >= 0 && y < out.get_size().y &&
				static_cast<int>(out.get_voxel(x, y, z, VoxelBuffer::CHANNEL_TYPE)) == ids[B_WATER]) {
			out.set_voxel(v, x, y, z, VoxelBuffer::CHANNEL_TYPE);
		}
	}

	void seabed_decorate(VoxelBuffer &out, Vector3i origin, Vector3i size, const std::vector<int> &heights,
			const std::vector<int> &biomes) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const std::array<int, B_COUNT> &B = ids;
		const int oy = origin.y;
		// Seabed.kind_at: 0 warm, 1 temperate, 2 cold
		const double t = climate(std::floor(origin.x / 16.0) * 16.0 + 8.0, std::floor(origin.z / 16.0) * 16.0 + 8.0).x;
		const int kind = t > 0.3 ? 0 : (t < -0.3 ? 2 : 1);
		const int64_t sd = seed;
		for (int lz = 0; lz < size.z; ++lz) {
			for (int lx = 0; lx < size.x; ++lx) {
				const int i = lz * size.x + lx;
				const int h = heights[i];
				if (!is_ocean(biomes[i]) || h >= SEA_LEVEL - 3) {
					continue;
				}
				const int top = h - oy;
				if (top < -1 || top >= size.y) {
					continue;
				}
				const int64_t wx = origin.x + lx;
				const int64_t wz = origin.z + lz;
				if (top >= 0) {
					const int fv = out.get_voxel(lx, top, lz, ch);
					if (kind == 0 && fv == B[B_GRAVEL]) {
						out.set_voxel(B[B_SAND], lx, top, lz, ch);
					} else if (kind == 2 && fv == B[B_SAND]) {
						out.set_voxel(B[B_GRAVEL], lx, top, lz, ch);
					}
				}
				const int depth = SEA_LEVEL - h;
				const double r = hashf(wx, 70, wz, sd);
				if (kind == 0) {
					const bool reef = hash3(wx >> 3, 71, wz >> 3, sd) % 3 == 0;
					if (reef && depth >= 4 && r < 0.55) {
						const int c = corals[hash3(wx >> 2, 73, wz >> 2, sd) % 3];
						const int tall = 1 + (r < 0.2 ? 1 : 0);
						for (int k = 0; k < tall; ++k) {
							seabed_put(out, lx, top + 1 + k, lz, c);
						}
						if (hashf(wx, 74, wz, sd) < 0.5) {
							seabed_put(out, lx, top + 1 + tall, lz, coral_fans[hash3(wx, 75, wz, sd) % 3]);
						}
					} else if (reef && r < 0.65) {
						seabed_put(out, lx, top + 1, lz, coral_fans[hash3(wx, 75, wz, sd) % 3]);
					} else if (glow_pods && reef && r < 0.7 && B[B_GLOW_POD] > 0) {
						seabed_put(out, lx, top + 1, lz, B[B_GLOW_POD]);
					} else if (r < 0.85 && r > (reef ? 0.55 : 0.5)) {
						seabed_put(out, lx, top + 1, lz, B[B_SEAGRASS]);
					}
				} else if (kind == 1) {
					const bool forest = hash3(wx >> 4, 72, wz >> 4, sd) % 2 == 0;
					if (forest && r < 0.2 && depth >= 5) {
						const int n = math::min(static_cast<int>(2 + hash3(wx, 76, wz, sd) % (depth - 3)), KELP_MAX);
						for (int k = 0; k < n; ++k) {
							seabed_put(out, lx, top + 1 + k, lz, B[B_KELPWEED]);
						}
					} else if (r > 0.62) {
						seabed_put(out, lx, top + 1, lz, B[B_SEAGRASS]);
					}
				} else {
					const bool bed = hash3(wx >> 4, 72, wz >> 4, sd) % 3 == 0;
					if (bed && r < 0.1 && depth >= 5) {
						const int n = math::min(static_cast<int>(2 + hash3(wx, 76, wz, sd) % (depth - 3)), KELP_MAX);
						for (int k = 0; k < n; ++k) {
							seabed_put(out, lx, top + 1 + k, lz, B[B_KELPWEED]);
						}
					} else if (r > 0.92) {
						seabed_put(out, lx, top + 1, lz, B[B_SEAGRASS]);
					}
				}
			}
		}
	}

	// ---------------------------------------------------------------- tall flowers, huge mushrooms (flora.gd)

	// Flora.RATES: chance per grass column, then the tall flower indices that grow there (-1 ends the list).
	static bool flora_rate(int bi, double &chance, int kinds[4], int &n) {
		struct Rate {
			int biome;
			double chance;
			int n;
			int kinds[4];
		};
		static const Rate rates[] = {
			{ GRASSLAND, 0.006, 3, { 3, 2, 0, 0 } },
			{ FOREST, 0.004, 3, { 1, 0, 2, 0 } },
			{ BIRCH_FOREST, 0.004, 2, { 0, 2, 0, 0 } },
			{ MAPLE_FOREST, 0.004, 2, { 1, 0, 0, 0 } },
			{ SAVANNA, 0.003, 1, { 3, 0, 0, 0 } },
			{ BLOSSOM_GROVE, 0.008, 2, { 2, 0, 0, 0 } },
			{ DAPPLED_FOREST, 0.006, 3, { 1, 2, 0, 0 } },
			{ MEADOW, 0.012, 4, { 3, 2, 0, 1 } },
			{ FLOWER_FIELD, 0.02, 4, { 3, 2, 0, 1 } },
		};
		for (const Rate &r : rates) {
			if (r.biome == bi) {
				chance = r.chance;
				n = r.n;
				for (int i = 0; i < 4; ++i) {
					kinds[i] = r.kinds[i];
				}
				return true;
			}
		}
		return false;
	}

	void flora_decorate(VoxelBuffer &out, Vector3i origin, Vector3i size, const std::vector<int> &heights,
			const std::vector<int> &biomes) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		for (int lz = 0; lz < size.z; ++lz) {
			for (int lx = 0; lx < size.x; ++lx) {
				const int h = heights[lz * size.x + lx];
				const int ly = h + 1 - origin.y;
				if (ly < 1 || ly + 1 >= size.y || h < SEA_LEVEL) {
					continue;
				}
				if (static_cast<int>(out.get_voxel(lx, ly - 1, lz, ch)) != ids[B_GRASS]) {
					continue;
				}
				const int64_t wx = origin.x + lx;
				const int64_t wz = origin.z + lz;
				const int bi = biomes[lz * size.x + lx];
				const double r = hashf(wx, 149, wz, seed);
				if (bi == SWAMP) {
					if (r < 0.0025) {
						const bool red = hash3(wx, 150, wz, seed) % 2 == 0;
						const int hgt = static_cast<int>(5 + hash3(wx, 151, wz, seed) % 3);
						flora_mushroom(out, Vector3i(lx, ly, lz), red, hgt);
					}
					continue;
				}
				double chance;
				int kinds[4];
				int n;
				if (!flora_rate(bi, chance, kinds, n)) {
					continue;
				}
				if (r >= chance) {
					continue;
				}
				const int cur = out.get_voxel(lx, ly, lz, ch);
				if ((cur != AIR && cur != ids[B_TALL_GRASS]) || out.get_voxel(lx, ly + 1, lz, ch) != AIR) {
					continue;
				}
				const int64_t patch = hash3(wx >> 4, 152, wz >> 4, seed) % n;
				out.set_voxel(tall_flowers[kinds[patch]], lx, ly, lz, ch);
			}
		}
	}

	void flora_cell(VoxelBuffer &out, Vector3i p, int v, bool replace) const {
		const int cur = out.get_voxel(p.x, p.y, p.z, VoxelBuffer::CHANNEL_TYPE);
		if (cur == AIR || cur == ids[B_TALL_GRASS] || cur == ids[B_FERN] || (replace && is_replaceable(cur))) {
			out.set_voxel(v, p.x, p.y, p.z, VoxelBuffer::CHANNEL_TYPE);
		}
	}

	// `Flora._stamp_buffer` with the cells of `Flora.mushroom_cells`, in the same order.
	void flora_mushroom(VoxelBuffer &out, Vector3i foot, bool red, int hgt) const {
		const Vector3i s = out.get_size();
		if (foot.x < 3 || foot.z < 3 || foot.x > s.x - 4 || foot.z > s.z - 4 || foot.y + hgt + 1 >= s.y) {
			return; // not wholly inside this buffer: skipped, so neighbours never matter
		}
		const int stem = ids[B_MUSHROOM_STEM];
		for (int ly = 0; ly < hgt; ++ly) {
			flora_cell(out, foot + Vector3i(0, ly, 0), stem, true);
		}
		if (!red) { // a flat brown cap, seven across with the corners cut
			for (int dz = -3; dz < 4; ++dz) {
				for (int dx = -3; dx < 4; ++dx) {
					if (std::abs(dx) == 3 && std::abs(dz) == 3) {
						continue;
					}
					flora_cell(out, foot + Vector3i(dx, hgt, dz), ids[B_BROWN_MUSHROOM_CAP], true);
				}
			}
			return;
		}
		const int redv = ids[B_RED_MUSHROOM_CAP];
		for (int ly = hgt - 2; ly < hgt; ++ly) { // a red dome: walls round the stem's top, a roof over it
			for (int dz = -2; dz < 3; ++dz) {
				for (int dx = -2; dx < 3; ++dx) {
					if ((std::abs(dx) == 2 || std::abs(dz) == 2) && !(std::abs(dx) == 2 && std::abs(dz) == 2)) {
						flora_cell(out, foot + Vector3i(dx, ly, dz), redv, false);
					}
				}
			}
		}
		for (int dz = -1; dz < 2; ++dz) {
			for (int dx = -1; dx < 2; ++dx) {
				flora_cell(out, foot + Vector3i(dx, hgt, dz), redv, true);
			}
		}
	}

	// ---------------------------------------------------------------- structures (structures.gd, hamlets.gd)

	// `Structures` constants.
	static constexpr int REGION = 96;
	static constexpr int S_MARGIN = 14;
	static constexpr double S_CHANCE = 0.6;
	static constexpr int SHAFT_LEN = 20;
	static constexpr double HUT_CHANCE = 0.8;
	static constexpr int HUT_FLOOR = 2;
	static constexpr int S_REACH = 32;
	// `Hamlets` constants.
	static constexpr int H_MARGIN = 32;
	static constexpr double H_CHANCE = 0.5;
	static constexpr int H_RADIUS = 30;
	static constexpr int H_NONE = -99999;
	static constexpr int ROLE_COUNT = 5; // HOUSE_ROLES: grower, smith, weaver, wayfinder, cook
	static constexpr int STYLE_COUNT = 4; // oak, acacia, pine, maple
	static constexpr int CROP_COUNT = 6; // wheat, carrot, potato, beet, buckwheat, cabbage

	enum StructKind {
		SK_NONE,
		SK_RUIN,
		SK_WATCHTOWER,
		SK_SHRINE,
		SK_DUNGEON,
		SK_MINESHAFT,
		SK_HAMLET,
		SK_WITCH_HUT,
		SK_COUNT
	};

	struct House {
		int cx, cz; // "c"
		int f;
		int q;
		int hw;
		int role; // index into HOUSE_ROLES
	};

	struct Hamlet {
		int style;
		int axis;
		int umax;
		std::vector<House> houses;
		bool has_field = false;
		int field_lu, field_s, field_f;
		int crops[2];
		Vector3i bell;
		int ylo, yhi;
		int box[4];
	};

	// One region's structure (the script's Dictionary; only what generation reads).
	struct Structure {
		StructKind kind = SK_NONE;
		int x = 0, y = 0, z = 0;
		std::shared_ptr<const Hamlet> hamlet;
	};

	// A template entry: [dx, dy, dz, voxel or -1 (brick mix) or -2 (cobble mix), keep].
	struct TplEntry {
		int dx, dy, dz, v;
		double keep;
	};
	struct HamletTplEntry {
		int dx, dy, dz, v;
	};

	// Godot's RandomNumberGenerator (RandomPCG: pcg32 with the default stream), for `Hamlets.pick`.
	struct Pcg32 {
		uint64_t state = 0;
		uint64_t inc = (1442695040888963407ull << 1u) | 1u;

		explicit Pcg32(uint64_t p_seed) {
			next();
			state += p_seed;
			next();
		}
		uint32_t next() {
			const uint64_t old = state;
			state = old * 6364136223846793005ull + (inc | 1);
			const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
			const uint32_t rot = static_cast<uint32_t>(old >> 59u);
			return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31));
		}
		uint32_t bounded(uint32_t bound) {
			const uint32_t threshold = (0u - bound) % bound;
			for (;;) {
				const uint32_t r = next();
				if (r >= threshold) {
					return r % bound;
				}
			}
		}
		// `randi_range`
		int range(int from, int to) {
			if (from == to) {
				return from;
			}
			return static_cast<int>(bounded(static_cast<uint32_t>(std::abs(from - to)) + 1u)) + math::min(from, to);
		}
	};

	bool structures_enabled = true; // Structures.enabled
	bool surface_only = false;
	bool mineshafts = false;
	bool hamlets = false;
	bool witch_huts = false;

	// `Structures._v`
	struct {
		int stone_bricks, mossy_stone_bricks, cracked_stone_bricks, cobblestone, mossy_cobblestone, chest, waystone,
				monster_cage, oak_planks, torch, oak_fence, oak_log, cauldron, red_mushroom, brown_mushroom, rail_ns,
				rail_ew;
	} sv;
	// `Hamlets._v` (-1 for a block the table does not have), `_style`, `_crop_states`.
	struct {
		int cobblestone, grass, footpath, glass_pane, chest, wall_torch, lantern, hay_bale, town_bell, farmland_wet,
				barrel_up, bed;
		int beds[ROLE_COUNT];
		int decor[ROLE_COUNT];
		int crops[CROP_COUNT];
		int crop_states[CROP_COUNT];
		struct {
			int planks, log, stairs, slab, door, fence;
		} style[STYLE_COUNT];
	} hv;
	std::array<std::vector<TplEntry>, SK_COUNT> templates;
	std::vector<HamletTplEntry> hamlet_tpl[STYLE_COUNT][2][4]; // style, hw - 3, q

	mutable std::unordered_map<int64_t, Structure> region_cache;
	mutable std::mutex region_mutex;

	static int id_or(const Dictionary &d, const String &name, int def) {
		return d.get(name, def);
	}

	void load_structures(const Dictionary &d) {
		sv.stone_bricks = id_in(d, "stone_bricks");
		sv.mossy_stone_bricks = id_in(d, "mossy_stone_bricks");
		sv.cracked_stone_bricks = id_in(d, "cracked_stone_bricks");
		sv.cobblestone = id_in(d, "cobblestone");
		sv.mossy_cobblestone = id_in(d, "mossy_cobblestone");
		sv.chest = id_in(d, "chest");
		sv.waystone = id_in(d, "waystone");
		sv.monster_cage = id_in(d, "monster_cage");
		sv.oak_planks = id_in(d, "oak_planks");
		sv.torch = id_in(d, "torch");
		sv.oak_fence = id_in(d, "oak_fence");
		sv.oak_log = id_in(d, "oak_log");
		sv.cauldron = id_in(d, "cauldron");
		sv.red_mushroom = id_in(d, "red_mushroom");
		sv.brown_mushroom = id_in(d, "brown_mushroom");
		sv.rail_ns = id_in(d, "rail");
		sv.rail_ew = id_or(d, "rail:1", sv.rail_ns);

		hv.cobblestone = id_or(d, "cobblestone", -1);
		hv.grass = id_or(d, "grass", -1);
		hv.footpath = id_or(d, "footpath", -1);
		hv.glass_pane = id_or(d, "glass_pane", -1);
		hv.chest = id_or(d, "chest", -1);
		hv.wall_torch = id_or(d, "wall_torch", -1);
		hv.lantern = id_or(d, "lantern", -1);
		hv.hay_bale = id_or(d, "hay_bale", -1);
		hv.town_bell = id_or(d, "town_bell", -1);
		hv.farmland_wet = id_or(d, "farmland:1", id_in(d, "farmland"));
		hv.barrel_up = d.has("barrel") ? id_or(d, "barrel:2", id_in(d, "barrel")) : -1;
		hv.bed = id_or(d, "bed", -1);
		const char *const beds[ROLE_COUNT] = { "green_bed", "grey_bed", "purple_bed", "blue_bed", "bed" };
		const char *const decor[ROLE_COUNT] = { "hay_bale", "furnace", "red_wool", "bookshelf", "barrel" };
		for (int i = 0; i < ROLE_COUNT; ++i) {
			hv.beds[i] = id_or(d, beds[i], -1);
			hv.decor[i] = id_or(d, decor[i], -1);
		}
		const char *const crops[CROP_COUNT] = { "wheat_crop", "carrot_crop", "potato_crop", "beet_crop",
			"buckwheat_crop", "cabbage_crop" };
		const Dictionary states = d.get(String("crop_states"), Dictionary());
		for (int i = 0; i < CROP_COUNT; ++i) {
			hv.crops[i] = id_or(d, crops[i], -1);
			hv.crop_states[i] = states.get(String(crops[i]), 1);
		}
		const char *const woods[STYLE_COUNT] = { "oak", "acacia", "pine", "maple" };
		const char *const log_woods[STYLE_COUNT] = { "oak", "acacia", "pine", "birch" };
		for (int i = 0; i < STYLE_COUNT; ++i) {
			hv.style[i].planks = id_or(d, String(woods[i]) + "_planks", 0);
			hv.style[i].log = id_or(d, String(log_woods[i]) + "_log", 0);
			hv.style[i].stairs = id_or(d, String(woods[i]) + "_stairs", 0);
			hv.style[i].slab = id_or(d, String(woods[i]) + "_slab", 0);
			hv.style[i].door = id_or(d, String(woods[i]) + "_door", 0);
			hv.style[i].fence = id_or(d, String(woods[i]) + "_fence", 0);
		}
		for (int k = SK_RUIN; k < SK_COUNT; ++k) {
			if (k != SK_HAMLET) {
				build_template(static_cast<StructKind>(k), templates[k]);
			}
		}
		for (int st = 0; st < STYLE_COUNT; ++st) {
			for (int hw = 3; hw <= 4; ++hw) {
				for (int q = 0; q < 4; ++q) {
					build_hamlet_template(st, hw, q, hamlet_tpl[st][hw - 3][q]);
				}
			}
		}
	}

	// `Structures._build`
	void build_template(StructKind kind, std::vector<TplEntry> &t) const {
		auto add = [&t](int x, int y, int z, int v, double keep = 1.0) { t.push_back(TplEntry{ x, y, z, v, keep }); };
		switch (kind) {
			case SK_RUIN: {
				const double keeps[4] = { 0.95, 0.75, 0.45, 0.2 };
				for (int x = -5; x < 6; ++x) {
					for (int z = -5; z < 6; ++z) {
						add(x, -1, z, -1, 0.9);
						for (int y = 0; y < 5; ++y) {
							const bool edge = std::abs(x) == 5 || std::abs(z) == 5;
							if (edge && y < 4) {
								add(x, y, z, -1, keeps[y]);
							} else if (!edge) {
								add(x, y, z, AIR);
							}
						}
					}
				}
				add(2, 0, -2, sv.chest);
				add(-2, 0, 2, sv.cobblestone);
				add(-2, 1, 2, sv.torch);
			} break;
			case SK_WATCHTOWER: {
				struct P2 {
					int x, z;
				};
				std::vector<P2> ring; // interior ring (radius 2) in walking order
				for (int x = -2; x < 3; ++x) {
					ring.push_back(P2{ x, -2 });
				}
				for (int z = -1; z < 3; ++z) {
					ring.push_back(P2{ 2, z });
				}
				for (int x = 1; x > -3; --x) {
					ring.push_back(P2{ x, 2 });
				}
				for (int z = 1; z > -2; --z) {
					ring.push_back(P2{ -2, z });
				}
				for (int x = -3; x < 4; ++x) {
					for (int z = -3; z < 4; ++z) {
						add(x, -1, z, -2);
						const bool edge = std::abs(x) == 3 || std::abs(z) == 3;
						for (int y = 0; y < 10; ++y) {
							add(x, y, z, edge ? -2 : AIR);
						}
						bool hole = false;
						for (int k = 7; k <= 9; ++k) {
							if (ring[k].x == x && ring[k].z == z) {
								hole = true;
							}
						}
						add(x, 10, z, hole ? AIR : sv.oak_planks);
						for (int y = 11; y < 13; ++y) {
							add(x, y, z, AIR);
						}
						if (edge && (x + z) % 2 == 0) {
							add(x, 11, z, -2);
						}
					}
				}
				for (int y = 0; y < 10; ++y) {
					const P2 c = ring[y % ring.size()];
					add(c.x, y, c.z, sv.cobblestone);
				}
				add(0, 0, 3, AIR);
				add(0, 1, 3, AIR);
				add(0, 11, 0, sv.chest);
			} break;
			case SK_SHRINE: {
				for (int x = -3; x < 4; ++x) {
					for (int z = -3; z < 4; ++z) {
						add(x, -1, z, -1);
						for (int y = 0; y < 4; ++y) {
							add(x, y, z, AIR);
						}
						if (std::abs(x) == 3 || std::abs(z) == 3) {
							add(x, 4, z, -1, 0.85);
						}
					}
				}
				const int corners[4][2] = { { -3, -3 }, { 3, -3 }, { -3, 3 }, { 3, 3 } };
				for (const auto &c : corners) {
					for (int y = 0; y < 4; ++y) {
						add(c[0], y, c[1], -1);
					}
				}
				add(0, 0, 0, sv.waystone);
			} break;
			case SK_DUNGEON: {
				for (int x = -4; x < 5; ++x) {
					for (int z = -4; z < 5; ++z) {
						for (int y = -1; y < 6; ++y) {
							const bool shell = std::abs(x) == 4 || std::abs(z) == 4 || y == -1 || y == 5;
							add(x, y, z, shell ? -2 : AIR);
						}
					}
				}
				add(0, 0, 0, sv.monster_cage);
				add(3, 0, -3, sv.chest);
				add(-3, 0, 3, sv.chest);
			} break;
			case SK_MINESHAFT: {
				for (int x = -2; x < 3; ++x) {
					for (int z = -2; z < 3; ++z) {
						for (int y = 0; y < 4; ++y) {
							add(x, y, z, AIR);
						}
						add(x, -1, z, sv.oak_planks, 0.8);
					}
				}
				const int arms[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
				for (const auto &arm : arms) {
					const int sx = arm[1]; // across the tunnel
					const int sz = arm[0];
					for (int i = 3; i < SHAFT_LEN + 1; ++i) {
						for (int w = -1; w < 2; ++w) {
							const int cx = arm[0] * i + sx * w;
							const int cz = arm[1] * i + sz * w;
							for (int y = 0; y < 3; ++y) {
								add(cx, y, cz, AIR);
							}
							add(cx, -1, cz, sv.oak_planks, 0.55);
						}
						const int mx = arm[0] * i;
						const int mz = arm[1] * i;
						add(mx, -1, mz, sv.oak_planks);
						add(mx, 0, mz, arm[0] != 0 ? sv.rail_ew : sv.rail_ns, 0.85);
						if (i % 4 == 0 && i < SHAFT_LEN) {
							for (int w = -1; w <= 1; w += 2) {
								add(arm[0] * i + sx * w, 0, arm[1] * i + sz * w, sv.oak_fence);
								add(arm[0] * i + sx * w, 1, arm[1] * i + sz * w, sv.oak_fence);
							}
							for (int w = -1; w < 2; ++w) {
								add(arm[0] * i + sx * w, 2, arm[1] * i + sz * w, sv.oak_log);
							}
							if (i % 8 == 0) {
								add(arm[0] * (i + 1) - sx, 0, arm[1] * (i + 1) - sz, sv.torch, 0.7);
							}
						}
					}
				}
				add(SHAFT_LEN - 1, 0, 1, sv.chest);
				add(-1, 0, -SHAFT_LEN + 1, sv.chest);
			} break;
			case SK_WITCH_HUT: {
				for (int x = -3; x < 4; ++x) {
					for (int z = -3; z < 4; ++z) {
						add(x, 0, z, sv.oak_planks);
						for (int y = 1; y < 5; ++y) {
							add(x, y, z, AIR);
						}
					}
				}
				for (int x = -2; x < 3; ++x) {
					for (int z = -2; z < 3; ++z) {
						const bool edge = std::abs(x) == 2 || std::abs(z) == 2;
						const bool corner = std::abs(x) == 2 && std::abs(z) == 2;
						for (int y = 1; y < 4; ++y) {
							if (corner) {
								add(x, y, z, sv.oak_log);
							} else if (edge) {
								add(x, y, z, sv.oak_planks);
							}
						}
						add(x, 4, z, edge ? -2 : sv.oak_planks);
					}
				}
				add(0, 1, 2, AIR);
				add(0, 2, 2, AIR);
				add(2, 2, 0, AIR);
				add(-2, 2, 0, AIR);
				add(0, 2, -2, AIR);
				add(1, 1, -1, sv.cauldron);
				add(-1, 1, -1, sv.chest);
				add(1, 1, 1, sv.red_mushroom, 0.7);
				add(-1, 1, 1, sv.brown_mushroom, 0.7);
			} break;
			default:
				break;
		}
	}

	static inline int radius_of(StructKind kind) {
		switch (kind) {
			case SK_RUIN:
				return 6;
			case SK_MINESHAFT:
				return SHAFT_LEN;
			case SK_HAMLET:
				return H_RADIUS;
			case SK_DUNGEON:
				return 4;
			default:
				return 3; // watchtower, shrine, witch hut
		}
	}

	static inline bool is_surface_kind(StructKind kind) {
		return kind == SK_RUIN || kind == SK_WATCHTOWER || kind == SK_SHRINE;
	}

	static inline int64_t region_of(double v) {
		return floori(v / REGION);
	}

	// `Structures.in_region` (`_pick`: the deep, manor and site kinds of #26 go after `pick_base` here).
	Structure in_region(int64_t rx, int64_t rz) const {
		const int64_t key = static_cast<int64_t>((static_cast<uint64_t>(rx) << 32) ^ static_cast<uint32_t>(rz));
		{
			std::lock_guard<std::mutex> lock(region_mutex);
			auto it = region_cache.find(key);
			if (it != region_cache.end()) {
				return it->second;
			}
		}
		const Structure s = pick_base(rx, rz);
		std::lock_guard<std::mutex> lock(region_mutex);
		region_cache.emplace(key, s);
		return s;
	}

	// `Structures.pick_base`
	Structure pick_base(int64_t rx, int64_t rz) const {
		Structure s;
		if (!structures_enabled) {
			return s;
		}
		const int64_t sd = seed;
		if (hashf(rx, 501, rz, sd) > S_CHANCE) {
			if (hamlets) {
				const Structure hm = pick_hamlet(rx, rz);
				if (hm.kind != SK_NONE) {
					return hm;
				}
			}
			Structure ms;
			if (mineshafts && !surface_only) {
				ms = pick_mineshaft(rx, rz);
			}
			if (ms.kind == SK_NONE && witch_huts) {
				return pick_hut(rx, rz);
			}
			return ms;
		}
		const int64_t h = hash3(rx, 502, rz, sd);
		const int64_t span = REGION - 2 * S_MARGIN;
		const int64_t x = rx * REGION + S_MARGIN + h % span;
		const int64_t z = rz * REGION + S_MARGIN + (h >> 8) % span;
		const int top = height_at(x, z);
		const double r = hashf(rx, 503, rz, sd);
		StructKind kind = r < 0.3 ? SK_RUIN : (r < 0.5 ? SK_WATCHTOWER : (r < 0.7 ? SK_SHRINE : SK_DUNGEON));
		const int bi = biome_at(x, z, top);
		const bool dry = top > SEA_LEVEL + 1 && !is_ocean(bi) && top < 90;
		if (is_surface_kind(kind) && !dry) {
			kind = SK_DUNGEON;
		}
		int y = top + 1;
		if (kind == SK_DUNGEON && surface_only) {
			return s;
		}
		if (kind == SK_DUNGEON) {
			y = math::clamp(top - 18, WORLD_BOTTOM + 8, 40);
			if (top < SEA_LEVEL - 40) {
				return s;
			}
		}
		s.kind = kind;
		s.x = static_cast<int>(x);
		s.y = y;
		s.z = static_cast<int>(z);
		return s;
	}

	// `Structures._pick_mineshaft`
	Structure pick_mineshaft(int64_t rx, int64_t rz) const {
		Structure s;
		const int64_t sd = seed;
		if (hashf(rx, 504, rz, sd) > 0.45) {
			return s;
		}
		const int64_t h = hash3(rx, 505, rz, sd);
		const int64_t span = REGION - 2 * S_MARGIN;
		const int64_t x = rx * REGION + S_MARGIN + h % span;
		const int64_t z = rz * REGION + S_MARGIN + (h >> 8) % span;
		const int top = height_at(x, z);
		if (top < SEA_LEVEL - 30) {
			return s;
		}
		s.kind = SK_MINESHAFT;
		s.x = static_cast<int>(x);
		s.y = math::clamp(top - 16, WORLD_BOTTOM + 8, 36);
		s.z = static_cast<int>(z);
		return s;
	}

	// `Structures._pick_hut`
	Structure pick_hut(int64_t rx, int64_t rz) const {
		Structure s;
		const int64_t sd = seed;
		if (hashf(rx, 506, rz, sd) > HUT_CHANCE) {
			return s;
		}
		const int64_t span = REGION - 2 * S_MARGIN;
		for (int k = 0; k < 6; ++k) {
			const int64_t h = hash3(rx, 507 + k, rz, sd);
			const int64_t x = rx * REGION + S_MARGIN + h % span;
			const int64_t z = rz * REGION + S_MARGIN + (h >> 8) % span;
			const int top = height_at(x, z);
			if (biome_at(x, z, top) != SWAMP || top > SEA_LEVEL + 6) {
				continue;
			}
			s.kind = SK_WITCH_HUT;
			s.x = static_cast<int>(x);
			s.y = math::max(top, SEA_LEVEL - 1) + HUT_FLOOR;
			s.z = static_cast<int>(z);
			return s;
		}
		return s;
	}

	// `Structures.blocks_tree` (with only the hamlet and witch hut kinds; #26 adds sites and manors).
	bool blocks_tree(int64_t x, int64_t z) const {
		if (!hamlets && !witch_huts) {
			return false;
		}
		const int reach = 6;
		const int64_t ax = region_of(static_cast<double>(x - reach));
		const int64_t az = region_of(static_cast<double>(z - reach));
		const int64_t bx = region_of(static_cast<double>(x + reach));
		const int64_t bz = region_of(static_cast<double>(z + reach));
		for (int64_t rz = az; rz <= bz; ++rz) {
			for (int64_t rx = ax; rx <= bx; ++rx) {
				const Structure s = in_region(rx, rz);
				if (s.kind == SK_HAMLET && hamlet_covers(*s.hamlet, x, z)) {
					return true;
				}
				if (s.kind == SK_WITCH_HUT && std::abs(x - s.x) <= 5 && std::abs(z - s.z) <= 5) {
					return true;
				}
			}
		}
		return false;
	}

	// `Hamlets.covers`
	static bool hamlet_covers(const Hamlet &hm, int64_t x, int64_t z, int pad = 5) {
		return x >= hm.box[0] - pad && x <= hm.box[2] + pad && z >= hm.box[1] - pad && z <= hm.box[3] + pad;
	}

	struct V2 {
		int x, z;
	};

	// `Hamlets.lane_xz`
	static inline V2 lane_xz(int cx, int cz, int axis, int u, int v) {
		return axis == 0 ? V2{ cx + u, cz + v } : V2{ cx + v, cz + u };
	}

	// `Hamlets.rot`
	static inline V2 rot(int dx, int dz, int q) {
		V2 r{ dx, dz };
		for (int i = 0; i < posmod(q, 4); ++i) {
			r = V2{ r.z, -r.x };
		}
		return r;
	}

	// `Hamlets.rot_face`
	static inline int rot_face(int i, int q) {
		return static_cast<int>(posmod(i - q, 4));
	}

	// `Hamlets._at`
	static inline Vector3i hamlet_at(int cx, int cz, int f, int lx, int ly, int lz, int q) {
		const V2 r = rot(lx, lz, q);
		return Vector3i(cx + r.x, f + ly, cz + r.z);
	}

	// `Hamlets.style_for` (-1 for none).
	static int style_for(int biome) {
		switch (biome) {
			case GRASSLAND:
			case MEADOW:
			case FLOWER_FIELD:
				return 0;
			case SAVANNA:
				return 1;
			case CONIFEROUS:
			case OLD_PINEWOOD:
			case SNOWY_PINEWOOD:
				return 2;
			case MAPLE_FOREST:
				return 3;
			default:
				return -1;
		}
	}

	static bool no_lot_biome(int b) {
		switch (b) {
			case OCEAN:
			case BEACH:
			case SWAMP:
			case DESERT:
			case MOUNTAINS:
			case JUNGLE:
			case MANGROVE_MIRE:
			case REDROCK_MESA:
			case FUNGAL_ISLE:
			case FROST_SPIRES:
			case SHADE_WOOD:
			case RIVER:
			case DEEP_OCEAN:
			case STONY_SHORE:
			case WINDSWEPT_HILLS:
			case SPARSE_JUNGLE:
				return true;
			default:
				return false;
		}
	}

	// `Hamlets._lot_level`
	int lot_level(int cx, int cz, int axis, int lu, int s, int k) const {
		const V2 m = lane_xz(cx, cz, axis, lu, s * k);
		const int f = height_at(m.x, m.z);
		const int dus[3] = { -5, 0, 5 };
		const int kvs[3] = { 2, 6, 10 };
		for (int du : dus) {
			for (int kv : kvs) {
				const V2 p = lane_xz(cx, cz, axis, lu + du, s * kv);
				const int hp = height_at(p.x, p.z);
				if (std::abs(hp - f) > 3 || hp <= SEA_LEVEL + 1 || hp >= 70) {
					return H_NONE;
				}
				if (no_lot_biome(biome_at(p.x, p.z, hp))) {
					return H_NONE;
				}
			}
		}
		return f;
	}

	// `Hamlets.pick`
	Structure pick_hamlet(int64_t rx, int64_t rz) const {
		Structure res;
		const int64_t sd = seed;
		if (hashf(rx, 506, rz, sd) > H_CHANCE) {
			return res;
		}
		const int64_t h = hash3(rx, 507, rz, sd);
		const int64_t span = REGION - 2 * H_MARGIN;
		const int cx = static_cast<int>(rx * REGION + H_MARGIN + h % span);
		const int cz = static_cast<int>(rz * REGION + H_MARGIN + (h >> 8) % span);
		const int w = height_at(cx, cz);
		if (w <= SEA_LEVEL + 1 || w >= 70) {
			return res;
		}
		const int style = style_for(biome_at(cx, cz, w));
		if (style < 0) {
			return res;
		}
		const int axis = static_cast<int>((h >> 16) & 1);
		Pcg32 rng(static_cast<uint64_t>(hash3(rx, 508, rz, sd)));
		int lots[8][2];
		const int rings[2] = { 8, 22 };
		for (int ri = 0; ri < 2; ++ri) {
			const int ring = rings[ri];
			int rl[4][2] = { { -ring, -1 }, { -ring, 1 }, { ring, -1 }, { ring, 1 } };
			for (int i = 3; i > 0; --i) {
				const int j = rng.range(0, i);
				std::swap(rl[i][0], rl[j][0]);
				std::swap(rl[i][1], rl[j][1]);
			}
			for (int i = 0; i < 4; ++i) {
				lots[ri * 4 + i][0] = rl[i][0];
				lots[ri * 4 + i][1] = rl[i][1];
			}
		}
		const int want = 3 + rng.range(0, 3);
		std::shared_ptr<Hamlet> hm = std::make_shared<Hamlet>();
		std::vector<House> &houses = hm->houses;
		int used_u = 0;
		int lo = w;
		int hi = w;
		const int role_at = rng.range(0, ROLE_COUNT - 1);
		for (const auto &lot : lots) {
			if (static_cast<int>(houses.size()) >= want && hm->has_field) {
				break;
			}
			const int lu = lot[0];
			const int s = lot[1];
			const bool make_field = !hm->has_field && houses.size() >= 1;
			if (!make_field && static_cast<int>(houses.size()) >= want) {
				continue;
			}
			const int f = lot_level(cx, cz, axis, lu, s, make_field ? 6 : 2);
			if (f == H_NONE) {
				continue;
			}
			lo = math::min(lo, f);
			hi = math::max(hi, f);
			used_u = math::max(used_u, std::abs(lu));
			if (make_field) {
				// pine: buckwheat, cabbage, potato; else wheat, carrot, potato, beet (those the table has)
				const int cold[3] = { 4, 5, 2 };
				const int warm[4] = { 0, 1, 2, 3 };
				int crops[4];
				int n = 0;
				const int *list = style == 2 ? cold : warm;
				const int count = style == 2 ? 3 : 4;
				for (int i = 0; i < count; ++i) {
					if (hv.crops[list[i]] >= 0) {
						crops[n++] = list[i];
					}
				}
				ERR_FAIL_COND_V(n == 0, Structure());
				hm->crops[0] = crops[rng.range(0, n - 1)];
				hm->crops[1] = crops[rng.range(0, n - 1)];
				hm->has_field = true;
				hm->field_lu = lu;
				hm->field_s = s;
				hm->field_f = f;
				continue;
			}
			const int role = (role_at + static_cast<int>(houses.size())) % ROLE_COUNT;
			const int hw = 3 + (rng.range(0, 2) >> 1);
			const int q = axis + (s > 0 ? 2 : 0); // the door (local +z) faces the lane
			const V2 c = lane_xz(cx, cz, axis, lu, s * 6);
			houses.push_back(House{ c.x, c.z, f, q, hw, role });
		}
		if (houses.size() < 3) {
			return res;
		}
		const int umax = used_u + 5;
		const V2 a = lane_xz(cx, cz, axis, -umax - 1, -10);
		const V2 b = lane_xz(cx, cz, axis, umax + 1, 10);
		const V2 bp = lane_xz(cx, cz, axis, 0, ((h >> 17) & 1) == 1 ? 3 : -3);
		hm->style = style;
		hm->axis = axis;
		hm->umax = umax;
		hm->bell = Vector3i(bp.x, w + 1, bp.z);
		hm->ylo = lo - 12;
		hm->yhi = hi + 12;
		hm->box[0] = math::min(a.x, b.x);
		hm->box[1] = math::min(a.z, b.z);
		hm->box[2] = math::max(a.x, b.x);
		hm->box[3] = math::max(a.z, b.z);
		res.kind = SK_HAMLET;
		res.x = cx;
		res.y = w + 1;
		res.z = cz;
		res.hamlet = hm;
		return res;
	}

	// `Hamlets._template`
	void build_hamlet_template(int style, int hw, int q, std::vector<HamletTplEntry> &t) const {
		const auto &st = hv.style[style];
		auto put = [&t, q](int x, int y, int z, int v) {
			const V2 r = rot(x, z, q);
			t.push_back(HamletTplEntry{ r.x, y, r.z, v });
		};
		for (int y = 1; y < 4; ++y) {
			for (int dz = -3; dz < 4; ++dz) {
				for (int dx = -hw; dx < hw + 1; ++dx) {
					if (std::abs(dx) != hw && std::abs(dz) != 3) {
						continue;
					}
					put(dx, y, dz, std::abs(dx) == hw && std::abs(dz) == 3 ? st.log : st.planks);
				}
			}
		}
		const int pane = hv.glass_pane;
		const int along_x = q % 2 == 0 ? 10 : 5;
		const int along_z = q % 2 == 0 ? 5 : 10;
		if (pane >= 0) {
			for (int dx = -2; dx <= 2; dx += 4) {
				put(dx, 2, 3, pane + along_x);
				put(dx, 2, -3, pane + along_x);
			}
			put(-hw, 2, 0, pane + along_z);
			put(hw, 2, 0, pane + along_z);
		}
		put(0, 1, 3, st.door + rot_face(0, q));
		put(0, 2, 3, st.door + (rot_face(0, q) | 8));
		for (int dx = -hw; dx < hw + 1; ++dx) {
			put(dx, 4, 3, st.planks);
			put(dx, 4, -3, st.planks);
		}
		for (int k = 0; k < 4; ++k) {
			for (int dz = -(3 - k); dz < 4 - k; ++dz) {
				put(-hw, 4 + k, dz, st.planks);
				put(hw, 4 + k, dz, st.planks);
			}
		}
		for (int dx = -hw - 1; dx < hw + 2; ++dx) {
			for (int k = 0; k < 4; ++k) {
				put(dx, 4 + k, -(4 - k), st.stairs + rot_face(2, q));
				put(dx, 4 + k, 4 - k, st.stairs + rot_face(0, q));
			}
			put(dx, 8, 0, st.slab);
		}
		if (hv.chest >= 0) {
			put(hw - 1, 1, -2, hv.chest + rot_face(0, q));
		}
		put(0, 3, -2, hv.wall_torch + rot_face(0, q));
		put(1, 2, 4, hv.wall_torch + rot_face(0, q));
	}

	// ---------------------------------------------------------------- stamping

	// `Structures.stamp_into`
	void stamp_structures(VoxelBuffer &out, Vector3i origin) const {
		if (!structures_enabled) {
			return; // every region is empty
		}
		const Vector3i size = out.get_size();
		const int64_t ax = region_of(origin.x - S_REACH);
		const int64_t az = region_of(origin.z - S_REACH);
		const int64_t bx = region_of(origin.x + size.x + S_REACH);
		const int64_t bz = region_of(origin.z + size.z + S_REACH);
		for (int64_t rz = az; rz <= bz; ++rz) {
			for (int64_t rx = ax; rx <= bx; ++rx) {
				const Structure s = in_region(rx, rz);
				if (s.kind == SK_NONE) {
					continue;
				}
				const int rad = radius_of(s.kind);
				if (s.x + rad < origin.x || s.x - rad >= origin.x + size.x || s.z + rad < origin.z ||
						s.z - rad >= origin.z + size.z) {
					continue;
				}
				// #26: deep halls, manors and explorer sites are stamped here, in that order.
				if (s.kind == SK_HAMLET) {
					stamp_hamlet(out, origin, s);
					// #26: sifting gravel round the well.
					continue;
				}
				if (s.y + 14 < origin.y || s.y - 10 >= origin.y + size.y) {
					continue;
				}
				stamp_structure(out, origin, s);
			}
		}
	}

	static inline bool inside(const Vector3i &l, const Vector3i &size) {
		return l.x >= 0 && l.y >= 0 && l.z >= 0 && l.x < size.x && l.y < size.y && l.z < size.z;
	}

	// `Structures._stamp`
	void stamp_structure(VoxelBuffer &out, Vector3i origin, const Structure &s) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const Vector3i size = out.get_size();
		const int64_t sd = seed;
		if (s.kind == SK_WITCH_HUT) { // oak stilts at the corners, down into the water or ground
			const int corners[4][2] = { { -2, -2 }, { 2, -2 }, { -2, 2 }, { 2, 2 } };
			for (const auto &c : corners) {
				const int wx = s.x + c[0];
				const int wz = s.z + c[1];
				for (int wy = height_at(wx, wz) + 1; wy < s.y; ++wy) {
					const Vector3i l = Vector3i(wx, wy, wz) - origin;
					if (inside(l, size)) {
						out.set_voxel(sv.oak_log, l.x, l.y, l.z, ch);
					}
				}
			}
		}
		if (is_surface_kind(s.kind)) { // foundations down to the ground
			const int rad = radius_of(s.kind);
			for (int dz = -rad; dz < rad + 1; ++dz) {
				for (int dx = -rad; dx < rad + 1; ++dx) {
					const int wx = s.x + dx;
					const int wz = s.z + dz;
					const int ground = height_at(wx, wz);
					for (int wy = ground + 1; wy < s.y - 1; ++wy) {
						const Vector3i l = Vector3i(wx, wy, wz) - origin;
						if (inside(l, size)) {
							out.set_voxel(sv.cobblestone, l.x, l.y, l.z, ch);
						}
					}
				}
			}
		}
		const int bedrock = ids[B_BEDROCK];
		for (const TplEntry &e : templates[s.kind]) {
			const Vector3i w(s.x + e.dx, s.y + e.dy, s.z + e.dz);
			const Vector3i l = w - origin;
			if (!inside(l, size)) {
				continue;
			}
			if (e.keep < 1.0 && hashf(w.x, w.y, w.z, sd + 7) > e.keep) {
				continue;
			}
			int v = e.v;
			if (v == -1) {
				const double r = hashf(w.x, w.y, w.z, sd + 9);
				v = r < 0.5 ? sv.stone_bricks : (r < 0.78 ? sv.mossy_stone_bricks : sv.cracked_stone_bricks);
			} else if (v == -2) {
				v = hashf(w.x, w.y, w.z, sd + 11) < 0.4 ? sv.mossy_cobblestone : sv.cobblestone;
			}
			if (static_cast<int>(out.get_voxel(l.x, l.y, l.z, ch)) == bedrock) {
				continue;
			}
			out.set_voxel(v, l.x, l.y, l.z, ch);
		}
		// #26: sifting blocks in ruins.
	}

	// `Hamlets._outside`
	static inline bool h_outside(const Vector3i &origin, const Vector3i &size, int x, int z) {
		return x < origin.x || z < origin.z || x >= origin.x + size.x || z >= origin.z + size.z;
	}

	// `Hamlets._put`
	void h_put(VoxelBuffer &out, const Vector3i &origin, const Vector3i &w, int v) const {
		if (v < 0) {
			return;
		}
		const Vector3i l = w - origin;
		if (!inside(l, out.get_size())) {
			return;
		}
		if (static_cast<int>(out.get_voxel(l.x, l.y, l.z, VoxelBuffer::CHANNEL_TYPE)) == ids[B_BEDROCK]) {
			return;
		}
		out.set_voxel(v, l.x, l.y, l.z, VoxelBuffer::CHANNEL_TYPE);
	}

	// `Hamlets._col`
	void h_col(VoxelBuffer &out, const Vector3i &origin, int x, int z, int top, int top_v, int fill_v,
			int clear_to) const {
		const unsigned int ch = VoxelBuffer::CHANNEL_TYPE;
		const Vector3i size = out.get_size();
		const int lx = x - origin.x;
		const int lz = z - origin.z;
		const int y0 = origin.y;
		const int y1 = origin.y + size.y;
		if (fill_v >= 0) {
			const int ground = height_at(x, z);
			for (int y = math::max(ground + 1, y0); y < math::min(top, y1); ++y) {
				out.set_voxel(fill_v, lx, y - y0, lz, ch);
			}
		}
		if (top_v >= 0 && top >= y0 && top < y1) {
			out.set_voxel(top_v, lx, top - y0, lz, ch);
		}
		for (int y = math::max(top + 1, y0); y < math::min(clear_to + 1, y1); ++y) {
			out.set_voxel(AIR, lx, y - y0, lz, ch);
		}
	}

	// `Hamlets.stamp`
	void stamp_hamlet(VoxelBuffer &out, Vector3i origin, const Structure &s) const {
		const Vector3i size = out.get_size();
		const Hamlet &hm = *s.hamlet;
		if (hm.yhi + 4 < origin.y || hm.ylo >= origin.y + size.y) {
			return;
		}
		const int cx = s.x;
		const int cz = s.z;
		const int axis = hm.axis;
		const int umax = hm.umax;
		const int w = s.y - 1;
		const int path = hv.footpath >= 0 ? hv.footpath : ids[B_GRAVEL];
		const int dirt = ids[B_DIRT];
		for (int u = -umax; u < umax + 1; ++u) { // the lane, at the ground's own height
			for (int v = -1; v < 2; ++v) {
				if (std::abs(u) <= 2) {
					continue;
				}
				const V2 p = lane_xz(cx, cz, axis, u, v);
				if (h_outside(origin, size, p.x, p.z)) {
					continue;
				}
				const int g = height_at(p.x, p.z);
				h_col(out, origin, p.x, p.z, g, path, -1, g + 3);
			}
		}
		for (int u = -2; u < 3; ++u) { // the square round the well, level with it
			for (int v = -2; v < 3; ++v) {
				if (std::abs(u) <= 1 && std::abs(v) <= 1) {
					continue;
				}
				const V2 p = lane_xz(cx, cz, axis, u, v);
				if (!h_outside(origin, size, p.x, p.z)) {
					h_col(out, origin, p.x, p.z, w, path, dirt, w + 4);
				}
			}
		}
		if (hm.has_field) {
			stamp_field(out, origin, s, hm);
		}
		for (const House &hs : hm.houses) {
			stamp_house(out, origin, hm, hs, path);
		}
		stamp_well(out, origin, s, hm);
		// `_stamp_bell`: the town bell on a little paved spot beside the well square.
		if (hv.town_bell >= 0 && !h_outside(origin, size, hm.bell.x, hm.bell.z)) {
			h_col(out, origin, hm.bell.x, hm.bell.z, hm.bell.y - 1, path, dirt, hm.bell.y + 3);
			h_put(out, origin, hm.bell, hv.town_bell);
		}
		// Lamp posts at the lane ends (and between the lots on a long lane).
		int lamps[4][2] = { { -umax - 1, 0 }, { umax + 1, 0 }, { -15, 2 }, { 15, -2 } };
		const int nlamps = umax > 20 ? 4 : 2;
		const int fence = hv.style[hm.style].fence;
		for (int i = 0; i < nlamps; ++i) {
			const V2 p = lane_xz(cx, cz, axis, lamps[i][0], lamps[i][1]);
			if (h_outside(origin, size, p.x, p.z)) {
				continue;
			}
			const int g = height_at(p.x, p.z);
			h_col(out, origin, p.x, p.z, g, -1, -1, g + 4);
			h_put(out, origin, Vector3i(p.x, g + 1, p.z), fence);
			h_put(out, origin, Vector3i(p.x, g + 2, p.z), fence);
			h_put(out, origin, Vector3i(p.x, g + 3, p.z), hv.lantern);
		}
	}

	// `Hamlets._stamp_field`
	void stamp_field(VoxelBuffer &out, const Vector3i &origin, const Structure &s, const Hamlet &hm) const {
		const Vector3i size = out.get_size();
		const int lu = hm.field_lu;
		const int sv_ = hm.field_s;
		const int f = hm.field_f;
		const int64_t sd = seed;
		const int dirt = ids[B_DIRT];
		for (int du = -5; du < 6; ++du) {
			for (int k = 2; k < 11; ++k) {
				const V2 p = lane_xz(s.x, s.z, hm.axis, lu + du, sv_ * k);
				if (h_outside(origin, size, p.x, p.z)) {
					continue;
				}
				if (std::abs(du) == 5 || k == 2 || k == 10) {
					h_col(out, origin, p.x, p.z, f, hv.grass, dirt, f + 5);
					if (k == 10 && du >= 4) {
						h_put(out, origin, Vector3i(p.x, f + 1, p.z), hv.hay_bale);
					}
				} else if (k == 6) {
					h_col(out, origin, p.x, p.z, f, ids[B_WATER], dirt, f + 5);
				} else {
					h_col(out, origin, p.x, p.z, f, hv.farmland_wet, dirt, f + 5);
					const int crop = hm.crops[k < 6 ? 0 : 1];
					const int n = hv.crop_states[crop];
					h_put(out, origin, Vector3i(p.x, f + 1, p.z),
							hv.crops[crop] + static_cast<int>(hash3(p.x, f, p.z, sd + 31) % n));
				}
			}
		}
	}

	// `Hamlets._stamp_house`
	void stamp_house(VoxelBuffer &out, const Vector3i &origin, const Hamlet &hm, const House &hs, int path) const {
		const Vector3i size = out.get_size();
		const int f = hs.f;
		const int q = hs.q;
		const int hw = hs.hw;
		if (hs.cx + 7 < origin.x || hs.cx - 7 >= origin.x + size.x || hs.cz + 7 < origin.z ||
				hs.cz - 7 >= origin.z + size.z) {
			return;
		}
		if (f + 10 < origin.y || f - 8 >= origin.y + size.y) {
			return;
		}
		const auto &st = hv.style[hm.style];
		const int dirt = ids[B_DIRT];
		// The pad: floor inside, a stone footing under the walls, grass round about, the path to the door.
		for (int dz = -4; dz < 5; ++dz) {
			for (int dx = -hw - 1; dx < hw + 2; ++dx) {
				const V2 r = rot(dx, dz, q);
				const int px = hs.cx + r.x;
				const int pz = hs.cz + r.z;
				if (h_outside(origin, size, px, pz)) {
					continue;
				}
				const bool in = std::abs(dx) <= hw && std::abs(dz) <= 3;
				const bool perim = in && (std::abs(dx) == hw || std::abs(dz) == 3);
				int top = hv.grass;
				if (in) {
					top = perim ? hv.cobblestone : st.planks;
				} else if (dz == 4 && std::abs(dx) <= 1) {
					top = path;
				}
				h_col(out, origin, px, pz, f, top, perim ? hv.cobblestone : dirt, f + 10);
			}
		}
		for (const HamletTplEntry &e : hamlet_tpl[hm.style][hw - 3][q]) {
			h_put(out, origin, Vector3i(hs.cx + e.dx, f + e.dy, hs.cz + e.dz), e.v);
		}
		h_put(out, origin, hamlet_at(hs.cx, hs.cz, f, -hw + 1, 1, -2, q), hv.beds[hs.role] + rot_face(2, q));
		int dv = hv.decor[hs.role];
		if (dv >= 0) {
			const Vector3i dp = hamlet_at(hs.cx, hs.cz, f, hw - 1, 1, 0, q);
			if (hs.role == 1) { // smith: furnace
				dv += rot_face(1, q);
			} else if (hs.role == 4) { // cook: barrel
				dv = hv.barrel_up;
			}
			h_put(out, origin, dp, dv);
		}
	}

	// `Hamlets._stamp_well`
	void stamp_well(VoxelBuffer &out, const Vector3i &origin, const Structure &s, const Hamlet &hm) const {
		const Vector3i size = out.get_size();
		const int w = s.y - 1;
		const int fence = hv.style[hm.style].fence;
		const int slab = hv.style[hm.style].slab;
		const int water = ids[B_WATER];
		for (int u = -1; u < 2; ++u) {
			for (int v = -1; v < 2; ++v) {
				const V2 p = lane_xz(s.x, s.z, hm.axis, u, v);
				if (h_outside(origin, size, p.x, p.z)) {
					continue;
				}
				if (u == 0 && v == 0) {
					h_put(out, origin, Vector3i(p.x, w - 3, p.z), hv.cobblestone);
					for (int y = w - 2; y < w + 1; ++y) {
						h_put(out, origin, Vector3i(p.x, y, p.z), water);
					}
					for (int y = w + 1; y < w + 4; ++y) {
						h_put(out, origin, Vector3i(p.x, y, p.z), AIR);
					}
					h_put(out, origin, Vector3i(p.x, w + 5, p.z), hv.lantern);
				} else {
					for (int y = w - 3; y < w + 2; ++y) {
						h_put(out, origin, Vector3i(p.x, y, p.z), hv.cobblestone);
					}
					const bool corner = std::abs(u) == 1 && std::abs(v) == 1;
					for (int y = w + 2; y < w + 4; ++y) {
						h_put(out, origin, Vector3i(p.x, y, p.z), corner ? fence : AIR);
					}
				}
				h_put(out, origin, Vector3i(p.x, w + 4, p.z), slab);
			}
		}
	}

	// `_generate_block`.
	void generate_block(VoxelBuffer &out, Vector3i origin) const {
		const Vector3i size = out.get_size();
		const int oy = origin.y;
		if (oy >= WORLD_TOP || oy + size.y <= WORLD_BOTTOM) {
			return;
		}
		if (world_type == WORLD_FLAT) {
			generate_flat(out, origin, size);
			return;
		}
		std::vector<int> heights(size.x * size.z);
		std::vector<int> biomes(size.x * size.z);
		int max_h = -100000;
		int min_h = 100000;
		for (int lz = 0; lz < size.z; ++lz) {
			for (int lx = 0; lx < size.x; ++lx) {
				const int wx = origin.x + lx;
				const int wz = origin.z + lz;
				const int h = height_at(wx, wz);
				const int bi = biome_at(wx, wz, h);
				heights[lz * size.x + lx] = h;
				biomes[lz * size.x + lx] = bi;
				max_h = math::max(max_h, h);
				min_h = math::min(min_h, h);
				fill_column(out, origin, lx, lz, h, bi, size.y);
			}
		}
		if (oy < max_h - 4) {
			carve_caves(out, origin, size, heights);
			if (ravines) {
				carve_ravines(out, origin, size, heights);
			}
			if (cave_biomes && oy < GEODE_TOP) {
				geodes(out, origin, size); // after the caves, so none cuts through one
			}
			if (stone_palette) {
				place_stone_blobs(out, origin, size);
			}
			place_ores(out, origin, size);
		}
		if (oy <= max_h + 1 && oy + size.y > SEA_LEVEL - 2) {
			decorate(out, origin, size, heights, biomes);
			if (reedwood && ids[B_REEDWOOD_CANE] != 0) {
				canes_decorate(out, origin, size, heights, biomes, ids[B_REEDWOOD_CANE]);
			}
		}
		if (seabed && min_h < SEA_LEVEL - 3 && oy <= SEA_LEVEL && oy + size.y > min_h) {
			seabed_decorate(out, origin, size, heights, biomes);
		}
		if (oy + size.y > SEA_LEVEL - 4 && oy <= max_h + 16) {
			place_trees(out, origin, size);
			if (pale_hollows && new_biomes) {
				pale(out, origin, size);
			}
		}
		if (tall_flora && oy <= max_h + 1 && oy + size.y > SEA_LEVEL - 2) {
			flora_decorate(out, origin, size, heights, biomes);
		}
		stamp_structures(out, origin);
	}
};

VoxelGeneratorTobyCraft::VoxelGeneratorTobyCraft() {
	_state = make_state(_settings);
}

VoxelGeneratorTobyCraft::~VoxelGeneratorTobyCraft() {}

int VoxelGeneratorTobyCraft::get_used_channels_mask() const {
	return 1 << VoxelBuffer::CHANNEL_TYPE;
}

std::shared_ptr<const VoxelGeneratorTobyCraft::State> VoxelGeneratorTobyCraft::get_state() const {
	RWLockRead rlock(_lock);
	return _state;
}

std::shared_ptr<const VoxelGeneratorTobyCraft::State> VoxelGeneratorTobyCraft::make_state(const Settings &settings) {
	std::shared_ptr<State> state = std::make_shared<State>();
	state->seed = settings.seed;
	state->world_type = settings.world_type;
	state->new_biomes = settings.new_biomes;
	state->more_biomes = settings.more_biomes;
	state->rivers = settings.rivers;
	state->deep_ocean = settings.deep_ocean;
	state->swamp_clay = settings.swamp_clay;
	state->cave_biomes = settings.cave_biomes;
	state->ravines = settings.ravines;
	state->stone_palette = settings.stone_palette;
	state->aquifers = settings.aquifers;
	state->more_flowers = settings.more_flowers;
	state->cold_fruit = settings.cold_fruit;
	state->seabed = settings.seabed;
	state->glow_pods = settings.glow_pods;
	state->hush = settings.hush;
	state->pale_hollows = settings.pale_hollows;
	state->reedwood = settings.reedwood;
	state->tall_flora = settings.tall_flora;
	// `WorldGen._init`: flat worlds have only surface structures, and only when asked for.
	state->structures_enabled = settings.world_type != WORLD_FLAT || settings.flat_structures;
	state->surface_only = settings.world_type == WORLD_FLAT;
	state->mineshafts = settings.mineshafts;
	state->hamlets = settings.hamlets;
	state->witch_huts = settings.witch_huts;
	for (int i = 0; i < B_COUNT; ++i) {
		state->ids[i] = settings.block_ids.get(String(BLOCK_KEYS[i]), 0);
	}
	state->load_decoration(settings.block_ids);
	state->load_structures(settings.block_ids);
	const PackedInt32Array bands = settings.block_ids.get(String("mesa_bands"), PackedInt32Array());
	for (int i = 0; i < MESA_BAND_COUNT; ++i) {
		state->mesa_bands[i] = i < bands.size() ? bands[i] : 0;
	}
	for (int i = 0; i < settings.ores.size(); ++i) {
		const Array o = settings.ores[i];
		ERR_CONTINUE(o.size() < 5);
		const int voxel = o[0];
		const int under = settings.underrock_ores.get(voxel, -1);
		state->ores.push_back(State::Ore{ voxel, o[1], o[2], o[3], o[4], under });
	}
	for (int i = 0; i < settings.stone_blobs.size(); ++i) {
		const Array o = settings.stone_blobs[i];
		ERR_CONTINUE(o.size() < 4);
		state->stone_blobs.push_back(State::StoneBlob{ o[0], o[1], o[2], o[3] });
	}
	state->setup_noise();
	return state;
}

template <typename F>
void VoxelGeneratorTobyCraft::update_settings(F f) {
	{
		RWLockWrite wlock(_lock);
		f(_settings);
		// Blocks being generated keep the old state until they finish.
		_state = make_state(_settings);
	}
	emit_changed();
}

VoxelGenerator::Result VoxelGeneratorTobyCraft::generate_block(VoxelGenerator::VoxelQueryData input) {
	Result result;
	if (input.lod != 0) {
		return result;
	}
	std::shared_ptr<const State> state = get_state();
	state->generate_block(input.voxel_buffer, input.origin_in_voxels);
	return result;
}

void VoxelGeneratorTobyCraft::set_world_seed(int64_t p_seed) {
	update_settings([p_seed](Settings &s) { s.seed = p_seed; });
}

int64_t VoxelGeneratorTobyCraft::get_world_seed() const {
	RWLockRead rlock(_lock);
	return _settings.seed;
}

void VoxelGeneratorTobyCraft::set_world_type(String p_type) {
	WorldType type = WORLD_DEFAULT;
	for (int i = 0; i < 5; ++i) {
		if (p_type == WORLD_TYPE_NAMES[i]) {
			type = WorldType(i);
		}
	}
	update_settings([type](Settings &s) { s.world_type = type; });
}

String VoxelGeneratorTobyCraft::get_world_type() const {
	RWLockRead rlock(_lock);
	return WORLD_TYPE_NAMES[_settings.world_type];
}

void VoxelGeneratorTobyCraft::set_block_ids(Dictionary ids) {
	update_settings([ids](Settings &s) { s.block_ids = ids.duplicate(); });
}

Dictionary VoxelGeneratorTobyCraft::get_block_ids() const {
	RWLockRead rlock(_lock);
	return _settings.block_ids.duplicate();
}

#define TOBYCRAFT_BOOL_SETTING(m_name)                                                                                 \
	void VoxelGeneratorTobyCraft::set_##m_name(bool enabled) {                                                         \
		update_settings([enabled](Settings &s) { s.m_name = enabled; });                                               \
	}                                                                                                                  \
	bool VoxelGeneratorTobyCraft::get_##m_name() const {                                                               \
		RWLockRead rlock(_lock);                                                                                       \
		return _settings.m_name;                                                                                       \
	}

TOBYCRAFT_BOOL_SETTING(flat_structures)
TOBYCRAFT_BOOL_SETTING(new_biomes)
TOBYCRAFT_BOOL_SETTING(more_biomes)
TOBYCRAFT_BOOL_SETTING(rivers)
TOBYCRAFT_BOOL_SETTING(deep_ocean)
TOBYCRAFT_BOOL_SETTING(swamp_clay)
TOBYCRAFT_BOOL_SETTING(cave_biomes)
TOBYCRAFT_BOOL_SETTING(ravines)
TOBYCRAFT_BOOL_SETTING(stone_palette)
TOBYCRAFT_BOOL_SETTING(aquifers)
TOBYCRAFT_BOOL_SETTING(more_flowers)
TOBYCRAFT_BOOL_SETTING(cold_fruit)
TOBYCRAFT_BOOL_SETTING(seabed)
TOBYCRAFT_BOOL_SETTING(glow_pods)
TOBYCRAFT_BOOL_SETTING(hush)
TOBYCRAFT_BOOL_SETTING(pale_hollows)
TOBYCRAFT_BOOL_SETTING(reedwood)
TOBYCRAFT_BOOL_SETTING(tall_flora)
TOBYCRAFT_BOOL_SETTING(mineshafts)
TOBYCRAFT_BOOL_SETTING(hamlets)
TOBYCRAFT_BOOL_SETTING(witch_huts)

#undef TOBYCRAFT_BOOL_SETTING

void VoxelGeneratorTobyCraft::set_ores(Array ores) {
	update_settings([ores](Settings &s) { s.ores = ores.duplicate(true); });
}

Array VoxelGeneratorTobyCraft::get_ores() const {
	RWLockRead rlock(_lock);
	return _settings.ores.duplicate(true);
}

void VoxelGeneratorTobyCraft::set_stone_blobs(Array blobs) {
	update_settings([blobs](Settings &s) { s.stone_blobs = blobs.duplicate(true); });
}

Array VoxelGeneratorTobyCraft::get_stone_blobs() const {
	RWLockRead rlock(_lock);
	return _settings.stone_blobs.duplicate(true);
}

void VoxelGeneratorTobyCraft::set_underrock_ores(Dictionary ores) {
	update_settings([ores](Settings &s) { s.underrock_ores = ores.duplicate(); });
}

Dictionary VoxelGeneratorTobyCraft::get_underrock_ores() const {
	RWLockRead rlock(_lock);
	return _settings.underrock_ores.duplicate();
}

int VoxelGeneratorTobyCraft::_b_height_at(double x, double z) const {
	std::shared_ptr<const State> state = get_state();
	return state->height_at(x, z);
}

int VoxelGeneratorTobyCraft::_b_biome_at(double x, double z, int h) const {
	std::shared_ptr<const State> state = get_state();
	return state->biome_at(x, z, h);
}

Vector2 VoxelGeneratorTobyCraft::_b_climate(double x, double z) const {
	std::shared_ptr<const State> state = get_state();
	return state->climate(x, z);
}

void VoxelGeneratorTobyCraft::_bind_methods() {
	using Self = VoxelGeneratorTobyCraft;

	ClassDB::bind_method(D_METHOD("set_world_seed", "seed"), &Self::set_world_seed);
	ClassDB::bind_method(D_METHOD("get_world_seed"), &Self::get_world_seed);
	ClassDB::bind_method(D_METHOD("set_world_type", "type"), &Self::set_world_type);
	ClassDB::bind_method(D_METHOD("get_world_type"), &Self::get_world_type);
	ClassDB::bind_method(D_METHOD("set_block_ids", "ids"), &Self::set_block_ids);
	ClassDB::bind_method(D_METHOD("get_block_ids"), &Self::get_block_ids);
	ClassDB::bind_method(D_METHOD("set_flat_structures", "enabled"), &Self::set_flat_structures);
	ClassDB::bind_method(D_METHOD("get_flat_structures"), &Self::get_flat_structures);
	ClassDB::bind_method(D_METHOD("set_new_biomes", "enabled"), &Self::set_new_biomes);
	ClassDB::bind_method(D_METHOD("get_new_biomes"), &Self::get_new_biomes);
	ClassDB::bind_method(D_METHOD("set_more_biomes", "enabled"), &Self::set_more_biomes);
	ClassDB::bind_method(D_METHOD("get_more_biomes"), &Self::get_more_biomes);
	ClassDB::bind_method(D_METHOD("set_rivers", "enabled"), &Self::set_rivers);
	ClassDB::bind_method(D_METHOD("get_rivers"), &Self::get_rivers);
	ClassDB::bind_method(D_METHOD("set_deep_ocean", "enabled"), &Self::set_deep_ocean);
	ClassDB::bind_method(D_METHOD("get_deep_ocean"), &Self::get_deep_ocean);
	ClassDB::bind_method(D_METHOD("set_swamp_clay", "enabled"), &Self::set_swamp_clay);
	ClassDB::bind_method(D_METHOD("get_swamp_clay"), &Self::get_swamp_clay);
	ClassDB::bind_method(D_METHOD("set_cave_biomes", "enabled"), &Self::set_cave_biomes);
	ClassDB::bind_method(D_METHOD("get_cave_biomes"), &Self::get_cave_biomes);

	ClassDB::bind_method(D_METHOD("set_ravines", "enabled"), &Self::set_ravines);
	ClassDB::bind_method(D_METHOD("get_ravines"), &Self::get_ravines);
	ClassDB::bind_method(D_METHOD("set_stone_palette", "enabled"), &Self::set_stone_palette);
	ClassDB::bind_method(D_METHOD("get_stone_palette"), &Self::get_stone_palette);
	ClassDB::bind_method(D_METHOD("set_aquifers", "enabled"), &Self::set_aquifers);
	ClassDB::bind_method(D_METHOD("get_aquifers"), &Self::get_aquifers);
	ClassDB::bind_method(D_METHOD("set_more_flowers", "enabled"), &Self::set_more_flowers);
	ClassDB::bind_method(D_METHOD("get_more_flowers"), &Self::get_more_flowers);
	ClassDB::bind_method(D_METHOD("set_cold_fruit", "enabled"), &Self::set_cold_fruit);
	ClassDB::bind_method(D_METHOD("get_cold_fruit"), &Self::get_cold_fruit);
	ClassDB::bind_method(D_METHOD("set_seabed", "enabled"), &Self::set_seabed);
	ClassDB::bind_method(D_METHOD("get_seabed"), &Self::get_seabed);
	ClassDB::bind_method(D_METHOD("set_glow_pods", "enabled"), &Self::set_glow_pods);
	ClassDB::bind_method(D_METHOD("get_glow_pods"), &Self::get_glow_pods);
	ClassDB::bind_method(D_METHOD("set_hush", "enabled"), &Self::set_hush);
	ClassDB::bind_method(D_METHOD("get_hush"), &Self::get_hush);
	ClassDB::bind_method(D_METHOD("set_pale_hollows", "enabled"), &Self::set_pale_hollows);
	ClassDB::bind_method(D_METHOD("get_pale_hollows"), &Self::get_pale_hollows);
	ClassDB::bind_method(D_METHOD("set_reedwood", "enabled"), &Self::set_reedwood);
	ClassDB::bind_method(D_METHOD("get_reedwood"), &Self::get_reedwood);
	ClassDB::bind_method(D_METHOD("set_tall_flora", "enabled"), &Self::set_tall_flora);
	ClassDB::bind_method(D_METHOD("get_tall_flora"), &Self::get_tall_flora);
	ClassDB::bind_method(D_METHOD("set_mineshafts", "enabled"), &Self::set_mineshafts);
	ClassDB::bind_method(D_METHOD("get_mineshafts"), &Self::get_mineshafts);
	ClassDB::bind_method(D_METHOD("set_hamlets", "enabled"), &Self::set_hamlets);
	ClassDB::bind_method(D_METHOD("get_hamlets"), &Self::get_hamlets);
	ClassDB::bind_method(D_METHOD("set_witch_huts", "enabled"), &Self::set_witch_huts);
	ClassDB::bind_method(D_METHOD("get_witch_huts"), &Self::get_witch_huts);
	ClassDB::bind_method(D_METHOD("set_ores", "ores"), &Self::set_ores);
	ClassDB::bind_method(D_METHOD("get_ores"), &Self::get_ores);
	ClassDB::bind_method(D_METHOD("set_stone_blobs", "blobs"), &Self::set_stone_blobs);
	ClassDB::bind_method(D_METHOD("get_stone_blobs"), &Self::get_stone_blobs);
	ClassDB::bind_method(D_METHOD("set_underrock_ores", "ores"), &Self::set_underrock_ores);
	ClassDB::bind_method(D_METHOD("get_underrock_ores"), &Self::get_underrock_ores);

	ClassDB::bind_method(D_METHOD("height_at", "x", "z"), &Self::_b_height_at);
	ClassDB::bind_method(D_METHOD("biome_at", "x", "z", "height"), &Self::_b_biome_at);
	ClassDB::bind_method(D_METHOD("climate", "x", "z"), &Self::_b_climate);

	ADD_PROPERTY(PropertyInfo(Variant::INT, "world_seed"), "set_world_seed", "get_world_seed");
	ADD_PROPERTY(
			PropertyInfo(
					Variant::STRING, "world_type", PROPERTY_HINT_ENUM, "default,flat,large_biomes,tall_peaks,islands"),
			"set_world_type",
			"get_world_type");
	ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "block_ids"), "set_block_ids", "get_block_ids");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "flat_structures"), "set_flat_structures", "get_flat_structures");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "new_biomes"), "set_new_biomes", "get_new_biomes");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "more_biomes"), "set_more_biomes", "get_more_biomes");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rivers"), "set_rivers", "get_rivers");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "deep_ocean"), "set_deep_ocean", "get_deep_ocean");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "swamp_clay"), "set_swamp_clay", "get_swamp_clay");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cave_biomes"), "set_cave_biomes", "get_cave_biomes");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "ravines"), "set_ravines", "get_ravines");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "stone_palette"), "set_stone_palette", "get_stone_palette");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "aquifers"), "set_aquifers", "get_aquifers");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "more_flowers"), "set_more_flowers", "get_more_flowers");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cold_fruit"), "set_cold_fruit", "get_cold_fruit");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "seabed"), "set_seabed", "get_seabed");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "glow_pods"), "set_glow_pods", "get_glow_pods");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "hush"), "set_hush", "get_hush");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "pale_hollows"), "set_pale_hollows", "get_pale_hollows");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "reedwood"), "set_reedwood", "get_reedwood");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "tall_flora"), "set_tall_flora", "get_tall_flora");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "mineshafts"), "set_mineshafts", "get_mineshafts");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "hamlets"), "set_hamlets", "get_hamlets");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "witch_huts"), "set_witch_huts", "get_witch_huts");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "ores"), "set_ores", "get_ores");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "stone_blobs"), "set_stone_blobs", "get_stone_blobs");
	ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "underrock_ores"), "set_underrock_ores", "get_underrock_ores");
}

} // namespace zylann::voxel
