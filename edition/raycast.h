#ifndef VOXEL_RAYCAST_FUNCS_H
#define VOXEL_RAYCAST_FUNCS_H

#include "../meshers/voxel_mesher.h"
#include "../util/containers/fixed_array.h"
#include "../util/godot/core/transform_3d.h"
#include "../util/godot/core/vector3.h"
#include "../util/math/box3i.h"
#include "../util/math/vector3d.h"
#include "voxel_raycast_result.h"

namespace zylann::voxel {

class VoxelData;
class VoxelMesherBlocky;
class VoxelBlockyLibraryBase;

Ref<VoxelRaycastResult> raycast_sdf(
		const VoxelData &voxel_data,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint8_t binary_search_iterations,
		const bool normal_enabled
);

Ref<VoxelRaycastResult> raycast_blocky(
		const VoxelData &voxel_data,
		const VoxelMesherBlocky &mesher,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint32_t p_collision_mask
);

Ref<VoxelRaycastResult> raycast_nonzero(
		const VoxelData &voxel_data,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint8_t p_channel
);

Ref<VoxelRaycastResult> raycast_generic(
		const VoxelData &voxel_data,
		const Ref<VoxelMesher> mesher,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint32_t p_collision_mask,
		const uint8_t binary_search_iterations,
		const bool normal_enabled
);

Ref<VoxelRaycastResult> raycast_generic_world(
		const VoxelData &voxel_data,
		const Ref<VoxelMesher> mesher,
		const Transform3D &to_world,
		const Vector3 ray_origin_world,
		const Vector3 ray_dir_world,
		const float max_distance_world,
		const uint32_t p_collision_mask,
		const uint8_t binary_search_iterations,
		const bool normal_enabled
);

// Fork: rays against the collision boxes of voxels in nodes that can be anywhere, turned, scaled and skewed. All of it
// is computed with 64 bits and relative to the origin of the node, so it is as precise far from the world origin.

struct VoxelBoxRay {
	Vector3d origin;
	// Has length 1
	Vector3d direction;
	double max_distance;

	// Follows the rules of `raycast_generic_world`: `p_max_distance` counts in lengths of `p_direction`, and the ray
	// goes backwards if it is negative. Returns false if the ray has no length.
	bool set(const Vector3 p_origin, const Vector3 p_direction, const float p_max_distance);
};

// The same ray in voxels of a node. Distances along it are still those in the world, so nothing has to be converted
// back, whatever the scale is.
struct VoxelBoxLocalRay {
	Vector3d origin;
	// Movement in voxels for a distance of 1 in the world
	Vector3d direction;
	// For each axis of the node, a vector in the world that is perpendicular to the two other axes
	FixedArray<Vector3d, 3> world_normals;

	// Returns false if the node is flat, because a scale is zero, or if its transform is not finite
	bool set(const VoxelBoxRay &ray, const Transform3D &to_world);
	// Returns false if the ray doesn't touch the box. The distance is 0 if the ray starts inside.
	bool enters_box(const Box3i &box, const double max_distance, double &out_distance) const;
};

// Tells where voxels have collision boxes
struct VoxelBoxShapes {
	// Null if all voxels that are not zero are cubes
	Ref<VoxelBlockyLibraryBase> library;
	// Of `VoxelBuffer`
	unsigned int channel = 0;

	// Returns false if it is not a mesher for blocky or cubic voxels. Otherwise, `out_can_hit` tells if there is
	// anything to hit.
	bool set(const Ref<VoxelMesher> &mesher, bool &out_can_hit);
};

struct VoxelBoxRayHit {
	Vector3i position;
	Vector3i previous_position;
	double distance = 0.0;
	// In the world. Zero if the ray starts inside of a collision box that is larger than its voxel.
	Vector3 normal;
};

Ref<VoxelRaycastResult> make_raycast_result(const VoxelBoxRayHit &hit);

// Finds the first voxel of a terrain. Like all raycasts of terrains, it never hits the voxel in which the ray starts.
// If `cut_distance` is less than `max_distance`, hits beyond it may be missing.
bool raycast_boxes_terrain(
		const VoxelData &voxel_data,
		const VoxelBoxShapes &shapes,
		const VoxelBoxLocalRay &ray,
		const double max_distance,
		const double cut_distance,
		const uint32_t collision_mask,
		VoxelBoxRayHit &out_hit
);

// Same for a volume: only voxels in the used box can be hit, and the value 0 is always air
bool raycast_boxes_volume(
		const VoxelData &voxel_data,
		const Box3i &used_box,
		const VoxelBoxShapes &shapes,
		const VoxelBoxLocalRay &ray,
		const double max_distance,
		const uint32_t collision_mask,
		VoxelBoxRayHit &out_hit
);

} // namespace zylann::voxel

#endif // VOXEL_RAYCAST_FUNCS_H
