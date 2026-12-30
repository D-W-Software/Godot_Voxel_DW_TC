#ifndef VOXEL_BOX_MOVE_RESULT_H
#define VOXEL_BOX_MOVE_RESULT_H

#include "../../util/godot/classes/ref_counted.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/math/vector3.h"
#include "../../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

// What happened to a box moved by `VoxelBoxMover`
struct BoxMoveInfo {
	// In world space
	Vector3 motion;
	// In world space. Zero if not on ground.
	Vector3 ground_position;
	// In the space of the terrain. Zero if not on ground.
	Vector3i ground_voxel;
	// In world units. Can be 0 after a climb, if the box went over something and came down again.
	real_t climbed_height = 0;
	// Combination of `VoxelBoxMoveResult::Side`
	uint8_t blocked_sides = 0;
	bool on_ground = false;
	bool stepped_up = false;
	// Tells if all voxels that were searched are loaded. False if they could not be searched.
	bool area_loaded = false;
};

// Reports to scripts what happened to a box moved by `VoxelBoxMover`. It can be used again for each move, so moves
// don't have to create objects.
class VoxelBoxMoveResult : public RefCounted {
	GDCLASS(VoxelBoxMoveResult, RefCounted)
public:
	// Sides of a box, in the axes of the terrain. Can be combined.
	// For the axis `i`, the negative side is `1 << (2 * i)` and the positive one is `2 << (2 * i)`.
	enum Side { //
		SIDE_NEGATIVE_X = 1,
		SIDE_POSITIVE_X = 2,
		SIDE_NEGATIVE_Y = 4,
		SIDE_POSITIVE_Y = 8,
		SIDE_NEGATIVE_Z = 16,
		SIDE_POSITIVE_Z = 32
	};

	BoxMoveInfo info;

private:
	Vector3 _b_get_motion() const;
	bool _b_is_on_ground() const;
	BitField<Side> _b_get_blocked_sides() const;
	bool _b_is_on_ceiling() const;
	real_t _b_get_climbed_height() const;
	Vector3i _b_get_ground_voxel() const;
	Vector3 _b_get_ground_position() const;
	bool _b_is_area_loaded() const;

	static void _bind_methods();
};

} // namespace zylann::voxel

VARIANT_BITFIELD_CAST(zylann::voxel::VoxelBoxMoveResult::Side)

#endif // VOXEL_BOX_MOVE_RESULT_H
