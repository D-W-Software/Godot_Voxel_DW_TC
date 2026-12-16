#ifndef VOXEL_GENERATOR_TOBYCRAFT_H
#define VOXEL_GENERATOR_TOBYCRAFT_H

// D-W-Software fork: native port of TobyCraft's terrain generator (`game/features/world/worldgen.gd`).
// It must produce exactly the same voxels as the GDScript generator: every formula below follows the script's,
// in the same order and with the same precision (doubles, with the engine's FastNoiseLite returning floats).

#include "../../storage/voxel_buffer.h"
#include "../../util/godot/classes/fast_noise_lite.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/dictionary.h"
#include "../../util/godot/core/string.h"
#include "../../util/godot/core/vector2.h"
#include "../../util/thread/rw_lock.h"
#include "../voxel_generator.h"

#include <array>
#include <memory>

namespace zylann::voxel {

class VoxelGeneratorTobyCraft : public VoxelGenerator {
	GDCLASS(VoxelGeneratorTobyCraft, VoxelGenerator)

public:
	// Same order as `WorldGen.Biome`.
	enum Biome {
		OCEAN,
		BEACH,
		GRASSLAND,
		FOREST,
		BIRCH_FOREST,
		CONIFEROUS,
		JUNGLE,
		SAVANNA,
		DESERT,
		TUNDRA,
		SWAMP,
		MOUNTAINS,
		MAPLE_FOREST,
		BLOSSOM_GROVE,
		MANGROVE_MIRE,
		SHADE_WOOD,
		REDROCK_MESA,
		FUNGAL_ISLE,
		FROST_SPIRES,
		DAPPLED_FOREST,
		RIVER,
		DEEP_OCEAN,
		MEADOW,
		FLOWER_FIELD,
		WINDSWEPT_HILLS,
		OLD_PINEWOOD,
		SNOWY_PINEWOOD,
		STONY_SHORE,
		SPARSE_JUNGLE,
		BIOME_COUNT
	};

	enum WorldType { //
		WORLD_DEFAULT,
		WORLD_FLAT,
		WORLD_LARGE_BIOMES,
		WORLD_TALL_PEAKS,
		WORLD_ISLANDS
	};

	// Indices into the block id table (keys of the `block_ids` dictionary, in the same order as `BLOCK_KEYS`).
	enum BlockKey {
		B_STONE,
		B_DIRT,
		B_GRASS,
		B_SNOWY_GRASS,
		B_SAND,
		B_DESERT_SAND,
		B_GRAVEL,
		B_CLAY,
		B_SANDSTONE,
		B_DESERT_STONE,
		B_BEDROCK,
		B_ICE,
		B_WATER,
		B_SNOW_BLOCK,
		B_UNDERROCK,
		B_MUD,
		B_FUNGAL_TURF,
		B_RED_SAND,
		B_LAVA,
		B_TALL_GRASS,
		B_FERN,
		B_DEAD_BUSH,
		B_CACTUS,
		B_REEDS,
		B_REEDWOOD_CANE,
		B_MANGROVE_ROOTS,
		B_PACKED_ICE,
		B_BLUE_ICE,
		B_BLOSSOM_PETALS,
		B_LEAF_LITTER,
		B_MUSHROOM_STEM,
		B_BROWN_MUSHROOM_CAP,
		B_RED_MUSHROOM_CAP,
		B_EMBER_TURF,
		B_GLOOM_TURF,
		B_MOSS_BLOCK,
		B_MOSS_CARPET,
		B_GLOW_VINE,
		B_GLOW_VINE_BERRIES,
		B_SPIRE_STONE,
		B_SPIRE,
		B_HANGING_SPIRE,
		B_SULFUR_ROCK,
		B_CINNABAR,
		B_SULFUR_SPIKE,
		B_GEODE_CRUST,
		B_GEODE_RIND,
		B_CHIME_CRYSTAL,
		B_BUDDING_CHIME,
		B_CHIME_BUD,
		B_CHIME_CLUSTER,
		B_HUSHMOSS,
		B_LISTENER,
		B_WAILER,
		B_HUSH_HEART,
		B_PALE_MOSS,
		B_STILLWOOD_HEART,
		B_KELPWEED,
		B_SEAGRASS,
		B_GLOW_POD,
		B_COUNT
	};

