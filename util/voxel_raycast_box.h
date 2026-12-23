#ifndef ZN_VOXEL_RAYCAST_BOX_H
#define ZN_VOXEL_RAYCAST_BOX_H

#include "math/box3i.h"
#include "voxel_raycast.h"
#include <cstdint>
#include <limits>

namespace zylann {

// Tells when a ray can no longer be inside of a box, so there is no need to follow it further.
// Cells are compared instead of distances, because distances are less precise far from the origin of the ray. A ray
// that hits something in the box always goes through the same cells as if there was no box.
struct VoxelRaycastBoxExit {
	// The ray left the box, or can not enter it, in every cell outside of these inclusive limits
	Vector3i min_pos;
	Vector3i max_pos;

	// Never exits
	VoxelRaycastBoxExit() :
			min_pos(Vector3iUtil::create(std::numeric_limits<int32_t>::min())),
			max_pos(Vector3iUtil::create(std::numeric_limits<int32_t>::max())) {}

	template <typename Vec3f_T>
	VoxelRaycastBoxExit(const Box3i &box, const Vec3f_T &ray_direction) : VoxelRaycastBoxExit() {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			// The ray may still enter the box from the side it comes from
			if (!(ray_direction[axis] > 0)) {
				min_pos[axis] = box.position[axis];
			}
			if (!(ray_direction[axis] < 0)) {
				max_pos[axis] = box.position[axis] + (box.size[axis] - 1);
			}
		}
	}

	inline bool has_exited(const Vector3i pos) const {
		return pos.x < min_pos.x || pos.y < min_pos.y || pos.z < min_pos.z || //
				pos.x > max_pos.x || pos.y > max_pos.y || pos.z > max_pos.z;
	}
};

// Same as `voxel_raycast`, but returns false as soon as the ray exits a box. The predicate must not accept cells outside
// of the box, otherwise the result can be different.
template <typename Vec3f_T, typename Predicate_F> // f(VoxelRaycastState) -> bool
bool voxel_raycast_until_exit(
		const Vec3f_T ray_origin,
		const Vec3f_T ray_direction,
		Predicate_F &predicate,
		const real_t max_distance,
		const VoxelRaycastBoxExit &box_exit,
		Vector3i &out_hit_pos,
		Vector3i &out_prev_pos,
		float &out_distance_along_ray,
		float &out_distance_along_ray_prev
) {
	bool exited = false;

	const bool stopped = voxel_raycast(
			ray_origin,
			ray_direction,
			[&predicate, &box_exit, &exited](const VoxelRaycastState &rs) {
				if (box_exit.has_exited(rs.hit_position)) {
					exited = true;
					return true;
				}
				return predicate(rs);
			},
			max_distance,
			out_hit_pos,
			out_prev_pos,
			out_distance_along_ray,
			out_distance_along_ray_prev
	);

	return stopped && !exited;
}

} // namespace zylann

#endif // ZN_VOXEL_RAYCAST_BOX_H
