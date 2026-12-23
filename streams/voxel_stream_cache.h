#ifndef VOXEL_STREAM_CACHE_H
#define VOXEL_STREAM_CACHE_H

#include "../storage/voxel_buffer.h"
#include "../util/containers/span.h"
#include "../util/containers/std_unordered_map.h"
#include "../util/memory/memory.h"
#include "../util/thread/rw_lock.h"
#include <atomic>

#ifdef VOXEL_ENABLE_INSTANCER
#include "instance_data.h"
#endif

namespace zylann::voxel {

// In-memory database for voxel streams.
// It allows to cache blocks so we can save to the filesystem later less frequently, or quickly reload recent blocks.
class VoxelStreamCache {
public:
	struct Block {
		Vector3i position;
		int lod;
		// Changes every time something is saved into this block. Never used twice by the same cache.
		uint64_t version = 0;

		// Absence of voxel data can mean two things:
		// - Voxel data has been erased (use case not really implemented yet, but may happen in the future)
		// - Voxel data has never been saved over, so should be left untouched
		bool has_voxels = false;
		bool voxels_deleted = false;

		VoxelBuffer voxels;
#ifdef VOXEL_ENABLE_INSTANCER
		// False if instances have not been saved into this entry, so stored ones should be left untouched. If true,
		// `instances` can still be null, which means stored ones must be removed.
		bool has_instances = false;
		UniquePtr<InstanceBlockData> instances;
#endif

		Block() : voxels(VoxelBuffer::ALLOCATOR_POOL) {}
	};

	// Copies cached block into provided buffer
	bool load_voxel_block(Vector3i position, uint8_t lod_index, VoxelBuffer &out_voxels);

	// Stores provided block into the cache. The cache will take ownership of the provided data.
	// Returns false if the block was not stored.
	bool save_voxel_block(Vector3i position, uint8_t lod_index, VoxelBuffer &voxels);

#ifdef VOXEL_ENABLE_INSTANCER
	// Copies cached data into the provided pointer. A new instance will be made if found.
	bool load_instance_block(Vector3i position, uint8_t lod_index, UniquePtr<InstanceBlockData> &out_instances);

	// Stores provided block into the cache. The cache will take ownership of the provided data.
	void save_instance_block(Vector3i position, uint8_t lod_index, UniquePtr<InstanceBlockData> instances);
#endif

	unsigned int get_indicative_block_count() const;

	// Identifies the state a block had when it was read from the cache
	struct BlockVersion {
		Vector3i position;
		uint8_t lod_index;
		uint64_t version;
	};

	// Calls `bool f(const Block &)` on every block, until it returns false. The cache must not be modified by `f`.
	// To write the cache somewhere else, save blocks with this function, then remove them with `erase_blocks` once they
	// are safely stored. Until then they can still be loaded from the cache.
	template <typename F>
	void for_each_block(F f) const {
		for (unsigned int lod_index = 0; lod_index < _cache.size(); ++lod_index) {
			const Lod &lod = _cache[lod_index];
			RWLockRead rlock(lod.rw_lock);
			for (auto it = lod.blocks.begin(); it != lod.blocks.end(); ++it) {
				const Block &block = it->second;
				if (!f(block)) {
					return;
				}
			}
		}
	}

	// Removes the given blocks, except those that were saved again since the given version.
	void erase_blocks(Span<const BlockVersion> blocks);

	void clear();

private:
	struct Lod {
		// Not using pointers for values, since unordered_map does not invalidate pointers to values
		StdUnorderedMap<Vector3i, Block> blocks;
		RWLock rw_lock;
	};

	FixedArray<Lod, constants::MAX_LOD> _cache;
	std::atomic_uint32_t _count = { 0 };
	std::atomic_uint64_t _last_version = { 0 };
};

} // namespace zylann::voxel

#endif // VOXEL_STREAM_CACHE_H
