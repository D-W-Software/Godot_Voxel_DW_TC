#ifndef VOXEL_LIGHT_H
#define VOXEL_LIGHT_H

#include "../util/containers/span.h"
#include "../util/containers/std_unordered_set.h"
#include "../util/containers/std_vector.h"
#include "../util/math/box3i.h"
#include "../util/math/funcs.h"
#include "../util/math/vector2i.h"
#include "../util/thread/spatial_lock_3d.h"
#include "voxel_buffer.h"
#include <memory>

namespace zylann::voxel {

class VoxelData;

// Fork patch (D-W-Software): block light and sky light stored per voxel.
//
// Each voxel stores 8 bits in the light channel: sky light in the high 4 bits, block light in the low 4 bits, both
// from 0 to 15. Colored light stores 16 bits: from the high to the low bits, 4 each for sky light and for red, green
// and blue block light. The depth of the channel tells which of the two a block has, and blocks of both kinds can be
// side by side (after the option is switched, for example), so readers go by the depth: see `unpack`. Light is computed
// from the TYPE channel and a table of per-type emission and opacity:
// - Block light starts at emitting voxels and spreads to neighbors, losing max(1, opacity) levels per voxel.
// - Each color of colored light does the same on its own. The three are computed together.
// - Sky light starts below unloaded space (the open sky) and spreads like block light, except that full sky light
//   (15) goes straight down through voxels of opacity 0 without loss. If the generator gives surface heights
//   (`VoxelGenerator::get_surface_heights`), unloaded space above a voxel counts as open sky only if the voxel is at
//   or above its column's height, so caves whose ground is not loaded stay dark.
// Relighting uses breadth-first removal and addition queues, and only touches voxels whose light can change.
// Light is not saved: it is recomputed when blocks are loaded or edited.
namespace light {

static constexpr VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_DATA5;
static constexpr uint8_t MAX_LEVEL = 15;

static constexpr VoxelBuffer::Depth UNCOLORED_DEPTH = VoxelBuffer::DEPTH_8_BIT;
static constexpr VoxelBuffer::Depth COLORED_DEPTH = VoxelBuffer::DEPTH_16_BIT;

inline bool is_light_depth(VoxelBuffer::Depth depth) {
	return depth == UNCOLORED_DEPTH || depth == COLORED_DEPTH;
}

inline uint8_t get_sky(uint8_t v) {
	return v >> 4;
}

inline uint8_t get_block(uint8_t v) {
	return v & 0xf;
}

inline uint8_t pack(uint8_t sky, uint8_t block) {
	return (sky << 4) | (block & 0xf);
}

// Red, green and blue levels, 4 bits each from the high to the low bits, as in the low 12 bits of colored light
inline uint16_t pack_rgb(uint8_t red, uint8_t green, uint8_t blue) {
	return ((red & 0xf) << 8) | ((green & 0xf) << 4) | (blue & 0xf);
}

inline uint16_t pack_colored(uint8_t sky, uint16_t rgb) {
	return (sky << 12) | (rgb & 0xfff);
}

// Light of a voxel, whatever the format it is stored in
struct Levels {
	uint8_t sky = 0;
	uint8_t red = 0;
	uint8_t green = 0;
	uint8_t blue = 0;

	// Block light without its color: the strongest one
	inline uint8_t get_block() const {
		return math::max(red, math::max(green, blue));
	}
};

inline Levels unpack(uint64_t v, VoxelBuffer::Depth depth) {
	Levels levels;
	if (depth == COLORED_DEPTH) {
		levels.sky = (v >> 12) & 0xf;
		levels.red = (v >> 8) & 0xf;
		levels.green = (v >> 4) & 0xf;
		levels.blue = v & 0xf;
	} else {
		levels.sky = get_sky(static_cast<uint8_t>(v));
		levels.red = get_block(static_cast<uint8_t>(v));
		levels.green = levels.red;
		levels.blue = levels.red;
	}
	return levels;
}

// The position must be inside the buffer.
Levels get_levels(const VoxelBuffer &buffer, Vector3i pos);
// Position in voxels, LOD 0. Dark if there is no block there. Locks the block.
Levels get_levels(VoxelData &data, Vector3i pos);

// Converts values of colored light to the uncolored format.
void remove_color(Span<const uint8_t> src_bytes, StdVector<uint8_t> &dst);

// Copies an area of the light channel like `VoxelBuffer::copy_channel_from`, also if one of the buffers has colored
// light and the other has not: `dst` becomes colored then. Other channel depths must be equal.
void copy_light_from(VoxelBuffer &dst, const VoxelBuffer &src, Vector3i src_min, Vector3i src_max, Vector3i dst_min);

// Light properties per value of the TYPE channel. Types outside the table neither emit nor block light.
struct LightTable {
	StdVector<uint8_t> emission;
	StdVector<uint8_t> opacity;
	// Red, green and blue emission (see `pack_rgb`), only used if `colored`. Types outside of it emit white light.
	StdVector<uint16_t> color;
	// Whether light is computed and stored in the colored format
	bool colored = false;

