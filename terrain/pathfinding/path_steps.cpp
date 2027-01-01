#include "path_steps.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/profiling.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

// Rules
//
// Lengths are in units of `PathVoxels::VOXEL_SIZE` per voxel. An agent has a width W, a height H, a highest step S and
// a deepest drop D. It covers N x N columns (N is W in voxels, rounded up) and is in the middle of them.
//
// Every overlap counts as obstacle, but it takes one of `MIN_GROUND_OVERLAP` along both axes to carry the agent. So a
// box that is smaller by that much on each side touches nothing else than what carries it.
//
// Standing: the feet are on the highest box within the voxel of the cell that has free space above. If there is none,
// they are at the bottom of the voxel, if a climbable voxel (there or right below) or the surface of a liquid holds the
// agent. Refused voxels may neither touch the body nor be right below the feet. A liquid may only touch the body in the
// voxel of the feet, and only if there is no liquid right above, even if the agent is too low to touch that.
//
// Walking: the body moves straight to the target. Its path is split where it begins or ends to touch a box, or to be
// carried by it. In each part, it is checked for both extremes:
// - It has fallen down onto the highest box that carries it. From there, it must be able to climb everything that is in
//   the way, by at most S. A box it has left no longer counts. Closed voxels can't be climbed, and boxes that begin
//   above its head stop it from climbing if it would touch them. Closed voxels don't stop a fall either, so none that
//   it overlaps enough to be carried may be higher than what carries it.
// - It has not fallen yet. If something is in the way there that is too high to climb, it waits until it has fallen.
//   This is allowed for heights it could climb, but deeper drops need free space sideways at the upper height, and then
//   straight down.
// `VoxelBoxMover` may do either of both, or something between, depending on speed and gravity.
// Each part takes some time. A box that would carry the agent only for a single moment never does, so the agent can't
// have left it either: it stays an obstacle.
// At the end, the agent may have to fall beside a box it has left. It must not overlap that by `MIN_HANGING_OVERLAP` or
// more, or it could lie on its edge forever. This only matters there, as the agent moves away from edges on its way.
// Diagonal steps also need free space at both corners, because the box mover moves along one axis after the other. If
// it is stopped while falling, it slides away from the diagonal, so nothing may be in the way after a fall. If it meets
// boxes of different heights at once, it can slide beside the higher one until its next motion, and only climbs that
// one then. So what carries it must be long enough for that, and no closed voxel may be there, as it would not stop it.
// It can be at a corner with the feet at the lower end of the step, so a liquid may only be in the voxel of those.
//
// From something that holds the agent, or to it if it can't walk there: sideways at the same height, then down. If
// that is not free, up onto ground that is at most one voxel higher.

