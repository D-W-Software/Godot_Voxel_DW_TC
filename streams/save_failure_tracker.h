#ifndef VOXEL_SAVE_FAILURE_TRACKER_H
#define VOXEL_SAVE_FAILURE_TRACKER_H

#include "../util/containers/std_unordered_map.h"
#include "../util/math/vector3i.h"
#include "../util/thread/mutex.h"
#include <cstdint>

namespace zylann::voxel {

// Fork patch: remembers which blocks of a terrain are not saved because their last save failed, until they are saved
// again. A block with a save in progress is not a failure. Shared by the terrain, its saving tasks and
// `VoxelSaveCompletionTracker`. Thread-safe.
class SaveFailureTracker {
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

	// Call this when a save is scheduled. Returns an ID to pass to `end_save`.
	uint64_t begin_save(const Block &block);

	// Call this when a save has run. It has no effect if a newer save of the same block was scheduled.
	void end_save(const Block &block, uint64_t save_id, bool success);

	bool has_failures() const;

private:
	struct BlockHasher {
		size_t operator()(const Block &block) const {
			return std::hash<Vector3i>()(block.position) ^ (block.lod_index * 2 + (block.instances ? 1 : 0));
		}
	};

	struct State {
		uint64_t last_save_id = 0;
		bool failed = false;
	};

	// Blocks of which the last save is in progress or failed
	StdUnorderedMap<Block, State, BlockHasher> _blocks;
	uint64_t _last_save_id = 0;
	unsigned int _failed_count = 0;
	BinaryMutex _mutex;
};

} // namespace zylann::voxel

#endif // VOXEL_SAVE_FAILURE_TRACKER_H