	static constexpr int MESA_BAND_COUNT = 12;

	VoxelGeneratorTobyCraft();
	~VoxelGeneratorTobyCraft();

	int get_used_channels_mask() const override;
	Result generate_block(VoxelGenerator::VoxelQueryData input) override;

	void set_world_seed(int64_t p_seed);
	int64_t get_world_seed() const;

	void set_world_type(String p_type);
	String get_world_type() const;

	void set_flat_structures(bool enabled);
	bool get_flat_structures() const;

	void set_block_ids(Dictionary ids);
	Dictionary get_block_ids() const;

	void set_new_biomes(bool enabled);
	bool get_new_biomes() const;

	void set_more_biomes(bool enabled);
	bool get_more_biomes() const;

	void set_rivers(bool enabled);
	bool get_rivers() const;

	void set_deep_ocean(bool enabled);
	bool get_deep_ocean() const;

	void set_swamp_clay(bool enabled);
	bool get_swamp_clay() const;

	void set_cave_biomes(bool enabled);
	bool get_cave_biomes() const;

	void set_ravines(bool enabled);
	bool get_ravines() const;

	void set_stone_palette(bool enabled);
	bool get_stone_palette() const;

	void set_aquifers(bool enabled);
	bool get_aquifers() const;

	void set_more_flowers(bool enabled);
	bool get_more_flowers() const;

	void set_cold_fruit(bool enabled);
	bool get_cold_fruit() const;

	void set_seabed(bool enabled);
	bool get_seabed() const;

	void set_glow_pods(bool enabled);
	bool get_glow_pods() const;

	void set_hush(bool enabled);
	bool get_hush() const;

	void set_pale_hollows(bool enabled);
	bool get_pale_hollows() const;

	void set_reedwood(bool enabled);
	bool get_reedwood() const;

	void set_tall_flora(bool enabled);
	bool get_tall_flora() const;

	void set_mineshafts(bool enabled);
	bool get_mineshafts() const;

	void set_hamlets(bool enabled);
	bool get_hamlets() const;

	void set_witch_huts(bool enabled);
	bool get_witch_huts() const;
	void set_explorer_sites(bool enabled);
	bool get_explorer_sites() const;
	void set_sifting(bool enabled);
	bool get_sifting() const;
	void set_fallen_gates(bool enabled);
	bool get_fallen_gates() const;
	void set_tidewatch(bool enabled);
	bool get_tidewatch() const;
	void set_burrow_mites(bool enabled);
	bool get_burrow_mites() const;
	void set_old_manors(bool enabled);
	bool get_old_manors() const;
	void set_pack_structures(Array templates);
	Array get_pack_structures() const;

	void set_ores(Array ores);
	Array get_ores() const;

	void set_stone_blobs(Array blobs);
	Array get_stone_blobs() const;

	void set_underrock_ores(Dictionary ores);
	Dictionary get_underrock_ores() const;

	// Immutable state shared by generation threads. Settings changes build a new one.
	struct State;

private:
	static void _bind_methods();

	int _b_height_at(double x, double z) const;
	int _b_biome_at(double x, double z, int h) const;
	Vector2 _b_climate(double x, double z) const;

	template <typename F>
	void update_settings(F f);

	std::shared_ptr<const State> get_state() const;

	struct Settings;
	static std::shared_ptr<const State> make_state(const Settings &settings);

	struct Settings {
		int64_t seed = 12345;
		WorldType world_type = WORLD_DEFAULT;
		bool flat_structures = false;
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
		bool mineshafts = false;
		bool hamlets = false;
		bool witch_huts = false;
		bool explorer_sites = false;
		bool sifting = false;
		bool fallen_gates = false;
		bool tidewatch = false;
		bool burrow_mites = false;
		bool old_manors = false;
		Array pack_structures;
		Dictionary block_ids;
		Array ores;
		Array stone_blobs;
		Dictionary underrock_ores;
	};

	Settings _settings;
	std::shared_ptr<const State> _state;
	RWLock _lock;
};

} // namespace zylann::voxel

#endif // VOXEL_GENERATOR_TOBYCRAFT_H