namespace zylann::voxel {

namespace {

constexpr int32_t VOXEL_SIZE = PathVoxels::VOXEL_SIZE;

// A box that is moved is 0.01 voxels smaller than the agent on each side. Rounded down.
constexpr int32_t MOVED_BOX_MARGIN = VOXEL_SIZE / 100;
// How much an overlap can change because the agent and boxes are rounded to whole units, by up to half a unit each
constexpr int32_t MAX_ROUNDING = 1;
// From here on, a moved box surely overlaps too, so it is carried
constexpr int32_t MIN_GROUND_OVERLAP = MOVED_BOX_MARGIN + 1 + MAX_ROUNDING;
// Below this, a moved box surely overlaps nothing, so it falls. Between both, it may do either.
constexpr int32_t MIN_HANGING_OVERLAP = MOVED_BOX_MARGIN + 1 - MAX_ROUNDING;
// The head has to be in the way of a box by that much to climb it. Same for a box that is 0.02 lower than the agent.
constexpr int32_t MIN_CLIMB_OVERLAP = 2 * MIN_GROUND_OVERLAP;
// A bit more than 0.1 voxels: how far a box can slide with one motion, if none is longer than that
constexpr int32_t MAX_SLIDE = 410;

// Costs in `VoxelInfo` are in millionths
constexpr uint64_t INFO_COST_ONE = static_cast<uint64_t>(PathVoxels::COST_ONE) * PathVoxels::COST_ONE;
// Highest factor for the length of a step, in millionths. It is 10000, and keeps numbers small enough.
constexpr uint64_t MAX_COST_FACTOR = 10000 * INFO_COST_ONE;

// Factor for the length of a step, in millionths
inline uint64_t get_factor(const uint64_t ground_cost, const uint64_t body_cost) {
	// Both are at most 1e10. The product only has to be exact if it is not limited.
	return ground_cost > MAX_COST_FACTOR * INFO_COST_ONE / body_cost
			? MAX_COST_FACTOR
			: math::min((ground_cost * body_cost + INFO_COST_ONE - 1) / INFO_COST_ONE, MAX_COST_FACTOR);
}

inline int32_t to_units(const float length) {
	return static_cast<int32_t>(std::floor(static_cast<double>(length) * VOXEL_SIZE + 0.5));
}

inline float clamp_length(const float length, const float min_length, const float max_length) {
	// Also for NaN
	return length >= min_length ? math::min(length, max_length) : min_length;
}

inline int ceil_to_layers(const int32_t height) {
	return (height + VOXEL_SIZE - 1) / VOXEL_SIZE;
}

inline int floor_to_layer(const int32_t height) {
	return height >= 0 ? height / VOXEL_SIZE : -ceil_to_layers(-height);
}

struct TimeRange {
	int32_t begin;
	int32_t end;
};

// Gets when something from `body_min` to `body_max` that moves in a direction overlaps an obstacle by more than
// `overlap`
TimeRange get_overlap_time(
		const int32_t body_min,
		const int32_t body_max,
		const int direction,
		const int32_t obstacle_min,
		const int32_t obstacle_max,
		const int32_t overlap
) {
	static constexpr int32_t ALWAYS = std::numeric_limits<int32_t>::max();
	const int32_t before = obstacle_min + overlap - body_max;
	const int32_t after = obstacle_max - overlap - body_min;
	if (obstacle_max - obstacle_min < overlap) {
		return { ALWAYS, -ALWAYS };
	}
	if (direction > 0) {
		return { before, after };
	}
	if (direction < 0) {
		return { -after, -before };
	}
	// Without margin, just touching is no overlap
	const bool overlaps = overlap > 0 ? (before <= 0 && after >= 0) : (before < 0 && after > 0);
	return overlaps ? TimeRange{ -ALWAYS, ALWAYS } : TimeRange{ ALWAYS, -ALWAYS };
}

} // namespace

bool PathAgent::operator==(const PathAgent &other) const {
	return width == other.width && height == other.height && max_step_up == other.max_step_up &&
			max_drop == other.max_drop && can_climb == other.can_climb && can_swim == other.can_swim &&
			can_pass_closed == other.can_pass_closed && refused_groups == other.refused_groups &&
			group_costs == other.group_costs;
}

void PathSteps::set_agent(const PathAgent &agent) {
	_agent = agent;
	// Even, so that the agent is exactly in the middle of its columns
	_width = to_units(clamp_length(agent.width, PathAgent::MIN_SIZE, PathAgent::MAX_WIDTH) * 0.5f) * 2;
	_height = to_units(clamp_length(agent.height, PathAgent::MIN_SIZE, PathAgent::MAX_HEIGHT));
	// The voxel above the feet tells if they are at the surface of a liquid, even if the agent is too low to touch it
	_checked_height = _agent.can_swim ? math::max(_height, VOXEL_SIZE + 1) : _height;
	_max_step_up = to_units(clamp_length(agent.max_step_up, 0, PathAgent::MAX_STEP_UP));
	_max_drop = to_units(clamp_length(agent.max_drop, 0, PathAgent::MAX_DROP));
	_max_rise = math::max(_max_step_up, VOXEL_SIZE);
	_column_count = ceil_to_layers(_width);
	_side_gap = (_column_count * VOXEL_SIZE - _width) / 2;
	_can_be_quick = _side_gap + MAX_SLIDE <= VOXEL_SIZE - _side_gap - MIN_GROUND_OVERLAP;
}

PathSteps::VoxelInfo PathSteps::get_info(const PathVoxels::Voxel &voxel) const {
	VoxelInfo info;
	info.kind = voxel.kind;
	info.nearby_cost = voxel.nearby_cost;
	const uint32_t group_cost =
			math::clamp(_agent.group_costs[voxel.group], PathAgent::MIN_GROUP_COST, PathAgent::MAX_GROUP_COST);
	info.cost = static_cast<uint64_t>(voxel.cost) * group_cost;

	const bool is_closed = voxel.kind == PathVoxels::KIND_CLOSED;
	const bool is_refused =
			voxel.kind == PathVoxels::KIND_FORBIDDEN || ((_agent.refused_groups >> voxel.group) & 1) != 0;

	unsigned int flags = 0;
	// See `get_cost`
	if (voxel.kind != PathVoxels::KIND_SOLID && (voxel.kind != PathVoxels::KIND_OPEN || info.cost > INFO_COST_ONE)) {
		flags |= FLAG_BODY_COST;
	}
	if (is_refused) {
		flags |= FLAG_UNTOUCHABLE | FLAG_REFUSED;
	} else if (is_closed && _agent.can_pass_closed) {
		// Without its shape
		info.flags = static_cast<uint16_t>(flags | FLAG_CLOSED);
		return info;
	} else if (voxel.kind == PathVoxels::KIND_CLIMBABLE && _agent.can_climb) {
		flags |= FLAG_CLIMBABLE;
	} else if (voxel.kind == PathVoxels::KIND_LIQUID) {
		flags |= _agent.can_swim ? FLAG_LIQUID : FLAG_UNTOUCHABLE;
	}
	if (voxel.shape != PathVoxels::SHAPE_EMPTY) {
		flags |= FLAG_OBSTACLE;
		if (!is_refused && !is_closed) {
			flags |= FLAG_GROUND;
		}
		info.top = voxel.top;
		if (voxel.shape == PathVoxels::SHAPE_BOXES) {
			flags |= FLAG_BOXES;
			info.first_box = voxel.first_box;
			info.box_count = voxel.box_count;
		}
	}
	info.flags = static_cast<uint16_t>(flags);
	return info;
}

// Combines the lowest values `get_cost` can meet. They don't have to occur in the same step, or at all.
uint64_t PathSteps::find_lowest_factor() const {
	uint64_t ground_cost = std::numeric_limits<uint64_t>::max();
	// If the body only touches open or solid voxels
	uint64_t body_cost = INFO_COST_ONE;
	for (const VoxelInfo &info : _infos) {
		if ((info.flags & FLAG_UNTOUCHABLE) != 0) {
			continue;
		}
		if ((info.flags & FLAG_GROUND) != 0) {
			ground_cost = math::min(ground_cost, info.cost);
		}
		if ((info.flags & FLAG_CLIMBABLE) != 0) {
			// If it is below the feet. If it is at the feet, there is no cost of ground, but the body touches it, so
			// the factor is not lower either.
			ground_cost = math::min(ground_cost, info.cost);
		}
		if ((info.flags & FLAG_LIQUID) != 0) {
			ground_cost = math::min(ground_cost, INFO_COST_ONE);
		}
		// Closed voxels count even if they can't be passed, because they can be beside diagonal steps
		if (info.kind != PathVoxels::KIND_SOLID && info.kind != PathVoxels::KIND_OPEN) {
			body_cost = math::min(body_cost, info.cost);
		}
	}
	return get_factor(math::min(ground_cost, MAX_COST_FACTOR), body_cost);
}

void PathSteps::start(const PathAgent &agent, std::shared_ptr<const PathVoxels> path_voxels, PathVoxelReader &reader) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(path_voxels != nullptr);
	_reader = &reader;

	// Searches often have the same agent as the one before
	if (_path_voxels == path_voxels && _agent == agent) {
		return;
	}
	_path_voxels = std::move(path_voxels);
	set_agent(agent);

	_infos.clear();
	_infos.reserve(_path_voxels->voxels.size() + 2);
	for (const PathVoxels::Voxel &voxel : _path_voxels->voxels) {
		_infos.push_back(get_info(voxel));
	}
	_infos.push_back(get_info(_path_voxels->other_voxels));
	_lowest_factor = find_lowest_factor();

	// Not loaded. Nobody can pass it.
	VoxelInfo missing;
	missing.kind = PathVoxels::KIND_CLOSED;
	missing.flags = FLAG_OBSTACLE;
	missing.top = VOXEL_SIZE;
	_infos.push_back(missing);
}

size_t PathSteps::get_capacity() const {
	return _infos.capacity() * sizeof(VoxelInfo) + _window.capacity() * sizeof(uint32_t) +
			_window_flags.capacity() * sizeof(uint16_t) + _obstacles.capacity() * sizeof(Obstacle) +
			_times.capacity() * sizeof(int32_t);
}

// Layers are relative to `position` and included. `border` is how many columns to load around those of the agent.
void PathSteps::load_window(const Vector3i position, const int min_layer, const int max_layer, const int border) {
	_window_border = border;
	_window_size = _column_count + 2 * border;
	_window_layers = max_layer - min_layer + 1;
	_window_position = position + Vector3i(-border, min_layer, -border);

	const size_t column_count = static_cast<size_t>(_window_size) * _window_size;
	if (_window.size() < column_count * _window_layers) {
		_window.resize(column_count * _window_layers);
	}
	if (_window_flags.size() < column_count) {
		_window_flags.resize(column_count);
	}

	uint32_t *dst = _window.data();
	size_t column_index = 0;
	for (int z = 0; z < _window_size; ++z) {
		for (int x = 0; x < _window_size; ++x) {
			_reader->read_column(_window_position + Vector3i(x, 0, z), _window_layers, dst);
			unsigned int flags = 0;
			for (int layer = 0; layer < _window_layers; ++layer) {
				flags |= _infos[dst[layer]].flags;
			}
			_window_flags[column_index] = static_cast<uint16_t>(flags);
			++column_index;
			dst += _window_layers;
		}
	}
}

