#include "voxel_generator_tobycraft.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/funcs.h"

#include <cmath>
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

	std::array<int, B_COUNT> ids;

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

	static inline double noise(const Ref<FastNoiseLite> &n, double x, double z) {
		// GDScript passes its doubles as real_t and gets real_t back.
		return n->get_noise_2d(static_cast<real_t>(x), static_cast<real_t>(z));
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

	// `_generate_flat`, without the plants, trees and structures (not ported yet).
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
	}

	// `_carve_caves`, without the cave biome floors and roofs it collects for `caves.decorate` and
	// `hush_gen.decorate` (decoration, not ported yet): they change no voxel before decoration.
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
				}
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

	// `_generate_block`, up to the ores (geodes, decoration, trees and structures are not ported yet).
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
		int max_h = -100000;
		for (int lz = 0; lz < size.z; ++lz) {
			for (int lx = 0; lx < size.x; ++lx) {
				const int wx = origin.x + lx;
				const int wz = origin.z + lz;
				const int h = height_at(wx, wz);
				const int bi = biome_at(wx, wz, h);
				heights[lz * size.x + lx] = h;
				max_h = math::max(max_h, h);
				fill_column(out, origin, lx, lz, h, bi, size.y);
			}
		}
		if (oy < max_h - 4) {
			carve_caves(out, origin, size, heights);
			if (ravines) {
				carve_ravines(out, origin, size, heights);
			}
			// Chime Geodes (`caves.geodes`, cave_biomes worlds) come here in the script: not ported yet.
			if (stone_palette) {
				place_stone_blobs(out, origin, size);
			}
			place_ores(out, origin, size);
		}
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
	for (int i = 0; i < B_COUNT; ++i) {
		state->ids[i] = settings.block_ids.get(String(BLOCK_KEYS[i]), 0);
	}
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
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "ores"), "set_ores", "get_ores");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "stone_blobs"), "set_stone_blobs", "get_stone_blobs");
	ADD_PROPERTY(PropertyInfo(Variant::DICTIONARY, "underrock_ores"), "set_underrock_ores", "get_underrock_ores");
}

} // namespace zylann::voxel
