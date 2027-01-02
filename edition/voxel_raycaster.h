#ifndef VOXEL_RAYCASTER_H
#define VOXEL_RAYCASTER_H

#include "../util/godot/classes/ref_counted.h"
#include "../util/godot/core/array.h"
#include "voxel_raycast_result.h"

namespace zylann::voxel {

// Finds the first voxel that a ray hits in several terrains and volumes. Must be used from the main thread.
class VoxelRaycaster : public RefCounted {
	GDCLASS(VoxelRaycaster, RefCounted)
public:
	// Returns null if nothing is hit
	static Ref<VoxelRaycastResult> cast_ray(
			const Vector3 origin,
			const Vector3 direction,
			const Array nodes,
			const float max_distance,
			const uint32_t collision_mask
	);

private:
	static void _bind_methods();
};

} // namespace zylann::voxel

#endif // VOXEL_RAYCASTER_H