// Where the body is after a step in a direction
PathSteps::Area PathSteps::get_body_area(const Direction direction) const {
	const int32_t min_x = (_window_border + direction.x) * VOXEL_SIZE + _side_gap;
	const int32_t min_z = (_window_border + direction.z) * VOXEL_SIZE + _side_gap;
	return { min_x, min_z, min_x + _width, min_z + _width };
}

// Bounds of all the places the body goes through. Includes both corners of diagonal steps.
PathSteps::Area PathSteps::get_swept_area(const Direction direction) const {
	const Area area = get_body_area({ 0, 0 });
	return { area.min_x + math::min(direction.x, 0) * VOXEL_SIZE,
			 area.min_z + math::min(direction.z, 0) * VOXEL_SIZE,
			 area.max_x + math::max(direction.x, 0) * VOXEL_SIZE,
			 area.max_z + math::max(direction.z, 0) * VOXEL_SIZE };
}

PathSteps::ColumnRect PathSteps::get_swept_columns(const Direction direction) const {
	const ColumnRect columns = get_columns({ 0, 0 });
	return { columns.min_x + math::min(direction.x, 0),
			 columns.min_z + math::min(direction.z, 0),
			 columns.max_x + math::max(direction.x, 0),
			 columns.max_z + math::max(direction.z, 0) };
}

// Calls `f(area, bottom, top, info)` for each box in some columns that is in the way between two heights. Stops and
// returns false if it returns false.
template <typename F>
bool PathSteps::for_each_box(const ColumnRect columns, const int32_t bottom, const int32_t top, F f) const {
	const int min_layer = math::max(floor_to_layer(bottom), 0);
	const int max_layer = math::min(floor_to_layer(top - 1), _window_layers - 1);
	for (int z = columns.min_z; z < columns.max_z; ++z) {
		for (int x = columns.min_x; x < columns.max_x; ++x) {
			if ((_window_flags[z * _window_size + x] & FLAG_OBSTACLE) == 0) {
				continue;
			}
			const uint32_t *column = get_window_column(x, z);
			const int32_t origin_x = x * VOXEL_SIZE;
			const int32_t origin_z = z * VOXEL_SIZE;
			for (int layer = min_layer; layer <= max_layer; ++layer) {
				const VoxelInfo &info = _infos[column[layer]];
				if ((info.flags & FLAG_OBSTACLE) == 0) {
					continue;
				}
				const int32_t origin_y = layer * VOXEL_SIZE;
				if (origin_y + info.top <= bottom) {
					continue;
				}
				if ((info.flags & FLAG_BOXES) == 0) {
					const Area area{ origin_x, origin_z, origin_x + VOXEL_SIZE, origin_z + VOXEL_SIZE };
					if (!f(area, origin_y, origin_y + info.top, info)) {
						return false;
					}
					continue;
				}
				for (unsigned int i = 0; i < info.box_count; ++i) {
					const PathVoxels::Box &box = _path_voxels->boxes[info.first_box + i];
					const int32_t box_bottom = origin_y + box.min[1];
					const int32_t box_top = origin_y + box.max[1];
					if (box_bottom >= top || box_top <= bottom) {
						continue;
					}
					const Area area{
						origin_x + box.min[0], origin_z + box.min[2], origin_x + box.max[0], origin_z + box.max[2]
					};
					if (!f(area, box_bottom, box_top, info)) {
						return false;
					}
				}
			}
		}
	}
	return true;
}

// Tells if the agent can be in an area that touches all of the columns, everywhere between two heights. `feet` is where
// it ends: liquids may only be in that layer or below, because agents don't dive.
bool PathSteps::can_be_in(
		const ColumnRect columns,
		const Area area,
		const int32_t bottom,
		const int32_t top,
		const int32_t feet
) const {
	const int feet_layer = floor_to_layer(feet);
	const int min_layer = floor_to_layer(bottom);
	const int max_layer = floor_to_layer(top - 1);
	const int below_layer = floor_to_layer(bottom - 1);
	for (int z = columns.min_z; z < columns.max_z; ++z) {
		for (int x = columns.min_x; x < columns.max_x; ++x) {
			if ((_window_flags[z * _window_size + x] & (FLAG_UNTOUCHABLE | FLAG_LIQUID)) == 0) {
				continue;
			}
			const uint32_t *column = get_window_column(x, z);
			if (below_layer >= 0 && (_infos[column[below_layer]].flags & FLAG_REFUSED) != 0) {
				return false;
			}
			for (int layer = min_layer; layer <= max_layer; ++layer) {
				const unsigned int flags = _infos[column[layer]].flags;
				if ((flags & FLAG_UNTOUCHABLE) != 0) {
					return false;
				}
				// There is always a layer above that of the feet
				if ((flags & FLAG_LIQUID) != 0 &&
					(layer > feet_layer || _infos[column[layer + 1]].kind == PathVoxels::KIND_LIQUID)) {
					return false;
				}
			}
		}
	}
	return for_each_box(
			columns,
			bottom,
			top,
			[&area](const Area box, const int32_t box_bottom, const int32_t box_top, const VoxelInfo &info) {
				return box.min_x >= area.max_x || box.max_x <= area.min_x || box.min_z >= area.max_z ||
						box.max_z <= area.min_z;
			}
	);
}

bool PathSteps::touches_closed(const ColumnRect columns, const int32_t bottom, const int32_t top) const {
	if (!_agent.can_pass_closed || top <= bottom) {
		return false;
	}
	for (int z = columns.min_z; z < columns.max_z; ++z) {
		for (int x = columns.min_x; x < columns.max_x; ++x) {
			const uint32_t *column = get_window_column(x, z);
			for (int layer = floor_to_layer(bottom); layer <= floor_to_layer(top - 1); ++layer) {
				if ((_infos[column[layer]].flags & FLAG_CLOSED) != 0) {
					return true;
				}
			}
		}
	}
	return false;
}

// Same for all columns the agent touches after it has started moving in a direction
bool PathSteps::touches_closed_on_way(const Direction direction, const int32_t bottom, const int32_t top) const {
	return touches_closed(get_columns(direction), bottom, top) ||
			(direction.x != 0 && direction.z != 0 &&
			 (touches_closed(get_columns({ direction.x, 0 }), bottom, top) ||
			  touches_closed(get_columns({ 0, direction.z }), bottom, top)));
}

