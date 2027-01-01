#ifndef VOXEL_TEST_OLD_BOX_MOVER_H
#define VOXEL_TEST_OLD_BOX_MOVER_H

#include "../../util/godot/core/aabb.h"
#include "../../util/godot/core/transform_3d.h"
#include "../../util/math/vector3.h"
#include <cstdint>

namespace zylann::voxel {

class VoxelData;
class VoxelMesher;

namespace tests {

// Copy of `VoxelBoxMover` from when it read voxels one by one. It also climbed steps in another way, and did not always
// keep a margin. Otherwise the results of `VoxelBoxMover` must be the same.
class OldBoxMover {
public:
	Vector3 get_motion(
			const Vector3 pos_world,
			const Vector3 motion_world,
			const AABB aabb_world,
			const VoxelData &terrain_data,
			const Transform3D &terrain_transform,
			const VoxelMesher &mesher
	);

	bool intersects(
			const AABB aabb_world,
			const VoxelData &terrain_data,
			const Transform3D &terrain_transform,
			const VoxelMesher &mesher
	) const;

	uint32_t collision_mask = 0xffffffff;
	bool step_climbing_enabled = false;
	real_t max_step_height = 0.5;
	bool has_stepped_up = false;
};

} // namespace tests
} // namespace zylann::voxel

#endif // VOXEL_TEST_OLD_BOX_MOVER_H
