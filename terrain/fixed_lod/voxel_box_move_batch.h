#ifndef VOXEL_BOX_MOVE_BATCH_H
#define VOXEL_BOX_MOVE_BATCH_H

#include "../../util/godot/classes/ref_counted.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "voxel_box_move_result.h"

namespace zylann::voxel {

// Reports to scripts what happened to many boxes moved by one call of `VoxelBoxMover`. It can be used again for each
// call, so moves don't have to allocate memory.
class VoxelBoxMoveBatch : public RefCounted {
	GDCLASS(VoxelBoxMoveBatch, RefCounted)
public:
	// Can be combined. The first ones have the values of `VoxelBoxMoveResult::Side`.
	enum Flags { //
		FLAG_BLOCKED_NEGATIVE_X = VoxelBoxMoveResult::SIDE_NEGATIVE_X,
		FLAG_BLOCKED_POSITIVE_X = VoxelBoxMoveResult::SIDE_POSITIVE_X,
		FLAG_BLOCKED_NEGATIVE_Y = VoxelBoxMoveResult::SIDE_NEGATIVE_Y,
		FLAG_BLOCKED_POSITIVE_Y = VoxelBoxMoveResult::SIDE_POSITIVE_Y,
		FLAG_BLOCKED_NEGATIVE_Z = VoxelBoxMoveResult::SIDE_NEGATIVE_Z,
		FLAG_BLOCKED_POSITIVE_Z = VoxelBoxMoveResult::SIDE_POSITIVE_Z,
		FLAG_ON_GROUND = 64,
		FLAG_ON_CEILING = 128,
		FLAG_CLIMBED = 256,
		FLAG_AREA_LOADED = 512
	};

	// Results of each box, in the order of the boxes
	struct Arrays {
		PackedVector3Array motions;
		// Combinations of `Flags`
		PackedInt32Array flags;
		PackedFloat32Array climbed_heights;
		// X, Y and Z of each voxel, because there is no packed array of `Vector3i`
		PackedInt32Array ground_voxels;
		PackedVector3Array ground_positions;

		// Does nothing if there are already as many boxes
		void resize(const int64_t box_count);
	};

	Arrays arrays;

	void clear();

private:
	PackedVector3Array _b_get_motions() const;
	PackedInt32Array _b_get_flags() const;
	PackedFloat32Array _b_get_climbed_heights() const;
	PackedInt32Array _b_get_ground_voxels() const;
	PackedVector3Array _b_get_ground_positions() const;

	static void _bind_methods();
};

} // namespace zylann::voxel

VARIANT_BITFIELD_CAST(zylann::voxel::VoxelBoxMoveBatch::Flags)

#endif // VOXEL_BOX_MOVE_BATCH_H