// Gets how the agent can be in the cell in a direction, with its feet in a layer of the window. There must be a layer
// below. Returns false if it can't.
bool PathSteps::find_target(const Direction direction, const int layer, Target &out_target) const {
	const ColumnRect columns = get_columns(direction);
	const Area area = get_body_area(direction);
	const int32_t bottom = layer * VOXEL_SIZE;

	unsigned int holds = 0;
	if (_agent.can_climb || _agent.can_swim) {
		for (int z = columns.min_z; z < columns.max_z; ++z) {
			for (int x = columns.min_x; x < columns.max_x; ++x) {
				const uint32_t *column = get_window_column(x, z);
				const unsigned int flags = _infos[column[layer]].flags;
				if (((flags | _infos[column[layer - 1]].flags) & FLAG_CLIMBABLE) != 0) {
					holds |= PathCell::HOLD_CLIMB;
				}
				if ((flags & FLAG_LIQUID) != 0) {
					holds |= PathCell::HOLD_SWIM;
				}
			}
		}
	}

	// Usually the highest box has free space above. Others only matter to agents that are lower than a voxel.
	int32_t limit = bottom + VOXEL_SIZE;
	while (true) {
		int32_t ground = -1;
		for_each_box(
				columns,
				bottom - 1,
				limit,
				[&area, &ground, bottom, limit](
						const Area box, const int32_t box_bottom, const int32_t box_top, const VoxelInfo &info
				) {
					if (box_top > ground && box_top >= bottom && box_top < limit && (info.flags & FLAG_GROUND) != 0 &&
						math::min(box.max_x, area.max_x) - math::max(box.min_x, area.min_x) >= MIN_GROUND_OVERLAP &&
						math::min(box.max_z, area.max_z) - math::max(box.min_z, area.min_z) >= MIN_GROUND_OVERLAP) {
						ground = box_top;
					}
					return true;
				}
		);
		if (ground < 0) {
			break;
		}
		if (can_be_in(columns, area, ground, ground + _height, ground)) {
			out_target.height = ground;
			out_target.holds = static_cast<uint8_t>(holds | PathCell::HOLD_GROUND);
			return true;
		}
		limit = ground;
	}

	if (holds != 0 && can_be_in(columns, area, bottom, bottom + _height, bottom)) {
		out_target.height = bottom;
		out_target.holds = static_cast<uint8_t>(holds);
		return true;
	}
	return false;
}

bool PathSteps::find_highest_target(
		const Direction direction,
		const int32_t max_height,
		const int32_t min_height,
		Target &out_target
) const {
	for (int layer = floor_to_layer(max_height); layer >= floor_to_layer(min_height); --layer) {
		if (find_target(direction, layer, out_target) && out_target.height <= max_height) {
			return out_target.height >= min_height;
		}
	}
	return false;
}

// Gets everything the agent can meet when moving in a direction, and when
void PathSteps::find_obstacles(const Direction direction) {
	_obstacles.clear();
	const Area body = get_body_area({ 0, 0 });

	const auto add = [this,
					  &body,
					  direction](const Area area, const int32_t bottom, const int32_t top, const unsigned int flags) {
		const TimeRange x = get_overlap_time(body.min_x, body.max_x, direction.x, area.min_x, area.max_x, 0);
		const TimeRange z = get_overlap_time(body.min_z, body.max_z, direction.z, area.min_z, area.max_z, 0);
		Obstacle obstacle;
		obstacle.enter_time = math::max(x.begin, z.begin);
		obstacle.leave_time = math::min(x.end, z.end);
		if (obstacle.enter_time >= obstacle.leave_time || obstacle.leave_time <= 0 ||
			obstacle.enter_time >= VOXEL_SIZE) {
			return;
		}
		const TimeRange ground_x =
				get_overlap_time(body.min_x, body.max_x, direction.x, area.min_x, area.max_x, MIN_GROUND_OVERLAP);
		const TimeRange ground_z =
				get_overlap_time(body.min_z, body.max_z, direction.z, area.min_z, area.max_z, MIN_GROUND_OVERLAP);
		obstacle.ground_enter_time = math::max(ground_x.begin, ground_z.begin);
		obstacle.ground_leave_time = math::min(ground_x.end, ground_z.end);
		obstacle.bottom = bottom;
		obstacle.top = top;
		obstacle.flags = static_cast<uint16_t>(flags);
		_obstacles.push_back(obstacle);
	};

	const ColumnRect columns = get_swept_columns(direction);

	for_each_box(
			columns,
			0,
			_window_layers * VOXEL_SIZE,
			[&add](const Area area, const int32_t bottom, const int32_t top, const VoxelInfo &info) {
				add(area, bottom, top, info.flags & (FLAG_OBSTACLE | FLAG_GROUND));
				return true;
			}
	);

	// Voxels that matter as a whole
	static constexpr unsigned int VOXEL_FLAGS = FLAG_UNTOUCHABLE | FLAG_LIQUID | FLAG_CLOSED;
	for (int z = columns.min_z; z < columns.max_z; ++z) {
		for (int x = columns.min_x; x < columns.max_x; ++x) {
			if ((_window_flags[z * _window_size + x] & VOXEL_FLAGS) == 0) {
				continue;
			}
			const uint32_t *column = get_window_column(x, z);
			const Area area{ x * VOXEL_SIZE, z * VOXEL_SIZE, (x + 1) * VOXEL_SIZE, (z + 1) * VOXEL_SIZE };
			for (int layer = 0; layer < _window_layers; ++layer) {
				unsigned int flags = _infos[column[layer]].flags;
				if ((flags & FLAG_LIQUID) != 0 && layer + 1 < _window_layers &&
					_infos[column[layer + 1]].kind == PathVoxels::KIND_LIQUID) {
					// Below the surface. Matters at corners of diagonal steps that end two layers higher, because
					// `can_be_in` doesn't look down there.
					flags |= FLAG_UNTOUCHABLE;
				}
				if ((flags & VOXEL_FLAGS) != 0) {
					add(area, layer * VOXEL_SIZE, (layer + 1) * VOXEL_SIZE, flags & (VOXEL_FLAGS | FLAG_REFUSED));
				}
			}
		}
	}
}

