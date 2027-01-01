#ifndef VOXEL_TURNED_BOX_MOVE_H
#define VOXEL_TURNED_BOX_MOVE_H

#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/vector3i.h"
#include "turned_box_geometry.h"

namespace zylann::voxel {

// Moves an upright box between boxes at any angle, with the rules of `VoxelBoxMover`. It knows nothing about nodes.
// Positions are those of the middle of the moving box, relative to where it is at the start.

// What is the same for all obstacles that belong to a node
struct TurnedBoxFrame {
	BoxAxes box_axes;
	SeparatingAxes axes;
	// Highest step that can be climbed, in world units
	double max_step_height = 0;
};

struct TurnedBoxObstacle {
	GrownObstacle shape;
	Vector3d size;
	// For the caller, and to choose between voxels that are equally good
	Vector3i voxel;
	unsigned int frame_index = 0;
	// If false, it only is a wall
	bool can_be_ground = true;
};

struct TurnedBoxMoveSettings {
	Vector3d motion;
	Vector3d box_size;
	// Smallest distance to keep from obstacles
	double margin = 0.001;
	// Distances that are smaller than this don't move a box which stands on something, and don't count as overlap.
	// Must be larger than the rounding of positions.
	double tolerance = 0.00002;
	// Vertical part of the normal of the steepest ground
	double min_ground_normal_y = 0.7071;
	// Boxes that overlap something are not moved further than this to let them out
	double max_exit_distance = 2;
	bool can_climb = false;
	bool can_climb_when_falling = false;
#ifdef VOXEL_TESTS
	// If not null, gets the corners of the way the box takes, from the start to the end
	StdVector<Vector3d> *testing_path = nullptr;
#endif
};

struct TurnedBoxMoveResult {
	static constexpr unsigned int NO_GROUND = 0xffffffff;

	Vector3d motion;
	double climbed_height = 0;
	unsigned int ground_obstacle = NO_GROUND;
	Vector3d ground_normal;
	Vector3d ground_position;
	// Combination of `VoxelBoxMoveResult::Side`, in the axes of the world
	uint8_t blocked_sides = 0;
	bool stepped_up = false;
	// The box overlaps something, and there is no free place near it
	bool stuck = false;
};

// Tells if a box at the start position overlaps something
bool is_overlapping(Span<const TurnedBoxFrame> frames, Span<const TurnedBoxObstacle> obstacles, const double tolerance);

TurnedBoxMoveResult move_turned_box(
		Span<const TurnedBoxFrame> frames,
		Span<const TurnedBoxObstacle> obstacles,
		const TurnedBoxMoveSettings &settings
);

} // namespace zylann::voxel

#endif // VOXEL_TURNED_BOX_MOVE_H
