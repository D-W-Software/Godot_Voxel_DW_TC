#include "path_search.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/profiling.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

// A* visits cells in the order of the cost of the way to them, plus an estimate of the cost from there to the target.
//
// The estimate is the length of the way without obstacles, times the lowest factor a step of this agent can have (see
// `PathSteps::get_lowest_cost`), rounded down. Steps are at least as long as the distance they cover, and their costs
// are rounded up. So the estimate never decreases by more than the cost of a step. It follows that it is never too high,
// and that the cheapest way to a cell is known when the cell is visited, so it is never visited again.
//
// If estimates are equal, the cell nearer to the target comes first, then the one that was found first. If two ways to a
// cell cost the same, the first one is kept. Everything is in whole numbers, so that is the same everywhere.

namespace zylann::voxel {

namespace {

constexpr int32_t VOXEL_SIZE = PathVoxels::VOXEL_SIZE;

// How far from the start and the target to search for a place to stand, even if the agent can't climb or drop. Positions
// of characters are rarely exact.
constexpr int32_t MIN_STAND_DISTANCE = VOXEL_SIZE / 10;

// Farther than any terrain, and still far from the limits of integers
constexpr int64_t MAX_COORDINATE = static_cast<int64_t>(1) << 30;

struct SplitCoordinate {
	int64_t voxel;
	int32_t units;
};

SplitCoordinate split_coordinate(const double x) {
	const double limit = static_cast<double>(MAX_COORDINATE);
	const double clamped_x = math::clamp(x, -limit, limit);
	const double voxel = std::floor(clamped_x);
	SplitCoordinate s;
	s.voxel = static_cast<int64_t>(voxel);
	s.units = static_cast<int32_t>(std::floor((clamped_x - voxel) * VOXEL_SIZE + 0.5));
	if (s.units >= VOXEL_SIZE) {
		s.units -= VOXEL_SIZE;
		++s.voxel;
	}
	return s;
}

struct ColumnCoordinate {
	int voxel;
	// How far the agent is from the middle of its columns, in units. At most half a voxel.
	int32_t offset;
};

// Gets which columns the agent is nearest to
ColumnCoordinate get_column(const double x, const int column_count) {
	const SplitCoordinate s = split_coordinate(x);
	const int64_t begin = s.voxel * VOXEL_SIZE + s.units - static_cast<int64_t>(column_count) * VOXEL_SIZE / 2;
	const int64_t shifted_begin = begin + VOXEL_SIZE / 2;
	int64_t voxel = shifted_begin / VOXEL_SIZE;
	if (voxel * VOXEL_SIZE > shifted_begin) {
		--voxel;
	}
	return { static_cast<int>(voxel), static_cast<int32_t>(begin - voxel * VOXEL_SIZE) };
}

inline int32_t floor_to_voxel(const int32_t units) {
	return units >= 0 ? units / VOXEL_SIZE : -((VOXEL_SIZE - 1 - units) / VOXEL_SIZE);
}

// Highest number of blocks a range of voxels can touch
inline unsigned int get_max_touched_blocks(const int size) {
	return (size + 2 * (PathVoxelReader::BLOCK_SIZE - 1)) / PathVoxelReader::BLOCK_SIZE;
}

void merge_boxes(Box3i &box, const Box3i &other) {
	if (box.is_empty()) {
		box = other;
	} else {
		box.merge_with(other);
	}
}

template <typename T>
inline size_t get_capacity_in_bytes(const StdVector<T> &values) {
	return values.capacity() * sizeof(T);
}

} // namespace

// For the functions of heaps from the standard library, which put the largest entry first
bool PathSearch::is_later(const QueueEntry &a, const QueueEntry &b) {
	if (a.cost != b.cost) {
		return a.cost > b.cost;
	}
	if (a.target_length != b.target_length) {
		return a.target_length > b.target_length;
	}
	return a.cell_index > b.cell_index;
}

void PathSearch::start(
		const VoxelData &data,
		std::shared_ptr<const PathVoxels> path_voxels,
		const PathSearchSettings &settings,
		const Vector3 from,
		const Vector3 to
) {
	ZN_PROFILE_SCOPE();

	_is_running = false;
	_is_limited = false;
	_result = PathResult();
	_cells.clear();
	_queue.clear();
	_nearest_index = NO_INDEX;
#ifdef VOXEL_TESTS
	_late_improvement_count = 0;
#endif
	ZN_ASSERT_RETURN(path_voxels != nullptr);
	ZN_ASSERT_RETURN(from.is_finite() && to.is_finite());

	_max_visited_cells = math::clamp(settings.max_visited_cells, 1, PathSearchSettings::MAX_VISITED_CELLS);
	_max_distance = math::clamp(settings.max_distance, 1, PathSearchSettings::MAX_DISTANCE);
	_max_vertical_distance = math::clamp(settings.max_vertical_distance, 1, PathSearchSettings::MAX_DISTANCE);

	_reader.start(data, path_voxels);
	_steps.start(settings.agent, path_voxels, _reader);
	_result.column_count = _steps.get_column_count();

	Cell start;
	start.cell = find_cell(get_position(from));
	if (start.cell.holds == 0) {
		finish(PathResult::STATUS_NO_START, NO_INDEX);
		return;
	}
	_start_position = start.cell.position;

	_target = get_position(to);
	_has_target_cell = false;
	// Otherwise it can't be reached, so there is no need to read voxels there
	if (!is_far_from_start(_target)) {
		const PathCell target_cell = find_cell(_target);
		if (target_cell.holds != 0) {
			_has_target_cell = true;
			_target.voxel = target_cell.position;
			_target.height = target_cell.height;
		}
	}

	const Vector3i size = _steps.get_steps_box(start.cell).size;
	// The number of layers depends on the height in the voxel
	_max_blocks_per_visit =
			get_max_touched_blocks(size.x) * get_max_touched_blocks(size.y + 2) * get_max_touched_blocks(size.z);

	const Vector3i extent(_max_distance, _max_vertical_distance, _max_distance);
	_index_origin = _start_position - extent;
	_index_size = math::ceildiv(extent * 2 + Vector3i(1, 1, 1), INDEX_BLOCK_SIZE);
	_index_blocks.clear();
	_index_blocks.resize(static_cast<size_t>(_index_size.x) * _index_size.y * _index_size.z, NO_INDEX);
	_cell_indices.clear();

	start.target_length = get_target_length(start.cell);
	_cells.push_back(start);
	get_cell_index(_start_position) = 0;
	_nearest_index = 0;
	add_to_queue(0);
	_is_running = true;
}

PathSearch::Position PathSearch::get_position(const Vector3 position) const {
	const ColumnCoordinate x = get_column(position.x, _steps.get_column_count());
	const ColumnCoordinate z = get_column(position.z, _steps.get_column_count());
	const SplitCoordinate y = split_coordinate(position.y);
	Position result;
	result.voxel = Vector3i(x.voxel, static_cast<int>(y.voxel), z.voxel);
	result.offset_x = x.offset;
	result.height = y.units;
	result.offset_z = z.offset;
	return result;
}

// Tells if none of the cells `find_cell` could return is within the limits
bool PathSearch::is_far_from_start(const Position &position) const {
	const Vector3i distance = math::abs(position.voxel - _start_position);
	const int max_height_difference =
			math::max(_steps.get_max_step_up(), _steps.get_max_drop()) / VOXEL_SIZE + 2 + _max_vertical_distance;
	return distance.x > _max_distance + 1 || distance.z > _max_distance + 1 || distance.y > max_height_difference;
}

// Finds the nearest place to stand. If there is none, `holds` is 0.
PathCell PathSearch::find_cell(const Position &position) {
	const int32_t max_up = math::max(_steps.get_max_step_up(), MIN_STAND_DISTANCE);
	const int32_t max_down = math::max(_steps.get_max_drop(), MIN_STAND_DISTANCE);

	PathCell nearest;
	uint64_t nearest_length = 0;

	// If it touches the columns beside it, it may stand on these. That is only likely if they are about as high.
	const int32_t side_gap = _steps.get_side_gap();
	const int neighbor_x = std::abs(position.offset_x) > side_gap ? (position.offset_x > 0 ? 1 : -1) : 0;
	const int neighbor_z = std::abs(position.offset_z) > side_gap ? (position.offset_z > 0 ? 1 : -1) : 0;

	for (int i = 0; i < 4; ++i) {
		const int offset_x = (i & 1) != 0 ? neighbor_x : 0;
		const int offset_z = (i & 2) != 0 ? neighbor_z : 0;
		if (((i & 1) != 0 && neighbor_x == 0) || ((i & 2) != 0 && neighbor_z == 0)) {
			continue;
		}
		const int32_t max_height = position.height + max_up;
		const int32_t min_height = position.height - (i == 0 ? max_down : max_up);
		const uint64_t distance_x = std::abs(offset_x * VOXEL_SIZE - position.offset_x);
		const uint64_t distance_z = std::abs(offset_z * VOXEL_SIZE - position.offset_z);

		for (int layer = floor_to_voxel(max_height); layer >= floor_to_voxel(min_height); --layer) {
			const Vector3i cell_position = position.voxel + Vector3i(offset_x, layer, offset_z);
			merge_boxes(_result.searched_box, _steps.get_cell_box(cell_position));
			const PathCell cell = _steps.get_cell(cell_position);
			if (cell.holds == 0) {
				continue;
			}
			const int32_t height = layer * VOXEL_SIZE + cell.height;
			// Climbing or swimming agents can be anywhere in the voxel
			const bool is_held_here = i == 0 && layer == 0 && (cell.holds & PathCell::HOLD_GROUND) == 0;
			if ((height > max_height || height < min_height) && !is_held_here) {
				continue;
			}
			const uint64_t height_difference = is_held_here ? 0 : std::abs(height - position.height);
			const uint64_t length = distance_x + distance_z + height_difference;
			if (nearest.holds == 0 || length < nearest_length) {
				nearest = cell;
				nearest_length = length;
			}
		}
	}
	return nearest;
}

uint64_t PathSearch::get_target_length(const PathCell &cell) const {
	// They can be far apart
	const int64_t height = (static_cast<int64_t>(_target.voxel.y) - cell.position.y) * VOXEL_SIZE + _target.height -
			static_cast<int32_t>(cell.height);
	return PathSteps::get_length(
			static_cast<uint32_t>(std::abs(static_cast<int64_t>(_target.voxel.x) - cell.position.x)),
			static_cast<uint32_t>(std::abs(static_cast<int64_t>(_target.voxel.z) - cell.position.z)),
			static_cast<uint64_t>(std::abs(height))
	);
}

// Gets where the index of a cell is stored, `NO_INDEX` if it was not found yet. It must be within the limits.
uint32_t &PathSearch::get_cell_index(const Vector3i position) {
	const Vector3i relative = position - _index_origin;
	const Vector3i block_position = relative >> INDEX_BLOCK_SIZE_PO2;
	uint32_t &block_index = _index_blocks[Vector3iUtil::get_zxy_index(block_position, _index_size)];
	if (block_index == NO_INDEX) {
		block_index = static_cast<uint32_t>(_cell_indices.size() / INDEX_BLOCK_VOLUME);
		_cell_indices.resize(_cell_indices.size() + INDEX_BLOCK_VOLUME, NO_INDEX);
	}
	return _cell_indices
			[static_cast<size_t>(block_index) * INDEX_BLOCK_VOLUME +
			 Vector3iUtil::get_zxy_index(relative & (INDEX_BLOCK_SIZE - 1), Vector3iUtil::create(INDEX_BLOCK_SIZE))];
}

void PathSearch::add_to_queue(const uint32_t cell_index) {
	const Cell &cell = _cells[cell_index];
	uint64_t estimate = _steps.get_lowest_cost(cell.target_length);
#ifdef VOXEL_TESTS
	if (!_estimate_enabled) {
		estimate = 0;
	}
#endif
	_queue.push_back(QueueEntry{ cell.cost + estimate, cell.target_length, cell_index });
	std::push_heap(_queue.begin(), _queue.end(), is_later);
}

// Tells if a cell is a better end for a partial way
bool PathSearch::is_nearer(const uint32_t cell_index, const uint32_t other_index) const {
	const Cell &cell = _cells[cell_index];
	const Cell &other = _cells[other_index];
	if (cell.target_length != other.target_length) {
		return cell.target_length < other.target_length;
	}
	if (cell.cost != other.cost) {
		return cell.cost < other.cost;
	}
	return cell_index < other_index;
}

bool PathSearch::run(const unsigned int max_cells) {
	ZN_PROFILE_SCOPE();
	unsigned int visited_count = 0;

	while (_is_running) {
		if (_queue.size() == 0) {
			finish(_is_limited ? PathResult::STATUS_LIMIT : PathResult::STATUS_PARTIAL, _nearest_index);
			break;
		}
		const uint32_t cell_index = _queue.front().cell_index;
		const Cell &cell = _cells[cell_index];
		if (cell.visited) {
			// It was visited with a cheaper way
			std::pop_heap(_queue.begin(), _queue.end(), is_later);
			_queue.pop_back();
			continue;
		}
		if (_has_target_cell && cell.cell.position == _target.voxel) {
			finish(PathResult::STATUS_FOUND, cell_index);
			break;
		}
		if (_result.visited_cell_count >= _max_visited_cells ||
			_reader.get_block_count() + _max_blocks_per_visit > MAX_BLOCKS) {
			finish(PathResult::STATUS_LIMIT, _nearest_index);
			break;
		}
		if (visited_count >= max_cells) {
			break;
		}
		std::pop_heap(_queue.begin(), _queue.end(), is_later);
		_queue.pop_back();
		visit(cell_index);
		++visited_count;
	}

	return !_is_running;
}

void PathSearch::visit(const uint32_t cell_index) {
	_cells[cell_index].visited = true;
	++_result.visited_cell_count;
	if (is_nearer(cell_index, _nearest_index)) {
		_nearest_index = cell_index;
	}
	// By value, because adding cells can move them in memory
	const PathCell path_cell = _cells[cell_index].cell;
	const uint64_t cost = _cells[cell_index].cost;
	merge_boxes(_result.searched_box, _steps.get_steps_box(path_cell));

	FixedArray<PathStep, PathSteps::MAX_STEPS> steps;
	const unsigned int step_count = _steps.get_steps(path_cell, steps);

	for (unsigned int i = 0; i < step_count; ++i) {
		const PathStep &step = steps[i];
		const Vector3i distance = math::abs(step.cell.position - _start_position);
		if (distance.x > _max_distance || distance.z > _max_distance || distance.y > _max_vertical_distance) {
			_is_limited = true;
			continue;
		}
		const uint64_t step_end_cost = cost + step.cost;
		uint32_t &next_index = get_cell_index(step.cell.position);
		if (next_index == NO_INDEX) {
			next_index = static_cast<uint32_t>(_cells.size());
			Cell next;
			next.cell = step.cell;
			next.target_length = get_target_length(step.cell);
			_cells.push_back(next);
		} else if (step_end_cost >= _cells[next_index].cost) {
			continue;
		}
		Cell &next = _cells[next_index];
		if (next.visited) {
#ifdef VOXEL_TESTS
			++_late_improvement_count;
#endif
			continue;
		}
		next.cost = step_end_cost;
		next.previous = cell_index;
		next.action = step.action;
		next.passes_closed = step.passes_closed;
		add_to_queue(next_index);
	}
}

void PathSearch::cancel() {
	if (_is_running) {
		finish(PathResult::STATUS_CANCELLED, NO_INDEX);
	}
}

void PathSearch::finish(const PathResult::Status status, const uint32_t end_index) {
	_is_running = false;
	_result.status = status;

	if (end_index != NO_INDEX) {
		_result.cost = _cells[end_index].cost;

		unsigned int count = 0;
		for (uint32_t i = end_index; i != NO_INDEX; i = _cells[i].previous) {
			++count;
		}
		_result.points.resize(count);

		uint32_t next_index = NO_INDEX;
		for (uint32_t i = end_index; i != NO_INDEX; i = _cells[i].previous) {
			const Cell &cell = _cells[i];
			--count;
			PathResult::Point &point = _result.points[count];
			point.cell = cell.cell;
			point.action = cell.action;
			point.passes_closed = cell.passes_closed;

			if (next_index != NO_INDEX) {
				// Not remembered for each cell, because few of them are in the way
				FixedArray<PathStep, PathSteps::MAX_STEPS> steps;
				const unsigned int step_count = _steps.get_steps(cell.cell, steps);
				for (unsigned int step_index = 0; step_index < step_count; ++step_index) {
					if (steps[step_index].cell.position == _cells[next_index].cell.position) {
						merge_boxes(_result.path_box, _steps.get_step_box(cell.cell, steps[step_index]));
					}
				}
			}
			next_index = i;
		}
		if (_result.points.size() == 1) {
			_result.path_box = _steps.get_cell_box(_cells[end_index].cell.position);
		}
	}

	_reader.finish();
	if (get_capacity() > MAX_KEPT_BYTES) {
		free_buffers();
	}
}

#ifdef VOXEL_TESTS
PathCell PathSearch::testing_get_target_cell() const {
	PathCell cell;
	if (_has_target_cell) {
		cell.position = _target.voxel;
		cell.height = static_cast<uint16_t>(_target.height);
		cell.holds = PathCell::HOLD_GROUND;
	}
	return cell;
}
#endif

size_t PathSearch::get_capacity() const {
	return _reader.get_capacity() + _steps.get_capacity() + get_capacity_in_bytes(_cells) +
			get_capacity_in_bytes(_queue) + get_capacity_in_bytes(_index_blocks) + get_capacity_in_bytes(_cell_indices);
}

void PathSearch::free_buffers() {
	_reader = PathVoxelReader();
	_steps = PathSteps();
	_cells = StdVector<Cell>();
	_queue = StdVector<QueueEntry>();
	_index_blocks = StdVector<uint32_t>();
	_cell_indices = StdVector<uint32_t>();
}

} // namespace zylann::voxel