// See the rules at the top of this file. Does not check if the target is a place to stand.
bool PathSteps::walk_generally(const int32_t start, const Direction direction, Walk &out_walk) {
	const bool is_diagonal = direction.x != 0 && direction.z != 0;
	find_obstacles(direction);

	_times.clear();
	_times.push_back(0);
	_times.push_back(VOXEL_SIZE);
	for (const Obstacle &obstacle : _obstacles) {
		for (const int32_t time :
			 { obstacle.enter_time, obstacle.leave_time, obstacle.ground_enter_time, obstacle.ground_leave_time }) {
			if (time > 0 && time < VOXEL_SIZE) {
				_times.push_back(time);
			}
		}
	}
	std::sort(_times.begin(), _times.end());
	_times.erase(std::unique(_times.begin(), _times.end()), _times.end());

	// Height after falling and climbing
	int32_t height = start;
	// Height if the agent has not fallen yet
	int32_t max_height = start;
	int32_t highest_height = start;
	int32_t min_height = start;
	int32_t ground = start;
	bool passes_closed = false;

	for (size_t time_index = 1; time_index < _times.size(); ++time_index) {
		const int32_t begin = _times[time_index - 1];
		const int32_t end = _times[time_index];

		// Fall
		const int32_t previous_ground = ground;
		ground = -1;
		for (const Obstacle &obstacle : _obstacles) {
			if ((obstacle.flags & FLAG_GROUND) != 0 && obstacle.top <= height && obstacle.top > ground &&
				obstacle.ground_enter_time <= begin && obstacle.ground_leave_time >= end) {
				ground = obstacle.top;
			}
		}
		if (ground < 0 || ground < start - _max_drop) {
			return false;
		}
		min_height = math::min(min_height, ground);
		highest_height = math::max(highest_height, max_height);

		const int32_t previous_max_height = max_height;
		const auto is_in_the_way = [begin, end, highest_height](const Obstacle &obstacle) {
			if ((obstacle.flags & FLAG_OBSTACLE) == 0 || obstacle.enter_time > begin || obstacle.leave_time < end) {
				return false;
			}
			// The agent came over it and has left it, so it can fall beside it
			const bool is_left = obstacle.ground_enter_time < obstacle.ground_leave_time &&
					obstacle.ground_leave_time <= begin && obstacle.top <= highest_height;
			return !is_left;
		};

		// Climb
		height = ground;
		bool is_climbing = true;
		while (is_climbing) {
			is_climbing = false;
			for (const Obstacle &obstacle : _obstacles) {
				if ((obstacle.flags & FLAG_GROUND) != 0 && obstacle.top > height &&
					obstacle.bottom < ground + _height - MIN_CLIMB_OVERLAP && is_in_the_way(obstacle)) {
					if (obstacle.top > ground + _max_step_up || obstacle.top > start + _max_rise) {
						return false;
					}
					// If it was met before the fall, the agent is on it already
					if (is_diagonal && ground < previous_max_height &&
						(obstacle.enter_time == begin || ground < previous_ground)) {
						return false;
					}
					height = obstacle.top;
					is_climbing = true;
				}
			}
		}

		if (is_diagonal && height > ground) {
			bool meets_lower_box = false;
			bool keeps_ground = false;
			bool meets_closed = false;
			for (const Obstacle &obstacle : _obstacles) {
				if ((obstacle.flags & FLAG_OBSTACLE) == 0) {
					continue;
				}
				if ((obstacle.flags & FLAG_GROUND) == 0) {
					const bool is_met_later = obstacle.enter_time > begin && obstacle.enter_time <= begin + MAX_SLIDE;
					meets_closed = meets_closed ||
							(obstacle.top > ground && obstacle.bottom < height + _height &&
							 (is_met_later || is_in_the_way(obstacle)));
					continue;
				}
				meets_lower_box = meets_lower_box ||
						(obstacle.enter_time == begin && obstacle.top > ground && obstacle.top < height &&
						 obstacle.bottom < ground + _height && is_in_the_way(obstacle));
				keeps_ground = keeps_ground ||
						(obstacle.top == ground && obstacle.ground_enter_time <= begin &&
						 obstacle.ground_leave_time >= begin + MAX_SLIDE);
			}
			if (meets_lower_box && (meets_closed || !keeps_ground)) {
				return false;
			}
		}

		for (const Obstacle &obstacle : _obstacles) {
			if (obstacle.top > ground && obstacle.bottom < height + _height && is_in_the_way(obstacle)) {
				if (obstacle.top > height || obstacle.bottom >= ground + _height - MIN_CLIMB_OVERLAP) {
					return false;
				}
				// It would sink into a closed voxel, unless it only gets there together with what it climbs
				if ((obstacle.flags & FLAG_GROUND) == 0 && obstacle.ground_enter_time <= begin &&
					obstacle.ground_leave_time >= end) {
					return false;
				}
			}
		}

		// It can also be higher, if it did not fall yet
		max_height = math::max(max_height, height);
		if (max_height > height) {
			bool is_blocked = false;
			for (const Obstacle &obstacle : _obstacles) {
				if (obstacle.top <= height || obstacle.bottom >= max_height + _height || !is_in_the_way(obstacle)) {
					continue;
				}
				if (obstacle.top <= max_height + _max_step_up || (obstacle.flags & FLAG_GROUND) == 0) {
					// It could land there or climb it, or can't rely on being stopped
					return false;
				}
				is_blocked = true;
			}
			if (is_blocked) {
				if (is_diagonal || max_height - height > _max_step_up) {
					return false;
				}
				max_height = height;
			}
		}

		// Voxels that must not be touched
		const int32_t body_top = math::max(previous_max_height, max_height) + _height;
		const int32_t surface = (floor_to_layer(ground) + 1) * VOXEL_SIZE;
		for (const Obstacle &obstacle : _obstacles) {
			if (obstacle.enter_time > begin || obstacle.leave_time < end || obstacle.bottom >= body_top) {
				continue;
			}
			if ((obstacle.flags & FLAG_UNTOUCHABLE) != 0 &&
				((obstacle.flags & FLAG_REFUSED) != 0 ? obstacle.top >= ground : obstacle.top > ground)) {
				return false;
			}
			if ((obstacle.flags & FLAG_LIQUID) != 0 && obstacle.bottom >= surface) {
				return false;
			}
			if ((obstacle.flags & FLAG_CLOSED) != 0 && obstacle.top > ground) {
				const bool is_at_start =
						obstacle.enter_time < 0 && obstacle.bottom < start + _height && obstacle.top > start;
				passes_closed = passes_closed || !is_at_start;
			}
		}
	}

	if (height != ground) {
		return false;
	}

	// It could hang on the edge of something it has left. Everything else it touches above the ground is in the way.
	if (highest_height > ground) {
		for (const Obstacle &obstacle : _obstacles) {
			if (obstacle.leave_time >= VOXEL_SIZE + MIN_HANGING_OVERLAP && obstacle.ground_leave_time < VOXEL_SIZE &&
				obstacle.ground_enter_time < obstacle.ground_leave_time && obstacle.top > ground &&
				obstacle.top <= highest_height && (obstacle.flags & FLAG_GROUND) != 0) {
				return false;
			}
		}
	}

	if (is_diagonal) {
		const int32_t upper = math::max(start, height);
		const int32_t lower = math::min(start, height);
		if (upper - min_height > _max_step_up || max_height > upper) {
			return false;
		}
		const Area area = get_swept_area(direction);
		const ColumnRect columns = get_swept_columns(direction);
		if (!can_be_in(columns, area, upper, upper + _height, lower)) {
			return false;
		}
		// Steps are lower than the agent can climb, so only voxels that can't be touched matter below. Its feet can be
		// as low as `lower` at a corner, and it may only touch liquids in their layer.
		const int feet_layer = floor_to_layer(lower);
		const int min_layer = floor_to_layer(lower - 1);
		for (int z = columns.min_z; z < columns.max_z; ++z) {
			for (int x = columns.min_x; x < columns.max_x; ++x) {
				const uint32_t *column = get_window_column(x, z);
				for (int layer = min_layer; layer <= floor_to_layer(upper); ++layer) {
					const unsigned int flags = _infos[column[layer]].flags;
					if ((flags & FLAG_REFUSED) != 0 ||
						((flags & FLAG_UNTOUCHABLE) != 0 && (layer + 1) * VOXEL_SIZE > lower) ||
						((flags & FLAG_LIQUID) != 0 && layer > feet_layer)) {
						return false;
					}
				}
			}
		}
	}

	out_walk = { height, max_height, min_height, passes_closed };
	return true;
}

