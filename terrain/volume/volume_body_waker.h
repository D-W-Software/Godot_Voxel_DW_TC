#ifndef VOXEL_VOLUME_BODY_WAKER_H
#define VOXEL_VOLUME_BODY_WAKER_H

#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/ref_counted.h"
#include "../../util/godot/classes/world_3d.h"
#include "../../util/godot/core/rid.h"
#include "../../util/godot/core/transform_3d.h"

namespace zylann::voxel {

// Wakes rigid bodies in boxes, see `VolumeBody`.
//
// If physics run on a separate thread, that is only possible in physics frames, so boxes wait for the next one. It
// keeps itself alive until then, because what was below the bodies can be freed in the meantime.
class VoxelVolumeBodyWaker : public RefCounted {
	GDCLASS(VoxelVolumeBodyWaker, RefCounted)
public:
	VoxelVolumeBodyWaker();
	~VoxelVolumeBodyWaker();

	void wake(const Ref<World3D> &world, const Transform3D &box_transform, const Vector3 half_size);

private:
	struct Box {
		// A reference, so that its space is still there
		Ref<World3D> world;
		Transform3D transform;
		Vector3 half_size;
	};

	void wake_now(const Box &box);
	void on_physics_frame(const Ref<RefCounted> &self);

	// When compiling with GodotCpp, `_bind_methods` is not optional.
	static void _bind_methods() {}

	RID _shape;
	StdVector<Box> _waiting_boxes;
	bool _has_separate_thread = false;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_BODY_WAKER_H
