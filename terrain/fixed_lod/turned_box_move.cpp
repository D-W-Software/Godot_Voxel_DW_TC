#include "turned_box_move.h"
#include "../../util/math/funcs.h"
#include "../../util/profiling.h"
#include <limits>

namespace zylann::voxel {

namespace {

// These are the ones of `VoxelBoxMover`
constexpr double STEP_HEIGHT_TOLERANCE = 0.00001;
constexpr double MIN_CLIMB_PROGRESS = 0.00001;
constexpr double MIN_CLIMB_DIRECTION = 0.05;
constexpr double ROUNDING_TOLERANCE = 0.01;

constexpr double MAX_DOUBLE = std::numeric_limits<double>::max();

inline Vector3d get_horizontal(const Vector3d v) {
	return Vector3d(v.x, 0, v.z);
}

inline Vector3d get_vertical(const double y) {
	return Vector3d(0, y, 0);
}

inline double dot_horizontal(const Vector3d a, const Vector3d b) {
	return a.x * b.x + a.z * b.z;
}

inline bool is_world_axis(const Vector3d normal) {
	const Vector3d v = math::abs(normal);
	return v.x == 1 || v.y == 1 || v.z == 1;
}

// How high a path along a horizontal motion goes to stay on a plane
inline double get_rise(const Vector3d plane_normal, const Vector3d horizontal_motion) {
	return -dot_horizontal(plane_normal, horizontal_motion) / plane_normal.y;
}

struct Hit {
	// Part of the motion that can be done
	double t = 1;
	Vector3d normal;
	bool found = false;
};

// Something that stopped a box on its way, and that it could climb
struct Wall {
	// Where the box came from on its way to it
	Vector3d position;
	// Horizontal motion from there
	Vector3d motion;
	Vector3d normal;
};

// Small list that ignores what does not fit
template <typename T, unsigned int N>
struct ShortList {
	FixedArray<T, N> items;
	unsigned int count = 0;

	void add(const T &item) {
		if (count < N) {
			items[count] = item;
			++count;
		}
	}
};

typedef ShortList<Vector3d, 8> Normals;
typedef ShortList<Wall, 8> Walls;

struct Floor {
	bool found = false;
	Vector3d normal = Vector3d(0, 1, 0);

	bool is_turned() const {
		return found && normal.y != 1;
	}
};

class Mover {
public:
	Mover(Span<const TurnedBoxFrame> p_frames,
		  Span<const TurnedBoxObstacle> p_obstacles,
		  const TurnedBoxMoveSettings &p_settings) :
			frames(p_frames), obstacles(p_obstacles), settings(p_settings), margin(p_settings.margin) {
		const double y = settings.min_ground_normal_y;
		max_ground_slope = y > 0.001 ? math::sqrt(math::max(1.0 - y * y, 0.0)) / y : 1000.0;
	}

	TurnedBoxMoveResult move();

private:
	const SeparatingAxes &get_axes(const TurnedBoxObstacle &obstacle) const {
		return frames[obstacle.frame_index].axes;
	}

	Separation get_separation_from(const TurnedBoxObstacle &obstacle, const Vector3d position) const {
		return get_separation(get_axes(obstacle), obstacle.shape, position);
	}

	bool is_walkable(const Vector3d normal) const {
		return normal.y >= settings.min_ground_normal_y;
	}

	Hit sweep(const Vector3d position, const Vector3d motion) const;
	Floor find_floor(const Vector3d position) const;
	Vector3d move_vertically(const Vector3d position, const double motion, bool &out_slid) const;
	Vector3d limit_direction(const Vector3d horizontal_motion, const Normals &floors, const Normals &walls) const;
	bool walk_along_axes(Vector3d &position, const Vector3d motion, Walls &out_walls) const;
	void walk_straight(Vector3d &position, const Vector3d motion, const Floor &floor, Walls &out_walls) const;
	bool walk(Vector3d &position, const Vector3d motion, const Floor &floor, Walls &out_walls) const;
	void snap_to_floor(Vector3d &position, const Floor &start_floor, const double horizontal_distance) const;
	void restore_margin(Vector3d &position) const;
	bool climb(
			const Vector3d base,
			const Vector3d motion,
			const Floor &floor,
			const bool falling,
			const bool walked_along_axes,
			const Walls &walls,
			// Highest place a falling box can go to, which is where it comes from
			const double max_y,
			Vector3d &position,
			double &out_climbed_height
	) const;
	bool find_ground(const Vector3d position, TurnedBoxMoveResult &result) const;