// Tells if a voxel in the columns has one of the flags
bool PathSteps::has_any_flag(const ColumnRect columns, const unsigned int flags) const {
	for (int z = columns.min_z; z < columns.max_z; ++z) {
		for (int x = columns.min_x; x < columns.max_x; ++x) {
			if ((_window_flags[z * _window_size + x] & flags) != 0) {
				return true;
			}
		}
	}
	return false;
}

// Same as `walk_generally` if all shapes are slabs. They are as wide as the columns, so it is known in which order the
// agent touches and leaves them. At the end, it touches none of the columns it has left, so it can't hang on an edge.
bool PathSteps::walk_quickly(const int32_t start, const Direction direction, Walk &out_walk) const {
	const ColumnRect columns = get_swept_columns(direction);

	// Climb. Everything is touched before something of the ground at the start is left.
	int32_t height = start;
	int32_t checked_height = -1;
	int32_t highest_closed = -1;
	int32_t lowest_step = std::numeric_limits<int32_t>::max();
	while (checked_height != height) {
		// If it got higher, columns that were checked before need free space above, too
		checked_height = height;
		for (int z = columns.min_z; z < columns.max_z; ++z) {
			for (int x = columns.min_x; x < columns.max_x; ++x) {
				const uint32_t *column = get_window_column(x, z);
				for (int layer = floor_to_layer(start); layer * VOXEL_SIZE < height + _height; ++layer) {
					const VoxelInfo &info = _infos[column[layer]];
					const int32_t top = layer * VOXEL_SIZE + info.top;
					if (info.top == 0 || top <= start) {
						continue;
					}
					if (layer * VOXEL_SIZE >= start + _height - MIN_CLIMB_OVERLAP) {
						return false;
					}
					if (top > start + _max_step_up) {
						return false;
					}
					if ((info.flags & FLAG_GROUND) == 0) {
						highest_closed = math::max(highest_closed, top);
						continue;
					}
					lowest_step = math::min(lowest_step, top);
					height = math::max(height, top);
				}
			}
		}
	}

	const bool is_diagonal = direction.x != 0 && direction.z != 0;
	if (highest_closed > height || (is_diagonal && highest_closed >= 0 && lowest_step < height)) {
		return false;
	}

	// Fall
	const ColumnRect target_columns = get_columns(direction);
	int32_t ground = -1;
	int32_t highest_top = -1;
	for (int z = target_columns.min_z; z < target_columns.max_z; ++z) {
		for (int x = target_columns.min_x; x < target_columns.max_x; ++x) {
			const uint32_t *column = get_window_column(x, z);
			for (int layer = floor_to_layer(height); layer >= 0; --layer) {
				const VoxelInfo &info = _infos[column[layer]];
				const int32_t top = layer * VOXEL_SIZE + info.top;
				if (info.top == 0 || top > height) {
					continue;
				}
				highest_top = math::max(highest_top, top);
				if ((info.flags & FLAG_GROUND) != 0) {
					ground = math::max(ground, top);
				}
				break;
			}
		}
	}
	if (ground < 0 || ground < highest_top || ground < start - _max_drop) {
		return false;
	}
	if (is_diagonal && (start - ground > _max_step_up || height > math::max(start, ground))) {
		return false;
	}
	out_walk = { ground, height, math::min(start, ground), false };
	return true;
}

bool PathSteps::walk(const int32_t start, const Direction direction, Target &out_target) {
	static constexpr unsigned int SLOW_FLAGS = FLAG_BOXES | FLAG_UNTOUCHABLE | FLAG_LIQUID | FLAG_CLOSED;
	const ColumnRect columns = get_swept_columns(direction);
	const bool is_quick = _quick_steps_enabled && _can_be_quick && !has_any_flag(columns, SLOW_FLAGS);
	Walk result;
	if (is_quick) {
#ifdef VOXEL_TESTS
		++_quick_step_count;
#endif
		if (!walk_quickly(start, direction, result)) {
			return false;
		}
	} else if (!walk_generally(start, direction, result)) {
		return false;
	}

	out_target.min_height = result.min_height;
	out_target.max_height = result.max_height;

	if (is_quick && !_agent.can_climb && !_agent.can_swim) {
		// It ends on the highest ground that is not above its way, and its way was free. So `find_target` would find
		// the same, and nothing else can hold the agent.
		out_target.height = result.height;
		out_target.holds = PathCell::HOLD_GROUND;
		out_target.passes_closed = false;
		return true;
	}

	const int layer = floor_to_layer(result.height);
	if (_agent.can_climb || _agent.can_swim) {
		// Something could hold the agent before it gets down
		Target higher_target;
		for (int i = floor_to_layer(result.max_height); i > layer; --i) {
			if (find_target(direction, i, higher_target) && higher_target.height <= result.max_height) {
				return false;
			}
		}
	}
	if (!find_target(direction, layer, out_target) || out_target.height != result.height) {
		return false;
	}

	out_target.passes_closed =
			result.passes_closed || touches_closed(get_columns(direction), result.height, result.height + _height);
	return true;
}

// Moves sideways without needing ground, then down. If that is not possible, up and then sideways.
bool PathSteps::move_while_held(
		const int32_t start,
		const uint8_t start_holds,
		const Direction direction,
		Target &out_target
) const {
	const bool is_diagonal = direction.x != 0 && direction.z != 0;
	const bool is_held = (start_holds & (PathCell::HOLD_CLIMB | PathCell::HOLD_SWIM)) != 0;
	const ColumnRect columns = get_swept_columns(direction);
	const Area area = get_swept_area(direction);
	const ColumnRect target_columns = get_columns(direction);

	if (can_be_in(columns, area, start, start + _height, start)) {
		const int32_t max_drop = is_diagonal ? math::min(_max_drop, _max_step_up) : _max_drop;
		if (!find_highest_target(direction, start, start - max_drop, out_target)) {
			return false;
		}
		const int32_t height = out_target.height;
		if (!is_held && (out_target.holds & PathCell::HOLD_GROUND) != 0) {
			// Walking there is not possible
			return false;
		}
		// Both corners must be free for diagonal steps
		if (!can_be_in(
					is_diagonal ? columns : target_columns,
					is_diagonal ? area : get_body_area(direction),
					height,
					start + _height,
					height
			)) {
			return false;
		}
		out_target.passes_closed = touches_closed_on_way(direction, height, start + _height);
		return true;
	}

	if (!is_held) {
		return false;
	}
	const int32_t max_height = start + (is_diagonal ? math::min(_max_step_up, VOXEL_SIZE) : VOXEL_SIZE);
	const int start_layer = floor_to_layer(start);
	for (int layer = start_layer; layer <= start_layer + 1; ++layer) {
		if (!find_target(direction, layer, out_target) || (out_target.holds & PathCell::HOLD_GROUND) == 0) {
			continue;
		}
		const int32_t height = out_target.height;
		if (height <= start || height > max_height) {
			continue;
		}
		if (can_be_in(get_columns({ 0, 0 }), get_body_area({ 0, 0 }), start, height + _height, start) &&
			can_be_in(columns, area, height, height + _height, height)) {
			out_target.passes_closed = touches_closed(get_columns({ 0, 0 }), start + _height, height + _height) ||
					touches_closed_on_way(direction, height, height + _height);
			return true;
		}
	}
	return false;
}

