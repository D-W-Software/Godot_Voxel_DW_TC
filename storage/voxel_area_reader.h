#ifndef VOXEL_AREA_READER_H
#define VOXEL_AREA_READER_H

#include "../util/containers/fixed_array.h"
#include "../util/containers/span.h"
#include "../util/math/box_bounds_3i.h"
#include "../util/math/vector3i.h"
#include "../util/thread/spatial_lock_3d.h"
#include "voxel_buffer.h"
#include "voxel_data.h"
#include <cstdint>
#include <limits>

namespace zylann::voxel {

// Fork addition: reads what is loaded in large areas of `VoxelData` at LOD0, block by block. Never calls the generator.

// One channel of a block. Only valid while the block is locked.
struct VoxelBlockView {
	enum State : uint8_t {
		// The block is missing, or is there without voxels, so only the generator could tell what it contains
		STATE_NOT_LOADED,
		// All voxels have the same value
		STATE_UNIFORM,
		STATE_MIXED
	};

	State state = STATE_NOT_LOADED;
	VoxelBuffer::Depth depth = VoxelBuffer::DEPTH_8_BIT;
	// If uniform
	uint64_t uniform_value = 0;
	// If mixed: the voxels of the whole block, in ZXY order
	Span<const uint8_t> bytes;
};

// Calls `void f(const VoxelBlockView &view)` while the block is locked for reading. Only that block is locked, so
// writers wait for one block at most. `f` must not lock or access voxel data in another way.
// `block_position` must be within the bounds of the data.
template <typename F>
void read_loaded_block(VoxelData &data, const Vector3i block_position, const unsigned int channel, F f) {
	// Declared before the lock, so if this is the last reference, voxels are freed after unlocking
	std::shared_ptr<VoxelBuffer> voxels;
	SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i::from_position(block_position));
	// This locks the map only during the lookup
	voxels = data.try_get_block_voxels(block_position);

	VoxelBlockView view;
	if (voxels != nullptr) {
		view.depth = voxels->get_channel_depth(channel);
		if (voxels->get_channel_as_bytes_read_only(channel, view.bytes)) {
			view.state = VoxelBlockView::STATE_MIXED;
		} else {
			view.state = VoxelBlockView::STATE_UNIFORM;
			view.uniform_value = voxels->get_voxel(Vector3i(), channel);
		}
	}
	f(static_cast<const VoxelBlockView &>(view));
}

// Set of voxel values up to 16 bits
class VoxelIdSet {
public:
	static constexpr unsigned int ID_COUNT = 65536;
	// Up to that many IDs are also available as a list, because comparing with each of them is faster then
	static constexpr unsigned int MAX_LISTED_IDS = 4;

	VoxelIdSet() {
		zylann::fill(_bits, uint64_t(0));
	}

	// Returns false if an ID is out of range
	bool add(Span<const int32_t> ids);

	inline bool is_empty() const {
		return _count == 0;
	}

	inline bool is_listed() const {
		return _count <= MAX_LISTED_IDS;
	}

	// Only if `is_listed()`. In no particular order, without duplicates.
	inline Span<const uint16_t> get_list() const {
		return Span<const uint16_t>(_list.data(), _count);
	}

	inline bool contains(const uint64_t id) const {
		return id < ID_COUNT && ((_bits[id >> 6] >> (id & 63)) & 1) != 0;
	}

private:
	FixedArray<uint64_t, ID_COUNT / 64> _bits;
	FixedArray<uint16_t, MAX_LISTED_IDS> _list;
	unsigned int _count = 0;
};

// Heights of columns without a result. The ID is -1 then.
static constexpr int32_t TOP_VOXEL_NOT_LOADED = std::numeric_limits<int32_t>::min();
static constexpr int32_t TOP_VOXEL_NOT_FOUND = std::numeric_limits<int32_t>::min() + 1;

// Finds the highest voxel of each column of a box that has one of the given IDs.
// `dst` gets two numbers per column: height and ID. The column at (dx, dz) starts at index `2 * (dx + dz * size.x)`.
// If a voxel that isn't loaded is met before a match, the result is `TOP_VOXEL_NOT_LOADED`, since a higher match could
// be there. Voxels outside of the bounds count as loaded with value 0.
// The size must be positive and the end of the box must fit in 32 bits.
// `read_voxel_count` is for tests: the number of voxels that were read one by one is added to it.
void find_top_voxels(
		VoxelData &data,
		const Vector3i position,
		const Vector3i size,
		const unsigned int channel,
		const VoxelIdSet &ids,
		Span<int32_t> dst,
		uint64_t *read_voxel_count = nullptr
);

} // namespace zylann::voxel

#endif // VOXEL_AREA_READER_H
