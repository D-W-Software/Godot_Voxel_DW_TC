#ifndef VOXEL_PATH_VOXEL_READER_H
#define VOXEL_PATH_VOXEL_READER_H

#include "../../constants/voxel_constants.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/box3i.h"
#include "path_voxels.h"
#include <cstdint>
#include <limits>
#include <memory>

namespace zylann::voxel {

class VoxelData;

// Gives the voxels of a terrain to a path search. Each data block is copied when it is needed for the first time, under
// one short lock. After that it stays the same until the end of the search, and no lock is needed.
// To be used by one thread at a time. Memory is kept for the next search.
class PathVoxelReader {
public:
	static constexpr int BLOCK_SIZE_PO2 = constants::DEFAULT_BLOCK_SIZE_PO2;
	static constexpr int BLOCK_SIZE = 1 << BLOCK_SIZE_PO2;

	// Begins a search. Forgets all blocks. Both must stay valid until `finish` or the next call of `start`.
	void start(const VoxelData &data, std::shared_ptr<const PathVoxels> path_voxels);

	// Stops using the terrain, but keeps memory for the next search
	void finish();

	// Voxels are given as indices, so that looking them up needs no conditions:
	// - Lower than `get_other_index()`: index in `PathVoxels::voxels`
	// - `get_other_index()`: `PathVoxels::other_voxels`
	// - `get_missing_index()`: not loaded, or outside of the bounds
	inline uint32_t get_other_index() const {
		return _missing_index - 1;
	}
	inline uint32_t get_missing_index() const {
		return _missing_index;
	}

	// Gets voxels from `pos` upwards. Can run the generator of the terrain, but never while holding a lock.
	void read_column(Vector3i pos, unsigned int count, uint32_t *dst);

	inline uint32_t read_voxel(const Vector3i pos) {
		uint32_t index;
		read_column(pos, 1, &index);
		return index;
	}

	// Tells if one of the blocks touched by the box has voxels with a nearby cost. Reads the blocks if needed.
	bool has_nearby_costs(const Box3i voxel_box);

	// How many blocks were needed since `start`, including those that are not loaded
	inline unsigned int get_block_count() const {
		return _blocks.size();
	}

	// Bytes of memory that are kept for the next search
	size_t get_capacity() const;

private:
	static constexpr uint32_t BLOCK_VOLUME = BLOCK_SIZE * BLOCK_SIZE * BLOCK_SIZE;
	static constexpr uint32_t NO_BLOCK = std::numeric_limits<uint32_t>::max();
	static constexpr uint32_t NO_VOXELS = std::numeric_limits<uint32_t>::max();

	struct Block {
		Vector3i position;
		// Where its voxels begin in `_voxels`, in blocks. `NO_VOXELS` if none is loaded.
		uint32_t voxels_index;
		bool has_nearby_costs;
	};

	// The result is only valid until another block is read, because that can move blocks in memory
	inline const Block &get_block(const Vector3i block_position) {
		if (_last_block_index == NO_BLOCK || _blocks[_last_block_index].position != block_position) {
			_last_block_index = find_or_load_block(block_position);
		}
		return _blocks[_last_block_index];
	}

	uint32_t find_or_load_block(const Vector3i block_position);
	Block load_block(const Vector3i block_position);
	void add_to_table(const uint32_t block_index);
	size_t find_slot(const Vector3i block_position) const;

	const VoxelData *_data = nullptr;
	std::shared_ptr<const PathVoxels> _path_voxels;
	uint32_t _missing_index = 1;

	StdVector<Block> _blocks;
	// Hash table with indices of `_blocks`. The size is a power of two. Not a map from the standard library, because
	// those free their memory when they are cleared.
	StdVector<uint32_t> _table;
	// In ZXY order, block after block
	StdVector<uint32_t> _voxels;
	uint32_t _loaded_block_count = 0;

	// Most reads are in the same block as the one before
	uint32_t _last_block_index = NO_BLOCK;

	VoxelBuffer _generated_block = VoxelBuffer(VoxelBuffer::ALLOCATOR_POOL);
};

} // namespace zylann::voxel

#endif // VOXEL_PATH_VOXEL_READER_H