bool PathSteps::climb_up(const int32_t start, Target &out_target) const {
	const Direction direction{ 0, 0 };
	if (!find_target(direction, floor_to_layer(start) + 1, out_target) ||
		(out_target.holds & PathCell::HOLD_CLIMB) == 0) {
		return false;
	}
	const ColumnRect columns = get_columns(direction);
	const int32_t top = out_target.height + _height;
	out_target.passes_closed = touches_closed(columns, start + _height, top);
	return can_be_in(columns, get_body_area(direction), start, top, start);
}

bool PathSteps::climb_down(const int32_t start, Target &out_target) const {
	const Direction direction{ 0, 0 };
	const int32_t min_height = start - _max_drop;
	const int32_t max_height = floor_to_layer(start) * VOXEL_SIZE - 1;
	if (max_height < min_height || !find_highest_target(direction, max_height, min_height, out_target)) {
		return false;
	}
	const ColumnRect columns = get_columns(direction);
	const int32_t height = out_target.height;
	out_target.passes_closed = touches_closed(columns, height, start);
	return can_be_in(columns, get_body_area(direction), height, start + _height, height);
}

// Highest nearby cost of the voxels within one voxel sideways of the agent, from its ground up to its head
uint32_t PathSteps::get_nearby_cost(const Vector3i position, const int32_t height) {
	const int min_layer = floor_to_layer(height - 1);
	const int max_layer = floor_to_layer(height + _height - 1);
	const Box3i box(
			position + Vector3i(-1, min_layer, -1),
			Vector3i(_column_count + 2, max_layer - min_layer + 1, _column_count + 2)
	);
	if (!_reader->has_nearby_costs(box)) {
		return 0;
	}
	// Longer than the highest agent
	FixedArray<uint32_t, static_cast<unsigned int>(PathAgent::MAX_HEIGHT) + 3> column;
	ZN_ASSERT_RETURN_V(static_cast<unsigned int>(box.size.y) <= column.size(), 0);
	uint32_t cost = 0;
	for (int z = 0; z < box.size.z; ++z) {
		for (int x = 0; x < box.size.x; ++x) {
			_reader->read_column(box.position + Vector3i(x, 0, z), box.size.y, column.data());
			for (int i = 0; i < box.size.y; ++i) {
				cost = math::max(cost, _infos[column[i]].nearby_cost);
			}
		}
	}
	return cost;
}

uint32_t PathSteps::get_cost(const int32_t start, const Direction direction, const Target &target) {
	const int32_t height = target.height;
	const bool is_on_ground = (target.holds & PathCell::HOLD_GROUND) != 0;

	uint64_t ground_cost = 0;
	if (is_on_ground) {
		const Area area = get_body_area(direction);
		for_each_box(
				get_columns(direction),
				height - 1,
				height,
				[&ground_cost,
				 &area,
				 height](const Area box, const int32_t bottom, const int32_t top, const VoxelInfo &info) {
					if (top == height && (info.flags & FLAG_GROUND) != 0 &&
						math::min(box.max_x, area.max_x) - math::max(box.min_x, area.min_x) >= MIN_GROUND_OVERLAP &&
						math::min(box.max_z, area.max_z) - math::max(box.min_z, area.min_z) >= MIN_GROUND_OVERLAP) {
						ground_cost = math::max(ground_cost, info.cost);
					}
					return true;
				}
		);
	}

	// Voxels the body touches. Diagonal steps also touch those at the corners.
	uint64_t body_cost = 0;
	uint64_t climbable_cost_below = 0;
	bool climbs_at_feet = false;
	const auto add_columns = [&](const ColumnRect columns, const int32_t bottom) {
		const int feet_layer = floor_to_layer(bottom);
		const int max_layer = floor_to_layer(height + _height - 1);
		for (int z = columns.min_z; z < columns.max_z; ++z) {
			for (int x = columns.min_x; x < columns.max_x; ++x) {
				const uint32_t *column = get_window_column(x, z);
				for (int layer = feet_layer; layer <= max_layer; ++layer) {
					const VoxelInfo &info = _infos[column[layer]];
					if (info.kind == PathVoxels::KIND_SOLID) {
						// Only counts as ground
						continue;
					}
					uint64_t cost = info.cost;
					if (info.kind == PathVoxels::KIND_OPEN) {
						cost = math::max(cost, INFO_COST_ONE);
					}
					body_cost = math::max(body_cost, cost);
				}
			}
		}
	};
	const ColumnRect target_columns = get_columns(direction);
	if (has_any_flag(get_swept_columns(direction), FLAG_BODY_COST)) {
		add_columns(target_columns, height);
		if (direction.x != 0 && direction.z != 0) {
			const ColumnRect start_columns = get_columns({ 0, 0 });
			add_columns(
					{ start_columns.min_x, target_columns.min_z, start_columns.max_x, target_columns.max_z }, height
			);
			add_columns(
					{ target_columns.min_x, start_columns.min_z, target_columns.max_x, start_columns.max_z }, height
			);
		}
	}
	if (!is_on_ground && (target.holds & PathCell::HOLD_CLIMB) != 0) {
		// If nothing at the feet can be climbed, the voxel below carries the agent like ground
		const int layer = floor_to_layer(height);
		for (int z = target_columns.min_z; z < target_columns.max_z; ++z) {
			for (int x = target_columns.min_x; x < target_columns.max_x; ++x) {
				const uint32_t *column = get_window_column(x, z);
				climbs_at_feet = climbs_at_feet || (_infos[column[layer]].flags & FLAG_CLIMBABLE) != 0;
				const VoxelInfo &below = _infos[column[layer - 1]];
				if ((below.flags & FLAG_CLIMBABLE) != 0) {
					climbable_cost_below = math::max(climbable_cost_below, below.cost);
				}
			}
		}
		if (!climbs_at_feet && (target.holds & PathCell::HOLD_SWIM) == 0) {
			ground_cost = climbable_cost_below;
		}
	}
	if (ground_cost == 0) {
		ground_cost = INFO_COST_ONE;
	}
	if (body_cost == 0) {
		body_cost = INFO_COST_ONE;
	}

	const uint64_t factor = get_factor(ground_cost, body_cost);
	const uint64_t length = get_length(std::abs(direction.x), std::abs(direction.z), std::abs(height - start));
	static constexpr uint64_t DIVISOR = static_cast<uint64_t>(VOXEL_SIZE) * INFO_COST_ONE;
	const uint32_t cost = static_cast<uint32_t>((length * factor + DIVISOR - 1) / DIVISOR);

	const Vector3i position =
			_window_position + Vector3i(_window_border + direction.x, 0, _window_border + direction.z);
	return cost + get_nearby_cost(position, height);
}