	bool find_exit(
			const Vector3d position,
			const Vector3d direction,
			const double max_distance,
			double &out_distance
	) const;
	bool is_way_free(const Vector3d position, const Vector3d direction, const double distance) const;
	bool let_out(Vector3d &position) const;

	const Span<const TurnedBoxFrame> frames;
	const Span<const TurnedBoxObstacle> obstacles;
	const TurnedBoxMoveSettings &settings;
	// Distance to keep. Negative if the box is stuck: then it can go anywhere where it does not get deeper.
	double margin;
	// Ways are only blocked by what they get closer to than this. It is less than the distance to keep, so a box can't
	// be caught by the seams between voxels when it goes along them.
	double inner_margin = 0;
	double max_ground_slope;
};

Hit Mover::sweep(const Vector3d position, const Vector3d motion) const {
	Hit best;
	for (const TurnedBoxObstacle &obstacle : obstacles) {
		const SeparatingAxes &axes = get_axes(obstacle);
		LineOverlap overlap;
		if (!get_line_overlap(axes, obstacle.shape, position, motion, inner_margin, overlap) || overlap.end <= 0) {
			continue;
		}
		double t = 0;
		Vector3d normal = overlap.begin_normal;
		if (overlap.begin < 0) {
			// Already a tiny bit inside, because of rounding
			normal = get_separation(axes, obstacle.shape, position).normal;
			if (math::dot(normal, motion) >= 0) {
				continue;
			}
		} else {
			t = math::max(overlap.begin + (margin - inner_margin) / math::dot(normal, motion), 0.0);
			if (t > best.t) {
				continue;
			}
			// Near an edge, the box can go on until it is at the margin of the other side too
			LineOverlap margin_overlap;
			if (get_line_overlap(axes, obstacle.shape, position, motion, margin, margin_overlap)) {
				t = math::max(t, margin_overlap.begin);
			}
		}
		if (t < best.t || (best.found && t == best.t && normal.y > best.normal.y)) {
			best.t = t;
			best.normal = normal;
			best.found = true;
		}
	}
	return best;
}

// Finds what carries the box: up to two margins below it
Floor Mover::find_floor(const Vector3d position) const {
	Floor floor;
	const double reach = (1 + ROUNDING_TOLERANCE) * settings.margin;
	const double max_reach = reach / math::max(settings.min_ground_normal_y, 0.001);
	const Hit hit = sweep(position, get_vertical(-max_reach));
	if (hit.found && is_walkable(hit.normal) && hit.t * max_reach <= reach / hit.normal.y) {
		floor.found = true;
		floor.normal = hit.normal;
	}
	return floor;
}

Vector3d Mover::move_vertically(const Vector3d position, const double motion, bool &out_slid) const {
	out_slid = false;
	if (motion == 0) {
		return position;
	}
	Vector3d pos = position;
	Vector3d direction = get_vertical(motion);
	double remaining = 1;
	Normals slopes;

	for (unsigned int i = 0; i < 4; ++i) {
		const Hit hit = sweep(pos, direction * remaining);
		if (hit.found && !out_slid && hit.t * Math::abs(motion) <= settings.tolerance) {
			// Rounding must not move boxes that stand still
		} else {
			pos += direction * (remaining * hit.t);
		}
		if (!hit.found || motion > 0 || is_walkable(hit.normal)) {
			break;
		}
		// Too steep to stand on it, so the box slides down
		remaining *= 1 - hit.t;
		const Vector3d down = get_vertical(motion);
		if (slopes.count == 0) {
			direction = down - hit.normal * math::dot(down, hit.normal);
		} else if (slopes.count == 1) {
			const Vector3d edge = math::cross(slopes.items[0], hit.normal);
			const double length_squared = math::length_squared(edge);
			if (length_squared < 1.0e-12) {
				break;
			}
			direction = edge * (math::dot(down, edge) / length_squared);
		} else {
			break;
		}
		slopes.add(hit.normal);
		out_slid = true;
	}
	return pos;
}

// Gets a motion that does not go into any of the planes. On a floor, the horizontal speed stays the same.
Vector3d Mover::limit_direction(const Vector3d horizontal_motion, const Normals &floors, const Normals &walls) const {
	const double epsilon = 1.0e-9 * math::length(horizontal_motion);
	Vector3d motion = horizontal_motion;

	// Walls are vertical for a box that walks, so it does not slide up or down along them
	for (unsigned int i = 0; i < walls.count; ++i) {
		const Vector3d normal = get_horizontal(walls.items[i]);
		const double length_squared = math::length_squared(normal);
		const double d = math::dot(motion, normal);
		if (length_squared > 1.0e-12 && d < 0) {
			motion -= normal * (d / length_squared);
		}
	}
	for (unsigned int i = 0; i < walls.count; ++i) {
		if (dot_horizontal(motion, walls.items[i]) < -epsilon) {
			// A corner
			return Vector3d();
		}
	}

	if (floors.count == 0) {
		return motion;
	}
	Vector3d floor;
	double rise = -MAX_DOUBLE;
	for (unsigned int i = 0; i < floors.count; ++i) {
		const double floor_rise = get_rise(floors.items[i], motion);
		if (floor_rise > rise) {
			rise = floor_rise;
			floor = floors.items[i];
		}
	}
	motion.y = rise;

	for (unsigned int i = 0; i < walls.count; ++i) {
		if (math::dot(motion, walls.items[i]) >= -epsilon) {
			continue;
		}
		// The way along the floor goes into a wall that is not vertical. Follow the edge between both.
		const Vector3d edge = math::cross(floor, walls.items[i]);
		const double length_squared = math::length_squared(edge);
		if (length_squared < 1.0e-12) {
			return Vector3d();
		}
		motion = edge * (dot_horizontal(horizontal_motion, edge) / length_squared);
		for (unsigned int j = 0; j < walls.count; ++j) {
			if (math::dot(motion, walls.items[j]) < -epsilon) {
				return Vector3d();
			}
		}
		for (unsigned int j = 0; j < floors.count; ++j) {
			if (math::dot(motion, floors.items[j]) < -epsilon) {
				return Vector3d();
			}
		}
		break;
	}
	return motion;
}

// Same order as `VoxelBoxMover`, so the results are the same where nothing is turned. Returns false if the box meets
// something turned. In that case the position is not changed.
bool Mover::walk_along_axes(Vector3d &position, const Vector3d motion, Walls &out_walls) const {
	Vector3d pos = position;
	for (const Vector3d leg : { Vector3d(motion.x, 0, 0), Vector3d(0, 0, motion.z) }) {
		if (leg.x == 0 && leg.z == 0) {
			continue;
		}
		const Hit hit = sweep(pos, leg);
		if (hit.found) {
			if (!is_world_axis(hit.normal)) {
				out_walls.count = 0;
				return false;
			}
			out_walls.add({ pos, leg, hit.normal });
		}
		pos += leg * hit.t;
	}
	position = pos;
	return true;
}

void Mover::walk_straight(Vector3d &position, const Vector3d motion, const Floor &floor, Walls &out_walls) const {
	Normals floors;
	Normals wall_normals;
	if (floor.found) {
		floors.add(floor.normal);
	}
	Vector3d remaining = motion;
	const double min_length = 1.0e-9 * math::length(motion);

	for (unsigned int i = 0; i < 8; ++i) {
		const Vector3d way = limit_direction(remaining, floors, wall_normals);
		if (dot_horizontal(way, motion) <= 0 || math::length(way) <= min_length) {
			break;
		}
		const Hit hit = sweep(position, way);
		position += way * hit.t;
		if (!hit.found) {
			break;
		}
		remaining = get_horizontal(way) * (1 - hit.t);
		if (is_walkable(hit.normal)) {
			floors.add(hit.normal);
		} else {
			wall_normals.add(hit.normal);
			out_walls.add({ position, remaining, hit.normal });
		}
	}
}

// Returns true if the box went along the axes of the world
bool Mover::walk(Vector3d &position, const Vector3d motion, const Floor &floor, Walls &out_walls) const {
	if (!floor.is_turned() && walk_along_axes(position, motion, out_walls)) {
		return true;
	}
	walk_straight(position, motion, floor, out_walls);
	return false;
}

// A box that walks down a slope, or over the edge of one, must not be in the air after each step. Flat ground has no
// need for it, so stairs and edges are as they are without anything turned.
void Mover::snap_to_floor(Vector3d &position, const Floor &start_floor, const double horizontal_distance) const {
	double max_step_height = 0;
	for (const TurnedBoxFrame &frame : frames) {
		max_step_height = math::max(max_step_height, frame.max_step_height);
	}
	const double distance =
			math::min(horizontal_distance * max_ground_slope * 1.01, max_step_height) + 2 * settings.margin;
	const Hit hit = sweep(position, get_vertical(-distance));
	if (hit.found && is_walkable(hit.normal) && (start_floor.is_turned() || hit.normal.y != 1) &&
		hit.t * distance > settings.tolerance) {
		position.y -= hit.t * distance;
	}
}

// Sweeps only keep the distance to what stops them. This also keeps it to what was passed.
void Mover::restore_margin(Vector3d &position) const {
	for (unsigned int i = 0; i < 4; ++i) {
		double min_distance = margin - settings.tolerance;
		Vector3d normal;
		bool found = false;
		for (const TurnedBoxObstacle &obstacle : obstacles) {
			const Separation separation = get_separation_from(obstacle, position);
			if (separation.distance < min_distance) {
				min_distance = separation.distance;
				normal = separation.normal;
				found = true;
			}
		}
		if (!found) {
			return;
		}
		double distance = margin - min_distance;
		if (is_walkable(normal)) {
			// A box that stands on a slope must not slide
			distance /= normal.y;
			normal = Vector3d(0, 1, 0);
		}
		// If there is no room for the margin on both sides, go to the middle
		for (const TurnedBoxObstacle &obstacle : obstacles) {
			LineOverlap overlap;
			if (get_line_overlap(get_axes(obstacle), obstacle.shape, position, normal, 0, overlap) &&
				overlap.begin >= 0) {
				distance = math::min(distance, math::max((overlap.begin - min_distance) * 0.5, 0.0));
			}
		}
		if (distance <= settings.tolerance * 0.5) {
			return;
		}
		position += normal * distance;
	}
}

// If something in the way can be climbed, and that gets the box farther than sliding, changes the position and returns
// true. See `try_climb_step` in `VoxelBoxMover`, which has the same rules for boxes that are not turned.
bool Mover::climb(
		const Vector3d base,
		const Vector3d motion,
		const Floor &floor,
		const bool falling,
		const bool walked_along_axes,
		const Walls &walls,
		const double max_y,
		Vector3d &position,
		double &out_climbed_height
) const {
	const double motion_length = math::length(motion);
	const Vector3d motion_direction = motion / motion_length;
	double best_progress = dot_horizontal(position - base, motion_direction);
	bool found = false;

	double previous_top = 0;

	while (true) {
		// Search the lowest thing in the way that is higher than the last one. Heights are those the box has to go up
		// from its path along the floor, including the margin.
		double top = MAX_DOUBLE;
		double extension = 0;
		unsigned int wall_index = 0;

		for (unsigned int i = 0; i < walls.count; ++i) {
			const Wall &wall = walls.items[i];
			const Vector3d wall_direction = get_horizontal(wall.normal);
			const double wall_direction_length = math::length(wall_direction);
			if (wall_direction_length < 0.000001 ||
				-dot_horizontal(motion_direction, wall_direction) < MIN_CLIMB_DIRECTION * wall_direction_length) {
				continue;
			}
			const double length = math::length(wall.motion);
			if (length <= 0) {
				continue;
			}
			const Vector3d direction = wall.motion / length;
			const double slope = floor.found ? get_rise(floor.normal, direction) : 0;
			const Vector3d way(direction.x, slope, direction.z);

			for (const TurnedBoxObstacle &obstacle : obstacles) {
				const SeparatingAxes &axes = get_axes(obstacle);
				LineOverlap overlap;
				if (!get_line_overlap(axes, obstacle.shape, wall.position, way, 0, overlap) || overlap.begin < 0 ||
					is_walkable(overlap.begin_normal)) {
					continue;
				}
				const double margin_length = -margin / math::dot(way, overlap.begin_normal);
				if (overlap.begin - margin_length >= length) {
					continue;
				}
				// The top is where it is no longer too steep to walk
				double top_t;
				double obstacle_top;
				if (!find_top_over_path(
							axes,
							obstacle.shape,
							wall.position,
							direction,
							slope + max_ground_slope * 1.0001,
							margin,
							overlap.begin + margin_length * 0.5,
							top_t,
							obstacle_top
					)) {
					continue;
				}
				obstacle_top += max_ground_slope * 1.0001 * top_t;

				// Steps are as high as they are along the normal of the floor
				const double max_top =
						frames[obstacle.frame_index].max_step_height / floor.normal.y + margin + STEP_HEIGHT_TOLERANCE;
				if (obstacle_top <= previous_top || obstacle_top > max_top || obstacle_top > top ||
					(falling && wall.position.y + obstacle_top - margin > max_y)) {
					continue;
				}
				const double obstacle_extension = math::max(top_t - length, 0.0);
				// If its side leans away, the box has to go farther. Not more than it goes up.
				if (obstacle_extension > math::max(1.5 * margin_length, 0.5 * obstacle_top)) {
					continue;
				}
				if (obstacle_top < top || obstacle_extension < extension) {
					top = obstacle_top;
					extension = obstacle_extension;
					wall_index = i;
				}
			}
		}

		if (top == MAX_DOUBLE) {
			break;
		}
		previous_top = top;

		const Wall &wall = walls.items[wall_index];
		const Vector3d extra = math::length_squared(wall.motion) > 0
				? wall.motion * (extension / math::length(wall.motion))
				: Vector3d();
		const Vector3d start = walked_along_axes ? base : wall.position;
		Vector3d pos = start;
		double lift = top;
		if (falling) {
			lift = math::min(lift, max_y - pos.y);
		}
		if (sweep(pos, get_vertical(lift)).found) {
			// No room above. Higher steps don't fit either.
			break;
		}
		pos.y += lift;

		Walls unused_walls;
		walk(pos, (walked_along_axes ? motion : wall.motion) + extra, floor, unused_walls);
		if (dot_horizontal(pos - base, motion_direction) <= best_progress + MIN_CLIMB_PROGRESS) {
			continue;
		}

		// Lower it onto the ground, or to where it would be without the step
		const double path_y = start.y + (floor.found ? get_rise(floor.normal, get_horizontal(pos - start)) : 0);
		const double lowering = pos.y - path_y;
		if (lowering > 0) {
			const Hit hit = sweep(pos, get_vertical(-lowering));
			if (hit.found && !is_walkable(hit.normal)) {
				continue;
			}
			pos.y -= lowering * hit.t;
		}
		restore_margin(pos);
		if (falling) {
			pos.y = math::min(pos.y, max_y);
		}
		const double progress = dot_horizontal(pos - base, motion_direction);
		if (progress <= best_progress + MIN_CLIMB_PROGRESS) {
			continue;
		}
		best_progress = progress;
		position = pos;
		out_climbed_height = math::max(pos.y - path_y, 0.0);
		found = true;
	}
	return found;
}

bool Mover::find_ground(const Vector3d position, TurnedBoxMoveResult &result) const {
	const Vector3d middle = position - get_vertical(settings.box_size.y * 0.5);
	const double min_distance = margin - (1 + ROUNDING_TOLERANCE) * settings.margin;
	const double max_distance = margin + (1 + ROUNDING_TOLERANCE) * settings.margin;
	const double distance_tolerance = ROUNDING_TOLERANCE * settings.margin;

	double best_distance = MAX_DOUBLE;

	const auto add = [&](const unsigned int index, const Vector3d normal) {
		const TurnedBoxObstacle &obstacle = obstacles[index];
		const BoxAxes &box_axes = frames[obstacle.frame_index].box_axes;
		const Vector3d relative = middle - obstacle.shape.center;
		// Nearest point
		Vector3d point = obstacle.shape.center;
		const Vector3d half_size = obstacle.size * 0.5;
		point += box_axes.x * math::clamp(math::dot(box_axes.x, relative), -half_size.x, half_size.x);
		point += box_axes.y * math::clamp(math::dot(box_axes.y, relative), -half_size.y, half_size.y);
		point += box_axes.z * math::clamp(math::dot(box_axes.z, relative), -half_size.z, half_size.z);

		const double distance = math::length(get_horizontal(point - middle));
		if (distance > best_distance + distance_tolerance) {
			return;
		}
		if (distance > best_distance - distance_tolerance) {
			// Rounding must not decide between boxes at the same distance
			const TurnedBoxObstacle &other = obstacles[result.ground_obstacle];
			const Vector3i a = obstacle.voxel;
			const Vector3i b = other.voxel;
			if (obstacle.frame_index != other.frame_index) {
				if (obstacle.frame_index > other.frame_index) {
					return;
				}
			} else if (!(a.z != b.z ? a.z < b.z : (a.x != b.x ? a.x < b.x : a.y < b.y))) {
				return;
			}
		}
		best_distance = distance;
		result.ground_obstacle = index;
		result.ground_normal = normal;
		result.ground_position = point;
	};

	for (unsigned int i = 0; i < obstacles.size(); ++i) {
		const TurnedBoxObstacle &obstacle = obstacles[i];
		if (!obstacle.can_be_ground) {
			continue;
		}
		const Separation separation = get_separation_from(obstacle, position);
		if (separation.distance < min_distance || separation.distance > max_distance ||
			!is_walkable(separation.normal)) {
			continue;
		}
		// The distance at an edge is also small for something that is beside the box, not below it
		LineOverlap line_below;
		if (!get_line_overlap(
					get_axes(obstacle), obstacle.shape, position, Vector3d(0, -1, 0), inner_margin, line_below
			)) {
			continue;
		}
		const Vector3d normal = separation.normal;
		add(i, normal);
		if (normal.y == 1) {
			continue;
		}

		// A box on a slope only touches it with an edge or a corner. Voxels under the box with the same surface carry
		// it too, so the one under the middle is found, like on flat ground.
		const BoxAxes &box_axes = frames[obstacle.frame_index].box_axes;
		const Vector3d factors(
				0.5 * Math::abs(math::dot(box_axes.x, normal)),
				0.5 * Math::abs(math::dot(box_axes.y, normal)),
				0.5 * Math::abs(math::dot(box_axes.z, normal))
		);
		const double level = math::dot(normal, obstacle.shape.center) + math::dot(factors, obstacle.size);
		for (unsigned int j = 0; j < obstacles.size(); ++j) {
			const TurnedBoxObstacle &other = obstacles[j];
			if (j == i || other.frame_index != obstacle.frame_index || !other.can_be_ground) {
				continue;
			}
			const double other_level = math::dot(normal, other.shape.center) + math::dot(factors, other.size);
			LineOverlap overlap;
			if (Math::abs(other_level - level) <= distance_tolerance &&
				get_line_overlap(get_axes(other), other.shape, position, Vector3d(0, -1, 0), 0, overlap) &&
				overlap.end > 0) {
				add(j, normal);
			}
		}
	}
	return result.ground_obstacle != TurnedBoxMoveResult::NO_GROUND;
}

// Tells if a way does not go through something that the box does not overlap at the start
bool Mover::is_way_free(const Vector3d position, const Vector3d direction, const double distance) const {
	for (const TurnedBoxObstacle &obstacle : obstacles) {
		LineOverlap overlap;
		if (get_line_overlap(get_axes(obstacle), obstacle.shape, position, direction, 0, overlap) &&
			overlap.begin < distance && overlap.end > 0 &&
			get_separation_from(obstacle, Vector3d()).distance >= -settings.tolerance) {
			return false;
		}
	}
	return true;
}

// Searches how far the box has to go in a direction until it overlaps nothing
bool Mover::find_exit(
		const Vector3d position,
		const Vector3d direction,
		const double max_distance,
		double &out_distance
) const {
	double distance = 0;
	bool moved = true;
	while (moved) {
		moved = false;
		for (const TurnedBoxObstacle &obstacle : obstacles) {
			LineOverlap overlap;
			if (get_separation_from(obstacle, position + direction * distance).distance < -settings.tolerance &&
				get_line_overlap(get_axes(obstacle), obstacle.shape, position, direction, margin, overlap) &&
				overlap.end > distance) {
				distance = overlap.end;
				if (distance > max_distance) {
					return false;
				}
				moved = true;
			}
		}
	}
	out_distance = distance;
	return is_way_free(position, direction, distance);
}

bool Mover::let_out(Vector3d &position) const {
	ShortList<Vector3d, 64> directions;
	double max_step_height = 0;
	const auto add_direction = [&directions](const Vector3d direction) {
		for (unsigned int i = 0; i < directions.count; ++i) {
			if (math::dot(directions.items[i], direction) > 1 - 1.0e-9) {
				return;
			}
		}
		directions.add(direction);
	};

	add_direction(Vector3d(0, 1, 0));
	for (const Vector3d direction : { Vector3d(1, 0, 0), Vector3d(0, 0, 1), Vector3d(0, 1, 0) }) {
		add_direction(direction);
		add_direction(-direction);
	}
	for (const TurnedBoxObstacle &obstacle : obstacles) {
		if (get_separation_from(obstacle, Vector3d()).distance < -settings.tolerance) {
			const TurnedBoxFrame &frame = frames[obstacle.frame_index];
			max_step_height = math::max(max_step_height, frame.max_step_height);
			for (const Vector3d direction : { frame.box_axes.x, frame.box_axes.y, frame.box_axes.z }) {
				add_direction(direction);
				add_direction(-direction);
			}
		}
	}

	double distance;
	if (find_exit(Vector3d(), Vector3d(0, 1, 0), max_step_height + 2 * margin + STEP_HEIGHT_TOLERANCE, distance)) {
		position = get_vertical(distance);
		return true;
	}

	double best_distance = settings.max_exit_distance;
	bool found = false;
	for (unsigned int i = 0; i < directions.count; ++i) {
		if (find_exit(Vector3d(), directions.items[i], best_distance, distance) && distance < best_distance) {
			best_distance = distance;
			position = directions.items[i] * distance;
			found = true;
		}
	}
	if (found) {
		return true;
	}

	// In a corner, it takes two directions
	for (unsigned int i = 0; i < directions.count; ++i) {
		const Vector3d direction = directions.items[i];
		for (const TurnedBoxObstacle &obstacle : obstacles) {
			LineOverlap overlap;
			if (get_separation_from(obstacle, Vector3d()).distance >= -settings.tolerance ||
				!get_line_overlap(get_axes(obstacle), obstacle.shape, Vector3d(), direction, margin, overlap) ||
				overlap.end <= 0 || overlap.end >= best_distance || !is_way_free(Vector3d(), direction, overlap.end)) {
				continue;
			}
			const Vector3d corner = direction * overlap.end;
			for (unsigned int j = 0; j < directions.count; ++j) {
				if (Math::abs(math::dot(directions.items[j], direction)) > 0.999 ||
					!find_exit(corner, directions.items[j], best_distance, distance)) {
					continue;
				}
				const Vector3d exit = corner + directions.items[j] * distance;
				const double exit_distance = math::length(exit);
				if (exit_distance < best_distance) {
					best_distance = exit_distance;
					position = exit;
					found = true;
				}
			}
		}
	}
	return found;
}

TurnedBoxMoveResult Mover::move() {
	TurnedBoxMoveResult result;
	const Vector3d motion = settings.motion;
	Vector3d start;

	if (zylann::voxel::is_overlapping(frames, obstacles, settings.tolerance) && !let_out(start)) {
		result.stuck = true;
		// Only what would be deeper than now is in the way
		double depth = 0;
		for (const TurnedBoxObstacle &obstacle : obstacles) {
			depth = math::max(depth, -get_separation_from(obstacle, start).distance);
		}
		margin = -depth;
		inner_margin = -depth - settings.margin;
	}

	bool slid = false;
	Vector3d pos = move_vertically(start, motion.y, slid);

	const Vector3d horizontal_motion = get_horizontal(motion);
	// Rounding of the caller can give vertical motions a tiny horizontal part, and the other way around
	const double horizontal_length = math::length(horizontal_motion);
	const bool walking = horizontal_length > math::max(Math::abs(motion.y) * 0.000001, 1.0e-15);
	const bool rising = motion.y > 0.000001 * horizontal_length;

	if (walking) {
		Floor floor;
		if (!rising && !slid) {
			floor = find_floor(pos);
		}
		const Vector3d base = pos;
		Walls walls;
		const bool walked_along_axes = walk(pos, horizontal_motion, floor, walls);

		if (floor.found) {
			snap_to_floor(pos, floor, math::length(get_horizontal(pos - base)));
		}
		if (!result.stuck) {
			if (settings.can_climb && walls.count > 0 && !rising) {
				const bool vertical = motion.y < -0.000001 * horizontal_length;
				// Was there ground right below at the start?
				const double fall = start.y - base.y;
				const bool falling =
						vertical && (slid || !floor.found || fall > (1 + ROUNDING_TOLERANCE) * margin / floor.normal.y);
				if (!falling || settings.can_climb_when_falling) {
					result.stepped_up =
							climb(base,
								  horizontal_motion,
								  floor,
								  falling,
								  walked_along_axes,
								  walls,
								  start.y,
								  pos,
								  result.climbed_height);
				}
			}
		}
	}
	if (!result.stuck) {
		restore_margin(pos);
	}

	result.motion = pos;

	// What was asked for is not reached. This is not about rounding, or about being let out.
	const Vector3d moved = pos - start;
	const double min_difference = 1.0e-9 * math::length(motion);
	unsigned int sides = 0;
	for (unsigned int axis = 0; axis < Vector3d::AXIS_COUNT; ++axis) {
		if (motion[axis] < -min_difference && moved[axis] > motion[axis] + min_difference) {
			sides |= 1u << (2 * axis);
		} else if (motion[axis] > min_difference && moved[axis] < motion[axis] - min_difference) {
			sides |= 2u << (2 * axis);
		}
	}
	result.blocked_sides = static_cast<uint8_t>(sides);

	// A box that goes up on its own is not carried by what is below
	const bool went_up = rising && (moved.y >= motion.y || moved.y > settings.margin * ROUNDING_TOLERANCE);
	if (!went_up) {
		find_ground(pos, result);
	}
	return result;
}

} // namespace

bool is_overlapping(
		Span<const TurnedBoxFrame> frames,
		Span<const TurnedBoxObstacle> obstacles,
		const double tolerance
) {
	for (const TurnedBoxObstacle &obstacle : obstacles) {
		if (get_separation(frames[obstacle.frame_index].axes, obstacle.shape, Vector3d()).distance < -tolerance) {
			return true;
		}
	}
	return false;
}

TurnedBoxMoveResult move_turned_box(
		Span<const TurnedBoxFrame> frames,
		Span<const TurnedBoxObstacle> obstacles,
		const TurnedBoxMoveSettings &settings
) {
	ZN_PROFILE_SCOPE();
	return Mover(frames, obstacles, settings).move();
}

} // namespace zylann::voxel
