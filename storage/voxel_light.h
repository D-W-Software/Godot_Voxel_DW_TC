#ifndef VOXEL_LIGHT_H
#define VOXEL_LIGHT_H

#include "../util/containers/std_vector.h"
#include "../util/math/box3i.h"
#include "voxel_buffer.h"
#include <memory>

namespace zylann::voxel {

class VoxelData;

// Fork patch (D-W-Software): block light and sky light stored per voxel.
//
// Each voxel stores 8 bits in the light channel: sky light in the high 4 bits, block light in the low 4 bits, both
// from 0 to 15. Light is computed from the TYPE channel and a table of per-type emission and opacity:
// - Block light starts at emitting voxels and spreads to neighbors, losing max(1, opacity) levels per voxel.
// - Sky light starts below unloaded space (the open sky) and spreads like block light, except that full sky light
//   (15) goes straight down through voxels of opacity 0 without loss.
// Relighting uses breadth-first removal and addition queues, and only touches voxels whose light can change.
// Light is not saved: it is recomputed when blocks are loaded or edited.
namespace light {

static constexpr VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_DATA5;
static constexpr uint8_t MAX_LEVEL = 15;

inline uint8_t get_sky(uint8_t v) {
	return v >> 4;
}

inline uint8_t get_block(uint8_t v) {
	return v & 0xf;
}

inline uint8_t pack(uint8_t sky, uint8_t block) {
	return (sky << 4) | (block & 0xf);
}

// Light properties per value of the TYPE channel. Types outside the table neither emit nor block light.
struct LightTable {
	StdVector<uint8_t> emission;
	StdVector<uint8_t> opacity;

	inline uint8_t get_emission(uint32_t type) const {
		return type < emission.size() ? emission[type] : 0;
	}

	inline uint8_t get_opacity(uint32_t type) const {
		return type < opacity.size() ? opacity[type] : 0;
	}
};

// A box of blocks, some of which may be missing (unloaded). Voxels in missing blocks or outside the box don't
// receive or spread light; missing space above a voxel counts as open sky.
class LightGrid {
public:
	// `blocks_box` is in block coordinates. Fill `get_blocks()` in ZXY order (see `Vector3iUtil::get_zxy_index`).
	void create(Box3i blocks_box, unsigned int block_size_po2);

	inline Span<std::shared_ptr<VoxelBuffer>> get_blocks() {
		return to_span(_blocks);
	}

	inline const Box3i &get_blocks_box() const {
		return _blocks_box;
	}

	// Positions (in blocks) of the blocks whose light changed.
	void get_changed_blocks(StdVector<Vector3i> &out_positions) const;

	struct Ref {
		VoxelBuffer *buffer = nullptr;
		Vector3i rpos;
		unsigned int block_index = 0;
	};

	inline bool get_ref(Vector3i pos, Ref &ref) const {
		const Vector3i bpos = pos >> _block_size_po2;
		if (!_blocks_box.contains(bpos)) {
			return false;
		}
		const unsigned int bi = Vector3iUtil::get_zxy_index(bpos - _blocks_box.position, _blocks_box.size);
		VoxelBuffer *buffer = _blocks[bi].get();
		if (buffer == nullptr) {
			return false;
		}
		ref.buffer = buffer;
		ref.block_index = bi;
		ref.rpos = Vector3i(pos.x & _block_size_mask, pos.y & _block_size_mask, pos.z & _block_size_mask);
		return true;
	}

	inline bool is_loaded(Vector3i pos) const {
		Ref ref;
		return get_ref(pos, ref);
	}

	inline uint8_t get_light(const Ref &ref) const {
		return ref.buffer->get_voxel(ref.rpos, CHANNEL);
	}

	inline uint32_t get_type(const Ref &ref) const {
		return ref.buffer->get_voxel(ref.rpos, VoxelBuffer::CHANNEL_TYPE);
	}

	inline void set_light(const Ref &ref, uint8_t v) {
		ref.buffer->set_voxel(v, ref.rpos, CHANNEL);
		_changed[ref.block_index] = 1;
	}

private:
	Box3i _blocks_box;
	unsigned int _block_size_po2 = 0;
	int _block_size_mask = 0;
	StdVector<std::shared_ptr<VoxelBuffer>> _blocks;
	StdVector<uint8_t> _changed;
};

// Recomputes light in `box` (voxel coordinates) and wherever it depends on it. The grid must contain every loaded
// block within `get_relight_padding_in_blocks` blocks around the box horizontally and above it, and every loaded
// block below it (sky light can go down without limit).
void relight_box(LightGrid &grid, Box3i box, const LightTable &table);

unsigned int get_relight_padding_in_blocks(unsigned int block_size);

// Lowest Y of the loaded blocks of LOD 0, in block coordinates. Returns false if there are none.
bool get_min_loaded_block_y(const VoxelData &data, int &out_min_y);

// Relights `box` (voxel coordinates, LOD 0) in `data`, locking the blocks it touches. `min_block_y` is the lowest
// loaded block Y (see `get_min_loaded_block_y`). Appends the positions of blocks whose light changed.
void relight_box(
		VoxelData &data,
		Box3i box,
		const LightTable &table,
		int min_block_y,
		StdVector<Vector3i> &out_changed_blocks
);

} // namespace light
} // namespace zylann::voxel

#endif // VOXEL_LIGHT_H