PathCell PathSteps::get_cell(const Vector3i position) {
	ZN_ASSERT_RETURN_V(_reader != nullptr, PathCell());
	load_window(position, -1, ceil_to_layers(_height), 0);
	PathCell cell;
	cell.position = position;
	Target target;
	if (find_target({ 0, 0 }, 1, target)) {
		cell.height = static_cast<uint16_t>(target.height - VOXEL_SIZE);
		cell.holds = target.holds;
	}
	return cell;
}

Box3i PathSteps::get_cell_box(const Vector3i position) const {
	return Box3i(position + Vector3i(0, -1, 0), Vector3i(_column_count, ceil_to_layers(_height) + 2, _column_count));
}

Box3i PathSteps::get_step_box(const PathCell &cell, const PathStep &step) const {
	const Vector3i begin = math::min(cell.position, step.cell.position);
	const Vector3i end = math::max(cell.position, step.cell.position);
	const int border = _path_voxels != nullptr && _path_voxels->has_nearby_costs ? 1 : 0;
	return Box3i::from_min_max(
			Vector3i(begin.x - border, cell.position.y + step.min_layer, begin.z - border),
			Vector3i(
					end.x + _column_count + border, cell.position.y + step.max_layer + 1, end.z + _column_count + border
			)
	);
}

uint64_t PathSteps::get_length(const uint32_t distance_x, const uint32_t distance_z, const uint64_t height_difference) {
	const uint64_t longer = math::max(distance_x, distance_z);
	const uint64_t shorter = math::min(distance_x, distance_z);
	return (longer * 1000 + shorter * (DIAGONAL_LENGTH - 1000)) * VOXEL_SIZE + height_difference * 1000;
}

uint64_t PathSteps::get_lowest_cost(uint64_t length) const {
	// More than 4 million voxels. Lower than 2^64 when multiplied with either part of the factor.
	static constexpr uint64_t MAX_LENGTH = static_cast<uint64_t>(1) << 44;
	length = math::min(length, MAX_LENGTH);
	const uint64_t whole_part = _lowest_factor / INFO_COST_ONE;
	const uint64_t rest = _lowest_factor % INFO_COST_ONE;
	return (length * whole_part + length * rest / INFO_COST_ONE) / VOXEL_SIZE;
}

Box3i PathSteps::get_steps_box(const PathCell &cell) const {
	const int min_layer = floor_to_layer(cell.height - _max_drop) - 1;
	const int max_layer = floor_to_layer(cell.height + _max_rise) + ceil_to_layers(_height);
	// The step goes one column away, and nearby costs are searched one farther
	return Box3i(
			cell.position + Vector3i(-2, min_layer, -2),
			Vector3i(_column_count + 4, max_layer - min_layer + 1, _column_count + 4)
	);
}

unsigned int PathSteps::get_steps(const PathCell &cell, FixedArray<PathStep, MAX_STEPS> &out_steps) {
	if (cell.holds == 0) {
		return 0;
	}
	ZN_ASSERT_RETURN_V(_reader != nullptr, 0);

	const int min_layer = floor_to_layer(cell.height - _max_drop) - 1;
	const int max_layer = floor_to_layer(cell.height + _max_rise) + ceil_to_layers(_height);
	load_window(cell.position, min_layer, max_layer, 1);
	const int32_t start = -min_layer * VOXEL_SIZE + cell.height;

	unsigned int count = 0;
	const auto add_step = [this, &out_steps, &count, &cell, start, min_layer, max_layer](
								  const Direction direction, const Target &target, const bool is_walking
						  ) {
		PathStep &step = out_steps[count];
		++count;
		const int layer = floor_to_layer(target.height);
		step.cell.position = _window_position + Vector3i(1 + direction.x, layer, 1 + direction.z);
		step.cell.height = static_cast<uint16_t>(target.height - layer * VOXEL_SIZE);
		step.cell.holds = target.holds;
		step.passes_closed = target.passes_closed;
		// Relative to the voxel of the cell. If it doesn't walk, any other voxel could have made it do that.
		step.min_layer = static_cast<int16_t>(min_layer);
		step.max_layer = static_cast<int16_t>(max_layer);
		if (is_walking) {
			step.min_layer = static_cast<int16_t>(min_layer + floor_to_layer(target.min_height) - 1);
			step.max_layer = static_cast<int16_t>(min_layer + floor_to_layer(target.max_height + _checked_height - 1));
			if (target.height > start) {
				step.action = PathStep::ACTION_STEP_UP;
			} else if (start - target.height > _max_step_up) {
				step.action = PathStep::ACTION_DROP;
			} else {
				step.action = PathStep::ACTION_WALK;
			}
		} else {
			// Ground is reached with what held the agent before
			const uint8_t holds = (target.holds & PathCell::HOLD_GROUND) != 0 ? cell.holds : target.holds;
			step.action = (holds & PathCell::HOLD_SWIM) != 0 ? PathStep::ACTION_SWIM : PathStep::ACTION_CLIMB;
		}
		step.cost = get_cost(start, direction, target);
	};

	static constexpr Direction DIRECTIONS[8] = { { 1, 0 }, { -1, 0 }, { 0, 1 },	 { 0, -1 },
												 { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
	for (const Direction direction : DIRECTIONS) {
		Target target;
		if ((cell.holds & PathCell::HOLD_GROUND) != 0 && walk(start, direction, target)) {
			add_step(direction, target, true);
		} else if ((_agent.can_climb || _agent.can_swim) && move_while_held(start, cell.holds, direction, target)) {
			add_step(direction, target, false);
		}
	}
	if ((cell.holds & (PathCell::HOLD_CLIMB | PathCell::HOLD_SWIM)) != 0) {
		Target target;
		if (climb_up(start, target)) {
			add_step({ 0, 0 }, target, false);
			// Up is climbed, not swum
			out_steps[count - 1].action = PathStep::ACTION_CLIMB;
		}
		if ((cell.holds & PathCell::HOLD_CLIMB) != 0 && climb_down(start, target)) {
			add_step({ 0, 0 }, target, false);
			out_steps[count - 1].action = PathStep::ACTION_CLIMB;
		}
	}
	return count;
}

} // namespace zylann::voxel
