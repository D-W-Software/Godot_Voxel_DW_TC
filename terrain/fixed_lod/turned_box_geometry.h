#ifndef VOXEL_TURNED_BOX_GEOMETRY_H
#define VOXEL_TURNED_BOX_GEOMETRY_H

#include "../../util/containers/fixed_array.h"
#include "../../util/math/vector3d.h"
#include <cmath>

namespace zylann::voxel {

// Exact collisions of a moving box that does not turn with boxes at any angle. It knows nothing about nodes or voxels.
//
// Two boxes are apart if there is an axis on which their projections are apart. Only 15 axes have to be tested: the
// three of each box, and the cross products of one axis of each. They only depend on how both boxes are turned. So all
// voxels of a volume have the same axes, which are calculated once.
//
// This is the same as shrinking the moving box to the point in its middle, and growing the obstacle by the moving box:
// the grown obstacle is the set of points which are not further from its middle than some distance on each axis.
// Moving the box means moving a point, and finding where it meets an obstacle is a ray against pairs of planes.
//
// 64 bits are always used, so rounding is far below the distance boxes keep from each other.

// Three perpendicular directions of length 1
struct BoxAxes {
	Vector3d x = Vector3d(1, 0, 0);
	Vector3d y = Vector3d(0, 1, 0);
	Vector3d z = Vector3d(0, 0, 1);
};

// Axes on which a moving box and all obstacles that are turned in the same way have to be tested
struct SeparatingAxes {
	static constexpr unsigned int MAX_COUNT = 15;

	FixedArray<Vector3d, MAX_COUNT> directions;
	// Half of the size of the moving box along each of them
	FixedArray<double, MAX_COUNT> mover_extents;
	// Size along each of them of an obstacle with a size of 1 along one of its own axes
	FixedArray<Vector3d, MAX_COUNT> obstacle_factors;
	unsigned int count = 0;
};

// The size is that of the whole moving box, along its own axes
SeparatingAxes get_separating_axes(const BoxAxes &mover_axes, const Vector3d mover_size, const BoxAxes &obstacle_axes);

// An obstacle grown by the moving box
struct GrownObstacle {
	Vector3d center;
	// Distance from the middle to the planes of each axis
	FixedArray<double, SeparatingAxes::MAX_COUNT> extents;
};

GrownObstacle get_grown_obstacle(const SeparatingAxes &axes, const Vector3d center, const Vector3d size);

struct Separation {
	// How far the box is from the obstacle, on the axis where that is the most. Negative if they overlap: then, this is
	// the shortest way out.
	double distance;
	// Direction of that axis, from the obstacle to the box
	Vector3d normal;
};

// `position` is the middle of the moving box
Separation get_separation(const SeparatingAxes &axes, const GrownObstacle &obstacle, const Vector3d position);

// Part of a line that is inside an obstacle, as factors of the direction
struct LineOverlap {
	double begin;
	double end;
	// Direction of the plane through which the line enters
	Vector3d begin_normal;
	// Direction of the plane through which the line leaves
	Vector3d end_normal;
};

// Planes are moved towards the outside by `grow`, which can be negative. Returns false if the line does not go through
// the obstacle.
bool get_line_overlap(
		const SeparatingAxes &axes,
		const GrownObstacle &obstacle,
		const Vector3d position,
		const Vector3d direction,
		const double grow,
		LineOverlap &out_overlap
);

// Searches the highest position along a path over an obstacle, seen from a path that is not horizontal: gets the
// `t >= min_t` at which the height of the upper side of the obstacle above `position + direction * t`, minus
// `slope * t`, is the largest. Returns false if the path does not pass over or under it from there.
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
);

} // namespace zylann::voxel

#endif // VOXEL_TURNED_BOX_GEOMETRY_H
