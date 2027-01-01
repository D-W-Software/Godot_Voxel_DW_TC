#ifndef VOXEL_BLOCKY_BAKED_LIBRARY_H
#define VOXEL_BLOCKY_BAKED_LIBRARY_H

#include "../../constants/cube_tables.h"
#include "../../util/containers/dynamic_bitset.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/aabb.h"
#include "../../util/math/color.h"
#include "../../util/math/vector2f.h"
#include "../../util/math/vector3f.h"

// This is data directly consumed by the blocky mesher.

namespace zylann::voxel::blocky {

// Limit based on maximum supported by VoxelMesherBlocky.
// Supporting more requires to double the size of voxels (32-bit), but it's a suspicious situation. Minecraft block
// states don't even reach a quarter of that limit. Needing more sounds like it's not the
// right approach.
static constexpr unsigned int MAX_MODELS = 65536;
// Limit related to how we index baked fluids. The index after the last one means "no fluid".
static constexpr unsigned int MAX_FLUIDS = 255;

// Materials must be kept to a minimum. 256 is already a lot, but that only affects performance. This limit is
// the one beyond which the code stops working. Could still be increased in theory (requires some code changes to
// use uint32_t instead of uint16_t), but there is no practical sense doing so.
static constexpr unsigned int MAX_MATERIALS = 65536;

// Convention to mean "nothing".
// Don't assign a non-empty model at this index.
static const uint16_t AIR_ID = 0;
static const uint8_t NULL_FLUID_INDEX = MAX_FLUIDS;
static constexpr uint32_t MAX_SURFACES = 2;
// Fork patch: how many UV offsets a model has for the joined tiles of connected textures.
static constexpr unsigned int CONNECT_UV_OFFSET_COUNT = 4;

// Plain data strictly used by the mesher.
// It becomes distinct because it's going to be used in a multithread environment,
// while the configuration that produced the data can be changed by the user at any time.
// Also, it is lighter than Godot resources.
struct BakedModel {
	struct SideSurface {
		StdVector<Vector3f> positions;
		StdVector<Vector2f> uvs;
		StdVector<int> indices;
		StdVector<float> tangents;
		// Normals aren't stored because they are assumed to be the same for the whole side

		void clear() {
			positions.clear();
			uvs.clear();
			indices.clear();
			tangents.clear();
		}
	};

	struct Surface {
		// Inside part of the model.
		StdVector<Vector3f> positions;
		StdVector<Vector3f> normals;
		StdVector<Vector2f> uvs;
		StdVector<int> indices;
		StdVector<float> tangents;

		uint32_t material_id = 0;
		bool collision_enabled = true;

		void clear() {
			positions.clear();
			normals.clear();
			uvs.clear();
			indices.clear();
			tangents.clear();
			material_id = 0;
			collision_enabled = true;
		}
	};

	struct Model {
		// A model can have up to 2 materials.
		// If more is needed or profiling tells better, we could change it to a vector?
		FixedArray<Surface, MAX_SURFACES> surfaces;
		// Model sides: they are separated because this way we can occlude them easily.
		FixedArray<FixedArray<SideSurface, MAX_SURFACES>, Cube::SIDE_COUNT> sides_surfaces;
		unsigned int surface_count = 0;
		// Cached information to check this case early.
		// Bits are indexed with the Cube::Side enum.
		uint8_t empty_sides_mask = 0;
		uint8_t full_sides_mask = 0;

		// Tells what is the "shape" of each side in order to cull them quickly when in contact with neighbors.
		// Side patterns are still determined based on a combination of all surfaces.
		FixedArray<uint32_t, Cube::SIDE_COUNT> side_pattern_indices;
		// Side culling is all or nothing.
		// If we want to support partial culling with baked models (needed if you do fluids with "staircase"
		// models), we would need another lookup table that given two side patterns, outputs alternate geometry data
		// that is pre-cut. This would require a lot more data and precomputations though, and the cases in
		// which this is needed could make use of different approaches such as procedural generation of the
		// geometry.

		// [side][neighbor_shape_id] => pre-cut SideSurfaces
		// Surface to attempt using when a side passes the visibility test and cutout is enabled.
		// If the SideSurface from this container is empty or not found, fallback on full surface
		FixedArray<StdUnorderedMap<uint32_t, FixedArray<SideSurface, MAX_SURFACES>>, Cube::SIDE_COUNT>
				cutout_side_surfaces;
		// TODO ^ Make it UniquePtr? That array takes space for what is essentially a niche feature

		void clear() {
			for (Surface &surface : surfaces) {
				surface.clear();
			}
			for (FixedArray<SideSurface, MAX_SURFACES> &side_surfaces : sides_surfaces) {
				for (SideSurface &side_surface : side_surfaces) {
					side_surface.clear();
				}
			}
			surface_count = 0;
			empty_sides_mask = 0;
			full_sides_mask = 0;
			fill(side_pattern_indices, 0u);
			for (StdUnorderedMap<uint32_t, FixedArray<SideSurface, MAX_SURFACES>> &surfaces_by_shape :
				 cutout_side_surfaces) {
				surfaces_by_shape.clear();
			}
		}
	};

	// Fork patch: directions followed by the UVs of a side, as `Cube::Side` values.
	// `Cube::g_side_normals` gives them as vectors.
	struct SideUVDirections {
		// Direction in which U increases
		uint8_t right = 0;
		// Direction in which V decreases
		uint8_t up = 0;
	};

