#ifndef VOXEL_UNREADABLE_BLOCKS_H
#define VOXEL_UNREADABLE_BLOCKS_H

#include "../util/containers/std_unordered_map.h"
#include "../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

// Fork patch: blocks of one LOD that viewers need, but that the stream failed to read. They are not in the voxel data:
// if they were, they would look empty, and edits would be saved over the real ones. They are read again after a while,
// which gets longer with each failure. Times are in milliseconds, given by the caller.
//
// The terrain keeps these blocks in its list of loading blocks while they wait, so nothing else requests them.
class UnreadableBlocks {
public:
	static constexpr uint32_t FIRST_DELAY_MSEC = 500;
	static constexpr uint32_t MAX_DELAY_MSEC = 5000;

	// To be called each time the stream fails to read a block. Returns true if it is the first failure of that block.
	// If it is already waiting, the failure is the one of an older request, and is ignored.
	bool add_failure(const Vector3i position, const uint64_t now);

	// Calls `f(position)` for each block that waited long enough, and has to be requested now. `f` must not change this
	// object.
	template <typename F>
	void process_due_blocks(const uint64_t now, F f) {
		for (auto it = _blocks.begin(); it != _blocks.end(); ++it) {
			Block &block = it->second;
			if (block.waiting && now >= block.next_time) {
				block.waiting = false;
				f(it->first);
			}
		}
	}

	// Forgets blocks that viewers no longer need. `is_needed(position)` tells if they do.
	template <typename F>
	void remove_unneeded(F is_needed) {
		for (auto it = _blocks.begin(); it != _blocks.end();) {
			if (is_needed(it->first)) {
				++it;
			} else {
				it = _blocks.erase(it);
			}
		}
	}

	// To be called when the block got loaded
	inline void remove(const Vector3i position) {
		_blocks.erase(position);
	}

	inline void clear() {
		_blocks.clear();
	}

	inline bool has(const Vector3i position) const {
		return _blocks.find(position) != _blocks.end();
	}

	inline unsigned int size() const {
		return _blocks.size();
	}

private:
	struct Block {
		uint64_t next_time = 0;
		uint32_t next_delay = FIRST_DELAY_MSEC;
		// False while the block is being read again
		bool waiting = false;
	};

	StdUnorderedMap<Vector3i, Block> _blocks;
};

// Fork patch: tells the user about blocks that became unreadable, without printing a message for each of them
class UnreadableBlocksReport {
public:
	static constexpr uint32_t MIN_INTERVAL_MSEC = 5000;

	void add(const Vector3i position, const uint8_t lod_index);
	// Prints a message if there is something to tell and the last one was long enough ago. Returns true if it did.
	bool process(const uint64_t now);

private:
	unsigned int _count = 0;
	uint64_t _next_time = 0;
	Vector3i _example_position;
	uint8_t _example_lod_index = 0;
};

} // namespace zylann::voxel

#endif // VOXEL_UNREADABLE_BLOCKS_H