	inline uint8_t get_emission(uint32_t type) const {
		return type < emission.size() ? emission[type] : 0;
	}

	inline uint8_t get_opacity(uint32_t type) const {
		return type < opacity.size() ? opacity[type] : 0;
	}

	inline uint16_t get_color(uint32_t type) const {
		if (type < color.size()) {
			return color[type];
		}
		const uint8_t level = get_emission(type);
		return pack_rgb(level, level, level);
	}

	inline bool operator==(const LightTable &other) const {
		return emission == other.emission && opacity == other.opacity && color == other.color &&
				colored == other.colored;
	}
};

// Copies a block without its light, to save or send it (light is recomputed by whoever loads it). Does not read the
// light itself, which lighting tasks may be writing. The light channel of the copy always has the default depth,
// because region files only accept blocks of one format.
void copy_without_light(const VoxelBuffer &src, VoxelBuffer &dst);

// Where open sky starts in each column (see `VoxelGenerator::get_surface_heights`, which `relight_box` uses on a
// `VoxelData`). Called from lighting threads.
class SurfaceHint {
public:
	virtual ~SurfaceHint() {}
	// Y of the highest solid voxel of each column of the rectangle (X, Z), row by row along Z. False: no hint.
	virtual bool get_surface_heights(Vector2i origin, Vector2i size, Span<int32_t> out_heights) = 0;
};

// A box of blocks, some of which may be missing (unloaded). Voxels in missing blocks or outside the box don't
// receive or spread light; missing space above a voxel counts as open sky (see `is_open_sky_above`).
// Relighting works on copies: the first time a block is touched, its type and light channels are copied (under a
// short read lock of that one block, if a lock is given), and `write_back` copies the changed light back (under a
// short write lock of each block). So no lock is held while light spreads, and main-thread reads never wait for a
// relight. Only lighting writes the light channel, and lighting tasks never touch the same blocks at once.
// `Light_T` is the format of the light: uint8_t, or uint16_t for colored light. Blocks whose light is stored in another
// format count as dark, and get the format of the grid in `write_back`.
template <typename Light_T>
class LightGrid {
public:
	// `blocks_box` is in block coordinates. Fill `get_blocks()` in ZXY order (see `Vector3iUtil::get_zxy_index`),
	// then call `prepare`.
	void create(Box3i blocks_box, unsigned int block_size_po2, SpatialLock3D *lock = nullptr);

	inline Span<std::shared_ptr<VoxelBuffer>> get_blocks() {
		return to_span(_blocks);
	}

	void prepare();

	// Copies the light of the changed blocks back into their buffers, and changes the format of the light of blocks
	// that were read in another one. Blocks that were written but ended up with the light they had are left alone, and
	// no longer count as changed.
	void write_back();

	inline const Box3i &get_blocks_box() const {
		return _blocks_box;
	}

	inline unsigned int get_block_size_po2() const {
		return _block_size_po2;
	}

	// Positions (in blocks) of the blocks whose light changed. Call after `write_back`.
	void get_changed_blocks(StdVector<Vector3i> &out_positions) const;

	struct Block {
		VoxelBuffer *buffer = nullptr;
		Vector3i position;
		// Whether the channels were copied
		bool loaded = false;
		// Whether the light of the buffer is stored in another format
		bool has_other_format = false;
		// Null while the light is uniform
		Light_T *light = nullptr;
		Light_T light_uniform = 0;
		// Null while the type is uniform
		const uint16_t *types = nullptr;
		uint32_t type_uniform = 0;
		StdVector<Light_T> light_data;
		StdVector<uint16_t> type_data;
	};

	struct Ref {
		Block *block = nullptr;
		unsigned int index = 0;
		unsigned int block_index = 0;
	};

	inline bool get_ref(Vector3i pos, Ref &ref) const {
		const Vector3i bpos = pos >> _block_size_po2;
		if (!_blocks_box.contains(bpos)) {
			return false;
		}
		const unsigned int bi = Vector3iUtil::get_zxy_index(bpos - _blocks_box.position, _blocks_box.size);
		Block &block = _infos[bi];
		if (block.buffer == nullptr) {
			return false;
		}
		if (!block.loaded) {
			load(block);
		}
		ref.block = &block;
		ref.block_index = bi;
		// ZXY, like `VoxelBuffer::get_index`
		ref.index = (pos.y & _block_size_mask) |
				(((pos.x & _block_size_mask) | ((pos.z & _block_size_mask) << _block_size_po2)) << _block_size_po2);
		return true;
	}

	// Whether a block is there, without copying it
	inline bool is_loaded(Vector3i pos) const {
		const Vector3i bpos = pos >> _block_size_po2;
		if (!_blocks_box.contains(bpos)) {
			return false;
		}
		return _infos[Vector3iUtil::get_zxy_index(bpos - _blocks_box.position, _blocks_box.size)].buffer != nullptr;
	}

