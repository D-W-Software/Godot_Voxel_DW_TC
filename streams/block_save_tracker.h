#ifndef VOXEL_BLOCK_SAVE_TRACKER_H
#define VOXEL_BLOCK_SAVE_TRACKER_H

#include "../util/containers/std_unordered_map.h"
#include "../util/math/vector3i.h"
#include "../util/thread/mutex.h"
#include <cstdint>

namespace zylann::voxel {

// Fork patch: knows the saves of the blocks of a terrain that are pending or failed. Shared by the terrain, its saving
// tasks and `VoxelSaveCompletionTracker`. Thread-safe.
// - Several saves of the same block can be pending, and they may not run in the order they were scheduled. This tells
//   which ones must not be written, because a newer one already was.
// - It remembers which blocks are not saved because their last save failed, until they are saved again. A block with a
//   save in progress is not a failure.
// Output of generators is not tracked, because it can be generated again.
class BlockSaveTracker {
public:
	struct Block {
		Vector3i position;
		uint8_t lod_index;
		// Voxels and instances of a block are saved separately
		bool instances;

		bool operator==(const Block &other) const {
			return position == other.position && lod_index == other.lod_index && instances == other.instances;
		}
	};

	// Call this when a save is scheduled. Returns an ID to pass to the other functions. IDs are never 0, increase with
	// each save, and are unique among all trackers.
	uint64_t begin_save(const Block &block);

	// Saving tasks run one at a time, so the result stays right until the calling task ends.
	bool is_newer_save_written(const Block &block, uint64_t save_id) const;

	// Call this once when a save has run. A save that was skipped because a newer one is written is a success.
	void end_save(const Block &block, uint64_t save_id, bool success);

	bool has_failures() const;

	// Tells if the given save failed and no newer one was scheduled since. If so, its data can be saved again.
	bool is_failed(const Block &block, uint64_t save_id) const;

	unsigned int debug_get_block_count() const;

private:
	struct BlockHasher {
		size_t operator()(const Block &block) const {
			return std::hash<Vector3i>()(block.position) ^ (block.lod_index * 2 + (block.instances ? 1 : 0));
		}
	};

	struct State {
		uint64_t last_save_id = 0;
		uint64_t written_save_id = 0;
		unsigned int pending_count = 0;
		// The last save failed
		bool failed = false;
	};

	// Only blocks that have pending saves, or of which the last save failed
	StdUnorderedMap<Block, State, BlockHasher> _blocks;
	unsigned int _failed_count = 0;
	BinaryMutex _mutex;
};

} // namespace zylann::voxel

#endif // VOXEL_BLOCK_SAVE_TRACKER_H
