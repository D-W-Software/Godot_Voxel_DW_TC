#include "turned_box_geometry.h"
#include "../../util/math/funcs.h"
#include <limits>
#include <utility>

namespace zylann::voxel {

namespace {

// Axes closer to each other than this angle, in radians, count as one. Rotations of nodes have rounding, and without
// this they would never have the same axes as the world. Over the size of a few voxels it makes no difference.
constexpr double MIN_ANGLE = 0.000002;

double get_projected_size(const Vector3d size, const BoxAxes &axes, const Vector3d direction) {
	return Math::abs(math::dot(axes.x, direction)) * size.x + Math::abs(math::dot(axes.y, direction)) * size.y +
			Math::abs(math::dot(axes.z, direction)) * size.z;
}

void add_axis(SeparatingAxes &axes, const Vector3d direction) {
	for (unsigned int i = 0; i < axes.count; ++i) {
		if (math::length_squared(math::cross(axes.directions[i], direction)) < MIN_ANGLE * MIN_ANGLE) {
			return;
		}
	}
	axes.directions[axes.count] = direction;
	++axes.count;
}

} // namespace

SeparatingAxes get_separating_axes(const BoxAxes &mover_axes, const Vector3d mover_size, const BoxAxes &obstacle_axes) {
	SeparatingAxes axes;

	// The axes of the moving box are first, so they are used if others are almost the same
	add_axis(axes, mover_axes.x);
	add_axis(axes, mover_axes.y);
	add_axis(axes, mover_axes.z);
	add_axis(axes, obstacle_axes.x);
	add_axis(axes, obstacle_axes.y);
	add_axis(axes, obstacle_axes.z);

	for (const Vector3d a : { mover_axes.x, mover_axes.y, mover_axes.z }) {
		for (const Vector3d b : { obstacle_axes.x, obstacle_axes.y, obstacle_axes.z }) {
			const Vector3d direction = math::cross(a, b);
			const double length = math::length(direction);
			if (length > MIN_ANGLE) {
				add_axis(axes, direction / length);
			}
		}
	}

	for (unsigned int i = 0; i < axes.count; ++i) {
		const Vector3d direction = axes.directions[i];
		axes.mover_extents[i] = 0.5 * get_projected_size(mover_size, mover_axes, direction);
		axes.obstacle_factors[i] = Vector3d(
				0.5 * Math::abs(math::dot(obstacle_axes.x, direction)),
				0.5 * Math::abs(math::dot(obstacle_axes.y, direction)),
				0.5 * Math::abs(math::dot(obstacle_axes.z, direction))
		);
	}
	return axes;
}

GrownObstacle get_grown_obstacle(const SeparatingAxes &axes, const Vector3d center, const Vector3d size) {
	GrownObstacle obstacle;
	obstacle.center = center;
	for (unsigned int i = 0; i < axes.count; ++i) {
		obstacle.extents[i] = axes.mover_extents[i] + math::dot(axes.obstacle_factors[i], size);
	}
	return obstacle;
}

Separation get_separation(const SeparatingAxes &axes, const GrownObstacle &obstacle, const Vector3d position) {
	const Vector3d relative = position - obstacle.center;
	double max_distance = -std::numeric_limits<double>::max();
	unsigned int max_i = 0;
	bool negative = false;
	for (unsigned int i = 0; i < axes.count; ++i) {
		const double x = math::dot(axes.directions[i], relative);
		const double distance = Math::abs(x) - obstacle.extents[i];
		if (distance > max_distance) {
			max_distance = distance;
			max_i = i;
			negative = x < 0;
		}
	}
	return { max_distance, negative ? -axes.directions[max_i] : axes.directions[max_i] };
}

bool get_line_overlap(
		const SeparatingAxes &axes,
		const GrownObstacle &obstacle,
		const Vector3d position,
		const Vector3d direction,
		const double grow,
		LineOverlap &out_overlap
) {
	const Vector3d relative = position - obstacle.center;
	double begin = -std::numeric_limits<double>::max();
	double end = std::numeric_limits<double>::max();
	unsigned int begin_i = 0;
	unsigned int end_i = 0;
	bool begin_positive = false;
	bool end_positive = false;

	for (unsigned int i = 0; i < axes.count; ++i) {
		const double extent = obstacle.extents[i] + grow;
		const double x = math::dot(axes.directions[i], relative);
		const double speed = math::dot(axes.directions[i], direction);
		if (speed == 0) {
			if (Math::abs(x) >= extent) {
				return false;
			}
			continue;
		}
		const bool positive = speed > 0;
		const double side = positive ? extent : -extent;
		const double t0 = (-side - x) / speed;
		const double t1 = (side - x) / speed;
		if (t0 > begin) {
			begin = t0;
			begin_i = i;
			begin_positive = !positive;
		}
		if (t1 < end) {
			end = t1;
			end_i = i;
			end_positive = positive;
		}
		if (begin >= end) {
			return false;
		}
	}

	out_overlap.begin = begin;
	out_overlap.end = end;
	out_overlap.begin_normal = begin_positive ? axes.directions[begin_i] : -axes.directions[begin_i];
	out_overlap.end_normal = end_positive ? axes.directions[end_i] : -axes.directions[end_i];
	return true;
}

bool find_top_over_path(
		const SeparatingAxes &axes,
		const GrownObstacle &obstacle,
		const Vector3d position,
		const Vector3d direction,
		const double slope,
		const double grow,
		const double min_t,
		double &out_t,
		double &out_height
) {
	const Vector3d relative = position - obstacle.center;

	// Each plane of the upper side is a line over the path. The upper side is the lowest of them.
	struct Line {
		double height;
		double slope;
	};
	FixedArray<Line, SeparatingAxes::MAX_COUNT> lines;
	unsigned int line_count = 0;

	// What is over or under the obstacle is limited by vertical planes. They are always among the axes, because the
	// moving box has a vertical axis.
	double begin = min_t;
	double end = std::numeric_limits<double>::max();

	for (unsigned int i = 0; i < axes.count; ++i) {
		const Vector3d normal = axes.directions[i];
		const double extent = obstacle.extents[i] + grow;
		const double x = math::dot(normal, relative);
		const double speed = math::dot(normal, direction);

		if (Math::abs(normal.y) < MIN_ANGLE) {
			if (speed == 0) {
				if (Math::abs(x) >= extent) {
					return false;
				}
				continue;
			}
			const double side = speed > 0 ? extent : -extent;
			begin = math::max(begin, (-side - x) / speed);
			end = math::min(end, (side - x) / speed);
		} else {
			const double side = normal.y > 0 ? extent : -extent;
			lines[line_count] = { (side - x) / normal.y, -speed / normal.y - slope };
			++line_count;
		}
	}
	if (!(begin < end)) {
		return false;
	}

	// Gets the lowest line. If several cross there, takes the one that is the lowest further in the given direction.
	const auto find_lowest = [&lines, line_count](const double t, const double towards) {
		unsigned int best = 0;
		double best_height = std::numeric_limits<double>::max();
		for (unsigned int i = 0; i < line_count; ++i) {
			const double height = lines[i].height + lines[i].slope * t;
			if (height < best_height - 1.0e-12 ||
				(height < best_height + 1.0e-12 && lines[i].slope * towards < lines[best].slope * towards)) {
				best = i;
				best_height = height;
			}
		}
		return best;
	};

	double t = begin;
	unsigned int rising = find_lowest(begin, 1);
	if (lines[rising].slope > 1.0e-9) {
		unsigned int sinking = end == std::numeric_limits<double>::max() ? rising : find_lowest(end, -1);
		if (lines[sinking].slope >= 0) {
			t = end;
		} else {
			// The height first rises, then sinks, so the top is where two lines cross
			for (unsigned int i = 0; i < SeparatingAxes::MAX_COUNT; ++i) {
				const Line a = lines[rising];
				const Line b = lines[sinking];
				t = math::clamp((b.height - a.height) / (a.slope - b.slope), begin, end);
				const unsigned int lowest = find_lowest(t, 0);
				if (lines[lowest].height + lines[lowest].slope * t >= a.height + a.slope * t - 1.0e-12) {
					break;
				}
				if (lines[lowest].slope > 0) {
					rising = lowest;
				} else {
					sinking = lowest;
				}
			}
		}
	}

	const Line line = lines[find_lowest(t, 0)];
	out_t = t;
	out_height = line.height + line.slope * t;
	return true;
}

} // namespace zylann::voxel