	inline Light_T get_light(const Ref &ref) const {
		return ref.block->light != nullptr ? ref.block->light[ref.index] : ref.block->light_uniform;
	}

	inline uint32_t get_type(const Ref &ref) const {
		return ref.block->types != nullptr ? ref.block->types[ref.index] : ref.block->type_uniform;
	}

	inline void set_light(const Ref &ref, Light_T v) {
		Block &block = *ref.block;
		if (block.light == nullptr) {
			block.light_data.resize(size_t(1) << (3 * _block_size_po2), block.light_uniform);
			block.light = block.light_data.data();
		}
		block.light[ref.index] = v;
		_changed[ref.block_index] = 1;
	}

	// Sets the light of a whole block whose light is uniform, keeping it uniform.
	void fill_light(Vector3i bpos, Light_T v);

	// Optional: tells where open sky starts in each column. Call after `create`; the hint must outlive the grid.
	// Heights are asked for lazily, one block column at a time, only where the space above a voxel is missing.
	void set_surface_hint(SurfaceHint *hint);

	// Whether the missing space above `pos` counts as open sky: always without a surface hint, otherwise only if
	// `pos` is at or above its column's surface height.
	inline bool is_open_sky_above(Vector3i pos) const {
		if (_surface_hint == nullptr) {
			return true;
		}
		return pos.y >= get_surface_height(pos.x, pos.z);
	}

	// Block at a position in block coordinates (copied), or null if missing.
	inline Block *get_block(Vector3i bpos) const {
		if (!_blocks_box.contains(bpos)) {
			return nullptr;
		}
		Block &block = _infos[Vector3iUtil::get_zxy_index(bpos - _blocks_box.position, _blocks_box.size)];
		if (block.buffer == nullptr) {
			return nullptr;
		}
		if (!block.loaded) {
			load(block);
		}
		return &block;
	}

private:
	static constexpr VoxelBuffer::Depth DEPTH = sizeof(Light_T) == 1 ? UNCOLORED_DEPTH : COLORED_DEPTH;

	void load(Block &block) const;
	bool has_same_light(const Block &block) const;
	int32_t get_surface_height(int x, int z) const;

	struct SurfaceColumn {
		bool fetched = false;
		// False if the generator gave no heights for it: open sky everywhere above
		bool valid = false;
		StdVector<int32_t> heights;
	};

	Box3i _blocks_box;
	unsigned int _block_size_po2 = 0;
	int _block_size_mask = 0;
	SpatialLock3D *_lock = nullptr;
	StdVector<std::shared_ptr<VoxelBuffer>> _blocks;
	mutable StdVector<Block> _infos;
	// Blocks whose copy was written to; after `write_back`, only those whose light is different
	StdVector<uint8_t> _changed;
	SurfaceHint *_surface_hint = nullptr;
	// One per block column of `_blocks_box` (X, Z), filled lazily
	mutable StdVector<SurfaceColumn> _surface_columns;
};

// Recomputes light in `box` (voxel coordinates) and wherever it depends on it. The format of the grid must be the one
// `table.colored` tells. The grid must contain every loaded
// block within `get_relight_padding_in_blocks` blocks around the box horizontally and above it, and every loaded
// block below it (sky light can go down without limit).
template <typename Light_T>
void relight_box(LightGrid<Light_T> &grid, Box3i box, const LightTable &table);

unsigned int get_relight_padding_in_blocks(unsigned int block_size);

// Lowest Y of the loaded blocks of LOD 0, in block coordinates. Returns false if there are none.
bool get_min_loaded_block_y(const VoxelData &data, int &out_min_y);

// Relights `box` (voxel coordinates, LOD 0) in `data`, locking the blocks it touches. `min_block_y` is the lowest
// loaded block Y (see `get_min_loaded_block_y`). Appends the positions of blocks whose light changed.
// Blocks in `unlit_blocks` (if given) are treated as missing: they are loaded but not lit yet, and will be lit from
// their surroundings when their turn comes, so light spreading into them now would be undone and done again.
// Open sky follows the surface heights of `data`'s generator (`VoxelGenerator::get_surface_heights`), or of
// `surface_hint` if given.
// `table.colored` chooses the format of the light. Light around that is stored in the other format counts as dark, so
// after switching, every block must be lit again, and those not done yet must be in `unlit_blocks`.
void relight_box(
		VoxelData &data,
		Box3i box,
		const LightTable &table,
		int min_block_y,
		StdVector<Vector3i> &out_changed_blocks,
		const StdUnorderedSet<Vector3i> *unlit_blocks = nullptr,
		SurfaceHint *surface_hint = nullptr
);

} // namespace light
} // namespace zylann::voxel

#endif // VOXEL_LIGHT_H
