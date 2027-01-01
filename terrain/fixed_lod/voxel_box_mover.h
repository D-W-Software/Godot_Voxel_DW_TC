#ifndef VOXEL_BOX_MOVER_H
#define VOXEL_BOX_MOVER_H

#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/ref_counted.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/macros.h"
#include "../../util/math/box3i.h"
#include "../../util/math/funcs.h"
#include "../../util/math/vector3d.h"
#include "voxel_box_move_batch.h"
#include "voxel_box_move_result.h"
#include <cstddef>

ZN_GODOT_FORWARD_DECLARE(class Node);

namespace zylann::voxel {

class VoxelData;
class VoxelMesher;
struct BoxMoverTerrain;

// A terrain or a volume that `VoxelBoxMover::move_box_against` has to consider
struct BoxMoverNode {
	const VoxelData *voxels = nullptr;
	const VoxelMesher *mesher = nullptr;
	Transform3D to_world;
	// Voxels outside of this box are not searched. Only used if `has_used_box` is true.
	Box3i used_box;
	bool has_used_box = false;
};

// Helper to get simple AABB physics
class VoxelBoxMover : public RefCounted {
	GDCLASS(VoxelBoxMover, RefCounted)
public:
	Vector3 get_motion(
			const Vector3 pos_world,
			const Vector3 motion_world,
			const AABB aabb_world,
			const VoxelData &terrain_data,
			const Transform3D &terrain_transform,
			const VoxelMesher &mesher
	);

	// Same as `get_motion`, but also tells what the box touched
	BoxMoveInfo move_box(
			const Vector3 pos_world,
			const Vector3 motion_world,
			const AABB aabb_world,
			const VoxelData &terrain_data,
			const Transform3D &terrain_transform,
			const VoxelMesher &mesher
	);

	// Moves a box against any number of nodes at once, with their exact collision boxes at any angle. The scale of
	// each node must be the same on all axes.
	BoxMoveInfo move_box_against(
			const Vector3 pos_world,
			const Vector3 motion_world,
			const AABB aabb_world,
			Span<const BoxMoverNode> nodes
	);

	// Same as `move_box` for each box, in one call. `boxes` holds the position and the size of each box in turn, or
	// only once if all boxes are the same. If the sizes of the arrays don't match, prints an error and clears the
	// batch.
	void move_boxes(
			// Not references, because the arrays could be those of the batch
			const PackedVector3Array positions_world,
			const PackedVector3Array motions_world,
			const PackedVector3Array boxes_world,
			const VoxelData &terrain_data,
			const Transform3D &terrain_transform,
			const VoxelMesher &mesher,
			VoxelBoxMoveBatch &batch
	);

	bool intersects(
			const AABB aabb_world,
			const VoxelData &terrain_data,
			const Transform3D &terrain_transform,
			const VoxelMesher &mesher
	) const;

	void set_collision_mask(uint32_t mask);
	inline uint32_t get_collision_mask() const {
		return _collision_mask;
	}

	void set_step_climbing_enabled(bool enable);
	bool is_step_climbing_enabled() const;

	void set_falling_step_climbing_enabled(bool enable);
	bool is_falling_step_climbing_enabled() const;

	void set_max_step_height(float height);
	float get_max_step_height() const;

	bool has_stepped_up() const;

	// In radians. Only used by `move_box_against`.
	void set_max_ground_angle(float angle);
	float get_max_ground_angle() const;

#ifdef VOXEL_TESTS
	// If true, `move_box_against` also uses the exact method where `move_box` gives the same results
	void testing_set_always_exact(const bool enabled) {
		_testing_always_exact = enabled;
	}

	// Corners of the way the box took in the last `move_box_against`, relative to the start. Empty if the exact method
	// was not used.
	const StdVector<Vector3d> &testing_get_path() const {
		return _testing_path;
	}

	// Gets how many elements fit in the buffers the current thread reuses for each call
	static size_t testing_get_buffers_capacity();
#endif

private:
	// If `with_details` is false, only `motion` and `stepped_up` are calculated
	BoxMoveInfo calculate_move(
			const Vector3 pos_world,
			const Vector3 motion_world,
			const AABB aabb_world,
			const BoxMoverTerrain &terrain,
			const bool with_details
	) const;

#if defined(ZN_GODOT)
	Vector3 _b_get_motion(Vector3 p_pos, Vector3 p_motion, AABB p_aabb, Node *p_terrain_node);
	Vector3 _b_move_box(
			Vector3 p_pos,
			Vector3 p_motion,
			AABB p_aabb,
			Node *p_terrain_node,
			Ref<VoxelBoxMoveResult> p_result
	);
#elif defined(ZN_GODOT_EXTENSION)
	// TODO GDX: it seems binding a method taking a `Node*` fails to compile. It is supposed to be working.
	Vector3 _b_get_motion(Vector3 p_pos, Vector3 p_motion, AABB p_aabb, Object *p_terrain_node);
	Vector3 _b_move_box(
			Vector3 p_pos,
			Vector3 p_motion,
			AABB p_aabb,
			Object *p_terrain_node,
			Ref<VoxelBoxMoveResult> p_result
	);
#endif

	Vector3 _b_move_box_against(
			Vector3 p_pos,
			Vector3 p_motion,
			AABB p_aabb,
			Array p_nodes,
			Ref<VoxelBoxMoveResult> p_result
	);

	void _b_move_boxes(
			PackedVector3Array p_positions,
			PackedVector3Array p_motions,
			PackedVector3Array p_boxes,
			Object *p_terrain_node,
			Ref<VoxelBoxMoveBatch> p_batch
	);

	bool _b_intersects(AABB p_aabb, Object *p_terrain_node) const;

	static void _bind_methods();

	// Config
	uint32_t _collision_mask = 0xffffffff; // Everything
	bool _step_climbing_enabled = false;
	bool _falling_step_climbing_enabled = false;
	real_t _max_step_height = 0.5;
	real_t _max_ground_angle = math::PI<real_t> * 0.25;
#ifdef VOXEL_TESTS
	bool _testing_always_exact = false;
	StdVector<Vector3d> _testing_path;
#endif

	// States
	bool _has_stepped_up = false;
};

} // namespace zylann::voxel

#endif // VOXEL_BOX_MOVER_H
