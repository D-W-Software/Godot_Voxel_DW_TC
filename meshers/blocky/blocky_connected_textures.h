#ifndef VOXEL_BLOCKY_CONNECTED_TEXTURES_H
#define VOXEL_BLOCKY_CONNECTED_TEXTURES_H

#include "../../util/containers/fixed_array.h"
#include "../../util/containers/span.h"
#include "blocky_baked_library.h"
#include "voxel_mesher_blocky.h"

namespace zylann::voxel::blocky {

// Tile of each quarter of a side: 0 is the regular tile, N is the tile at `BakedModel::connect_uv_offsets[N - 1]`.
// Quarters are indexed with two bits: 1 if on the right, 2 if on the top (as seen in the texture).
typedef FixedArray<uint8_t, 4> ConnectedQuarterTiles;

inline bool is_connected(const BakedLibrary &library, const uint32_t connect_group, const uint32_t neighbor_id) {
	return neighbor_id < library.models.size() && library.models[neighbor_id].connect_group == connect_group;
}

// Must only be used on connectable sides (see `BakedModel::connectable_sides_mask`). All voxels around the given one
// must be present in the buffer.
template <typename Type_T>
ConnectedQuarterTiles get_connected_quarter_tiles(
		const BakedLibrary &library,
		const BakedModel &voxel,
		const unsigned int side,
		const Span<const Type_T> type_buffer,
		const unsigned int voxel_index,
		const FixedArray<int, Cube::SIDE_COUNT> &side_neighbor_lut
) {
	const BakedModel::SideUVDirections directions = voxel.side_uv_directions[side];
	const int right_offset = side_neighbor_lut[directions.right];
	const int up_offset = side_neighbor_lut[directions.up];
	const uint32_t group = voxel.connect_group;

	// Index 0 is left or down, 1 is right or up
	FixedArray<int, 2> h_offsets;
	h_offsets[0] = -right_offset;
	h_offsets[1] = right_offset;
	FixedArray<int, 2> v_offsets;
	v_offsets[0] = -up_offset;
	v_offsets[1] = up_offset;

	FixedArray<bool, 2> h_connected;
	FixedArray<bool, 2> v_connected;
	for (unsigned int i = 0; i < 2; ++i) {
		h_connected[i] = is_connected(library, group, type_buffer[voxel_index + h_offsets[i]]);
		v_connected[i] = is_connected(library, group, type_buffer[voxel_index + v_offsets[i]]);
	}

	ConnectedQuarterTiles tiles;
	for (unsigned int quarter = 0; quarter < tiles.size(); ++quarter) {
		const unsigned int h = quarter & 1;
		const unsigned int v = quarter >> 1;
		uint8_t tile = (h_connected[h] ? 1 : 0) + (v_connected[v] ? 2 : 0);
		if (tile == 3 && is_connected(library, group, type_buffer[voxel_index + h_offsets[h] + v_offsets[v]])) {
			tile = 4;
		}
		tiles[quarter] = tile;
	}
	return tiles;
}

// Changes the quad of a connectable side that was just appended at the end of `arrays`, so each quarter shows its tile.
// If quarters have different tiles, the quad is replaced by four, with the same shading.
// `index_offset` is the index of the first vertex of the quad.
// `light_component_count` is how many values each vertex has in `arrays.light`, if it has light.
// Returns how many vertices were added.
unsigned int apply_connected_quarter_tiles(
		VoxelMesherBlocky::Arrays &arrays,
		const int index_offset,
		const BakedModel &voxel,
		const unsigned int side,
		const BakedModel::SideSurface &side_surface,
		const unsigned int light_component_count,
		const ConnectedQuarterTiles &tiles
);

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_CONNECTED_TEXTURES_H
