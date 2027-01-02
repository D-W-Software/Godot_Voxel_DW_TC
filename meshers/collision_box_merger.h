#ifndef VOXEL_COLLISION_BOX_MERGER_H
#define VOXEL_COLLISION_BOX_MERGER_H

#include "../util/containers/std_vector.h"
#include "../util/math/box3i.h"
#include "../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

class VoxelBuffer;

namespace blocky {
struct BakedLibrary;
}

// Turns the collision boxes of voxels into few boxes that cover the same space and don't overlap. Two boxes are only
// joined if they have the whole side between them in common, so the result has no more space than the voxels.
//
// Coordinates are rounded to multiples of 1/65536 of a voxel. That makes all comparisons exact, and boxes which only
// miss each other because of rounding still match. Anything thinner is ignored.
namespace collision_box_merger {

static constexpr int UNITS_PER_VOXEL = 65536;

// Coordinates are in units, relative to the minimum corner of the area
struct Box {
	Vector3i min;
	Vector3i max;

	bool operator==(const Box &other) const {
		return min == other.min && max == other.max;
	}
};

// Appends to `out_boxes`. `area` is in voxels of the buffer, which must contain it. Models count if their collision
// mask has bits in common with `collision_mask`. Boxes may be larger than their voxel: what is outside of the area is
// kept too. The library must be locked by the caller.
void merge_blocky_voxels(
		const VoxelBuffer &voxels,
		const Box3i area,
		const blocky::BakedLibrary &library,
		const uint32_t collision_mask,
		StdVector<Box> &out_boxes
);

// Every voxel that has a color other than 0 is a cube, as with `VoxelBoxMover`
void merge_colored_cubes(const VoxelBuffer &voxels, const Box3i area, StdVector<Box> &out_boxes);

} // namespace collision_box_merger
} // namespace zylann::voxel

#endif // VOXEL_COLLISION_BOX_MERGER_H