	Model model;
	Color color;
	uint8_t transparency_index;
	bool culls_neighbors;
	bool contributes_to_ao;
	bool empty = true;
	bool is_random_tickable;
	bool is_transparent;
	bool cutout_sides_enabled = false;
	uint8_t fluid_index = NULL_FLUID_INDEX;
	uint8_t fluid_level;
	bool lod_skirts;

	uint32_t box_collision_mask;
	uint32_t tags_mask;
	StdVector<AABB> box_collision_aabbs;
	// Fork patch: 0..15 each.
	uint8_t light_emission = 0;
	uint8_t light_opacity = 0;
	// Red, green and blue emission of colored light, see `light::pack_rgb`
	uint16_t light_emission_rgb = 0;
	// Fork patch: chosen by the project, written to vertices for shaders.
	uint16_t shader_data = 0;

	// Fork patch: connected textures. If the group is 0, the model does not connect and everything else is zero.
	uint32_t connect_group = 0;
	// Added to the UVs of connectable sides. Same order as in `VoxelBlockyModel::set_connect_uv_offsets`.
	FixedArray<Vector2f, CONNECT_UV_OFFSET_COUNT> connect_uv_offsets;
	// Sides where each surface is empty or a single quad covering the whole face, with UVs aligned to the axes of the
	// face. The UVs of all surfaces of a side have the same directions.
	// Bits are indexed with the Cube::Side enum.
	uint8_t connectable_sides_mask = 0;
	// Only meaningful for connectable sides.
	FixedArray<SideUVDirections, Cube::SIDE_COUNT> side_uv_directions;

	// Fork patch: resets everything, because models must not get anything from the one baked before with the same ID.
	// Lists of vertices and boxes keep their memory.
	inline void clear() {
		model.clear();
		color = Color();
		transparency_index = 0;
		culls_neighbors = false;
		contributes_to_ao = false;
		empty = true;
		is_random_tickable = false;
		is_transparent = false;
		cutout_sides_enabled = false;
		fluid_index = NULL_FLUID_INDEX;
		fluid_level = 0;
		lod_skirts = false;
		box_collision_mask = 0;
		tags_mask = 0;
		box_collision_aabbs.clear();
		light_emission = 0;
		light_opacity = 0;
		light_emission_rgb = 0;
		shader_data = 0;
		connect_group = 0;
		fill(connect_uv_offsets, Vector2f());
		connectable_sides_mask = 0;
		fill(side_uv_directions, SideUVDirections());
	}
};

struct BakedFluid {
	static constexpr float TOP_HEIGHT = 0.9375f;
	static constexpr float BOTTOM_HEIGHT = 0.0625f;

	struct Surface {
		StdVector<Vector3f> positions;
		StdVector<int> indices;
		StdVector<float> tangents;
		// Normals aren't stored because they are assumed to be the same for the whole side
		// There are no UVs because they are generated for animation

		void clear() {
			positions.clear();
			indices.clear();
			tangents.clear();
		}
	};

	FixedArray<Surface, Cube::SIDE_COUNT> side_surfaces;

	// StdVector<uint16_t> level_model_indices;
	uint32_t material_id = 0;
	uint8_t max_level = 1;
	bool dip_when_flowing_down = false;
	// uint32_t box_collision_mask = 0;
};

struct BakedLibrary {
	// 2D array: { X : pattern A, Y : pattern B } => Does A occlude B
	// Where index is X + Y * pattern count
	DynamicBitset side_pattern_culling;
	unsigned int side_pattern_count = 0;
	// Lots of data can get moved but it's only on load.
	StdVector<BakedModel> models;
	StdVector<BakedFluid> fluids;

	// struct VariantInfo {
	// 	uint16_t type_index;
	// 	FixedArray<uint8_t, 4> attributes;
	// };

	// StdVector<VariantInfo> variant_infos;

	unsigned int indexed_materials_count = 0;

	// Indexed by model ID: 1 if the model blocks the view for mesh block connectivity (see blocky_connectivity.h).
	StdVector<uint8_t> connectivity_opaque;

	// Fork patch: changes every time a library is baked, and is never the same for two libraries. 0 if not baked.
	uint32_t bake_id = 0;

	// Fork patch: bounds of models together, relative to their voxel. The voxel itself is always included.
	// Models that would make them too large are not included, see `generate_models_bounds`.
	Vector3f models_bounds_min;
	Vector3f models_bounds_max = Vector3f(1.f, 1.f, 1.f);
	// Bounds of the other models together
	bool has_too_large_models = false;
	Vector3f too_large_models_bounds_min;
	Vector3f too_large_models_bounds_max = Vector3f(1.f, 1.f, 1.f);

	inline bool has_model(uint32_t i) const {
		return i < models.size();
	}

	inline bool get_side_pattern_occlusion(unsigned int pattern_a, unsigned int pattern_b) const {
#ifdef DEBUG_ENABLED
		CRASH_COND(pattern_a >= side_pattern_count);
		CRASH_COND(pattern_b >= side_pattern_count);
#endif
		return side_pattern_culling.get(pattern_a + pattern_b * side_pattern_count);
	}
};

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_BAKED_LIBRARY_H
