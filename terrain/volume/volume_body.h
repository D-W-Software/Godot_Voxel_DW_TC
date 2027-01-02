#ifndef VOXEL_VOLUME_BODY_H
#define VOXEL_VOLUME_BODY_H

#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/aabb.h"
#include "../../util/godot/core/rid.h"
#include "../../util/godot/core/transform_3d.h"
#include "../../util/godot/macros.h"
#include "../../util/math/vector3i.h"
#include "../../util/non_copyable.h"

ZN_GODOT_FORWARD_DECLARE(class PhysicsDirectSpaceState3D);

namespace zylann::voxel {

class VoxelVolume;

// Body of a `VoxelVolume` in the physics server, with boxes as shapes. It is moved by the volume and nothing else, like
// an `AnimatableBody3D`. Must be used from the main thread.
//
// Physics engines don't handle scaled bodies well, so the body is never scaled, but its shapes are.
//
// Rigid bodies fall asleep when they rest, and physics engines don't always wake them when what is below them moves or
// disappears. So this wakes those near the shapes when they change, and at each move.
class VolumeBody : public NonCopyable {
public:
	struct ChunkBox {
		// In voxels of the volume
		AABB box;
		unsigned int shape_index;
	};
	// Each has at least one box
	using Chunks = StdUnorderedMap<Vector3i, StdVector<ChunkBox>>;

	// Gets the place and the settings of the volume
	explicit VolumeBody(const VoxelVolume &volume);
	~VolumeBody();

	RID get_rid() const {
		return _body;
	}

	void enter_world(const VoxelVolume &volume);
	void exit_world();
	void set_collision_layer(const uint32_t layer);
	void set_collision_mask(const uint32_t mask);

	// If the volume moves to the transform until the next step of the physics, things on it are carried along.
	// If it jumps, they stay.
	void move(const Transform3D &transform);
	void jump(const Transform3D &transform);

	bool has_chunk(const Vector3i chunk_position) const {
		return _chunks.find(chunk_position) != _chunks.end();
	}
	const Chunks &get_chunks() const {
		return _chunks;
	}
	unsigned int get_shape_count() const {
		return _shapes.size();
	}

	// Replaces the boxes of a chunk. Has no effect before `apply_changes`.
	void set_chunk(const Vector3i chunk_position, StdVector<AABB> &&boxes);
	void apply_changes();
	// Forgets all chunks, but their shapes remain until the next call of `apply_changes`
	void replace_all_chunks_later();
	void clear();

	// True if bodies near the volume could not be woken, because the physics server was not accessible. In that case,
	// `wake_pending_bodies` has to be called in the next physics frame.
	bool is_waking_pending() const {
		return !_wake_areas.empty();
	}
	void wake_pending_bodies();

private:
	struct Shape {
		RID rid;
		Vector3i chunk_position;
		unsigned int index_in_chunk;
	};

	struct Change {
		Vector3i chunk_position;
		StdVector<AABB> boxes;
	};

	// A box where bodies have to be woken
	struct WakeArea {
		Transform3D transform;
		Vector3 half_size;
	};

	void wake_bodies();
	void wake_bodies_in_area(PhysicsDirectSpaceState3D &space_state, const WakeArea &area);
	void set_space(const RID space);
	// Returns false if the body can't just move there, because its shapes changed
	bool update_transform(const Transform3D &transform);
	Transform3D get_shape_transform(const AABB &box) const;
	void resize_shape(const unsigned int shape_index, const AABB &box);
	void resize_all_shapes();
	void flush_shapes();
	void update_bounds();
	void send_transform();
	void finish_jump();

	RID _body;
	// Null while the volume is not in the tree
	RID _space;
	// Where the volume is
	Transform3D _volume_transform;
	// Where the body is. The same without scale.
	Transform3D _transform;
	// Shapes are multiplied by this. X is negative if the volume is mirrored.
	Vector3 _scale = Vector3(1, 1, 1);
	// False if the volume has no thickness, then the body is taken out of its space
	bool _has_volume = true;
	bool _is_skewed = false;

	Chunks _chunks;
	// In the order of the physics server
	StdVector<Shape> _shapes;
	StdVector<Change> _changes;
	// Shapes that are not used by any chunk
	StdVector<unsigned int> _free_shapes;
	// Contains all shapes, relative to the body
	AABB _bounds;

	RID _query_shape;
	StdVector<WakeArea> _wake_areas;
	bool _has_separate_thread = false;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_BODY_H
