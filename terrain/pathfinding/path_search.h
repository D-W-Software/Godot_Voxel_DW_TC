#ifndef VOXEL_PATH_SEARCH_H
#define VOXEL_PATH_SEARCH_H

#include "../../util/containers/std_vector.h"
#include "../../util/math/box3i.h"
#include "../../util/math/vector3.h"
#include "path_steps.h"
#include "path_voxel_reader.h"
#include "path_voxels.h"
#include <cstdint>
#include <memory>

namespace zylann::voxel {

class VoxelData;

// Values out of range are clamped where they are used
struct PathSearchSettings {
	static constexpr int MAX_VISITED_CELLS = 1000000;
	static constexpr int MAX_DISTANCE = 256;

	PathAgent agent;
	// The search ends when it has visited that many cells
	int max_visited_cells = 20000;
	// How far cells can be from the first one along X and Z, in voxels
	int max_distance = 32;
	// Same along Y
	int max_vertical_distance = 16;

	inline bool operator==(const PathSearchSettings &other) const {
		return agent == other.agent && max_visited_cells == other.max_visited_cells &&
				max_distance == other.max_distance && max_vertical_distance == other.max_vertical_distance;
	}
};

struct PathResult {
	enum Status : uint8_t { //
		STATUS_FOUND,
		// Everything that can be reached was visited, and the target is not there
		STATUS_PARTIAL,
		// The target was not reached, but maybe it would have been without limits
		STATUS_LIMIT,
		// There is no place to stand at the start
		STATUS_NO_START,
		STATUS_CANCELLED
	};

	struct Point {
		PathCell cell;
		// How it is reached. `ACTION_WALK` at the start.
		PathStep::Action action = PathStep::ACTION_WALK;
		bool passes_closed = false;
	};

	Status status = STATUS_CANCELLED;
	// From start to end. Not empty if a start was found and the search was not cancelled.
	StdVector<Point> points;
	// Columns of voxels the agent covers in each cell
	int column_count = 1;
	// In thousandths
	uint64_t cost = 0;
	unsigned int visited_cell_count = 0;
	// Contains all voxels that can have changed the result
	Box3i searched_box;
	// Contains all voxels that can change a step of the way, or make it impossible
	Box3i path_box;
};

// Finds the cheapest way for an agent, with A*. If the target can't be reached, finds the way to the place nearest to
// it.
//
// The same voxels, settings and positions give the same result on every platform, no matter in how many parts the
// search runs. How it works is described in the source file.
//
// To be used by one thread at a time. Memory is kept for the next search, unless it is a lot.
class PathSearch {
public:
	// Blocks of voxels a search can read
	static constexpr unsigned int MAX_BLOCKS = 1024;
	// If the buffers are larger than this after a search, they are freed
	static constexpr size_t MAX_KEPT_BYTES = 8 * 1024 * 1024;

	// Begins a search, and drops the last one. Positions are those of the feet, in voxels. They must be finite.
	// `data` must stay valid until the search has finished.
	void start(
			const VoxelData &data,
			std::shared_ptr<const PathVoxels> path_voxels,
			const PathSearchSettings &settings,
			const Vector3 from,
			const Vector3 to
	);

	// Visits up to that many cells. Returns true if the search has finished.
	bool run(const unsigned int max_cells);

	// Ends the search with `STATUS_CANCELLED`, unless it has finished
	void cancel();

	inline bool is_running() const {
		return _is_running;
	}

	// Only complete if the search has finished. Can be moved from.
	inline PathResult &get_result() {
		return _result;
	}

	// Bytes of memory that are kept for the next search
	size_t get_capacity() const;

#ifdef VOXEL_TESTS
	// How often a cheaper way was found to a cell that was visited already. Must be 0.
	unsigned int testing_get_late_improvement_count() const {
		return _late_improvement_count;
	}
	// `holds` is 0 if there is none
	PathCell testing_get_target_cell() const;
#endif

private:
	static constexpr int INDEX_BLOCK_SIZE_PO2 = 3;
	static constexpr int INDEX_BLOCK_SIZE = 1 << INDEX_BLOCK_SIZE_PO2;
	static constexpr unsigned int INDEX_BLOCK_VOLUME = INDEX_BLOCK_SIZE * INDEX_BLOCK_SIZE * INDEX_BLOCK_SIZE;
	static constexpr uint32_t NO_INDEX = 0xffffffff;

	// Where an agent is, in a form that doesn't lose precision far from the origin
	struct Position {
		// The cell it is nearest to along X and Z, and the voxel of its feet along Y
		Vector3i voxel;
		// Relative to that cell, in units of `PathVoxels::VOXEL_SIZE`
		int32_t offset_x = 0;
		int32_t height = 0;
		int32_t offset_z = 0;
	};

	struct Cell {
		PathCell cell;
		PathStep::Action action = PathStep::ACTION_WALK;
		bool passes_closed = false;
		bool visited = false;
		// `NO_INDEX` at the start
		uint32_t previous = NO_INDEX;
		// Of the cheapest known way from the start
		uint64_t cost = 0;
		// Length of the way to the target without obstacles
		uint64_t target_length = 0;
	};

	struct QueueEntry {
		// Cost of a way through the cell, which is never too high
		uint64_t cost;
		uint64_t target_length;
		uint32_t cell_index;
	};

	static bool is_later(const QueueEntry &a, const QueueEntry &b);

	Position get_position(const Vector3 position) const;
	PathCell find_cell(const Position &position);
	bool is_far_from_start(const Position &position) const;
	uint64_t get_target_length(const PathCell &cell) const;
	uint32_t &get_cell_index(const Vector3i position);
	void add_to_queue(const uint32_t cell_index);
	void visit(const uint32_t cell_index);
	bool is_nearer(const uint32_t cell_index, const uint32_t other_index) const;
	void finish(const PathResult::Status status, const uint32_t end_index);
	void free_buffers();

	PathVoxelReader _reader;
	PathSteps _steps;
	PathResult _result;
	bool _is_running = false;
	bool _is_limited = false;

	unsigned int _max_visited_cells = 0;
	int _max_distance = 0;
	int _max_vertical_distance = 0;
	unsigned int _max_blocks_per_visit = 0;

	Vector3i _start_position;
	Position _target;
	// If false, there is no place to stand at the target, so it is never reached
	bool _has_target_cell = false;
	uint32_t _nearest_index = NO_INDEX;

	// In the order they were found
	StdVector<Cell> _cells;
	// Binary heap. If a cheaper way to a cell is found, it is added again, and the older entry is skipped later.
	StdVector<QueueEntry> _queue;

	// Where cells are in `_cells`, by position. Split into small blocks, because most positions are never needed.
	StdVector<uint32_t> _index_blocks;
	StdVector<uint32_t> _cell_indices;
	Vector3i _index_origin;
	Vector3i _index_size;

#ifdef VOXEL_TESTS
	unsigned int _late_improvement_count = 0;
#endif
};

} // namespace zylann::voxel

#endif // VOXEL_PATH_SEARCH_H
