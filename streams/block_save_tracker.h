#ifndef VOXEL_BLOCK_SAVE_TRACKER_H
#define VOXEL_BLOCK_SAVE_TRACKER_H

#include "../util/containers/std_unordered_map.h"
#include "../util/containers/std_vector.h"
#include "../util/math/vector3i.h"
#include "../util/thread/mutex.h"
#include <atomic>
#include <cstdint>
#include <memory>

namespace zylann {
class AsyncDependencyTracker;
}

namespace zylann::voxel {

// Fork patch: knows the saves of the blocks of a terrain that are pending or failed. Shared by the terrain, its saving
// tasks and `VoxelSaveCompletionTracker`. Thread-safe.
// - Several saves of the same block can be pending, and they may not run in the order they were scheduled. This tells
//   which ones must not be written, because a newer one already was.
// - It remembers which blocks are not saved because their last save failed, until they are saved again. A block with a
//   save in progress is not a failure.
// - Groups tell when all saves that were pending at some moment have ended, so the stream can be flushed after them.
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
	// Returns the trackers of the groups that have no pending save left. The caller must flush the stream for each of
	// them, then complete it, see `flush_stream_and_complete`.
	StdVector<std::shared_ptr<AsyncDependencyTracker>> end_save(const Block &block, uint64_t save_id, bool success);

	// Makes a new tracker follow all saves that are pending now, and one flush of the stream after them. Saves that
	// begin later are not included. The tracker fails if the last version of a block these saves had to write could not
	// be written, or if a block failed before and is not being saved again.
	// Returns false if no save is pending. Then no save will end the group, so the caller must schedule the flush.
	bool add_group(std::shared_ptr<AsyncDependencyTracker> tracker);

	// Tells if a group waits for the given pending save. Does not lock, because the task runner asks this for each save
	// every time it sorts its tasks, while other threads wait for it.
	bool is_awaited(const uint64_t save_id) const {
		return save_id <= _last_awaited_save_id;
	}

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

	struct Group {
		std::shared_ptr<AsyncDependencyTracker> tracker;
		// Saves with a higher ID began later, and are not included
		uint64_t last_save_id;
		unsigned int pending_count;
		// Blocks that are not written, with the newest save that failed
		StdUnorderedMap<Block, uint64_t, BlockHasher> failed_saves;
	};

	StdVector<Group> _groups;
	uint64_t _last_save_id = 0;
	// Groups include all saves that are pending when they are added, so a pending save is in a group if its ID is not
	// higher than this one. Never decreases.
	std::atomic_uint64_t _last_awaited_save_id = { 0 };
	unsigned int _pending_count = 0;
	BinaryMutex _mutex;
};

} // namespace zylann::voxel

#endif // VOXEL_BLOCK_SAVE_TRACKER_H
