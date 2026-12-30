#include "voxel_box_move_batch.h"

#ifdef ZN_GODOT
#include "../../util/godot/core/class_db.h"
#endif

namespace zylann::voxel {

void VoxelBoxMoveBatch::Arrays::resize(const int64_t box_count) {
	motions.resize(box_count);
	flags.resize(box_count);
	climbed_heights.resize(box_count);
	ground_voxels.resize(box_count * 3);
	ground_positions.resize(box_count);
}

void VoxelBoxMoveBatch::clear() {
	arrays = Arrays();
}

PackedVector3Array VoxelBoxMoveBatch::_b_get_motions() const {
	return arrays.motions;
}

PackedInt32Array VoxelBoxMoveBatch::_b_get_flags() const {
	return arrays.flags;
}

PackedFloat32Array VoxelBoxMoveBatch::_b_get_climbed_heights() const {
	return arrays.climbed_heights;
}

PackedInt32Array VoxelBoxMoveBatch::_b_get_ground_voxels() const {
	return arrays.ground_voxels;
}

PackedVector3Array VoxelBoxMoveBatch::_b_get_ground_positions() const {
	return arrays.ground_positions;
}

void VoxelBoxMoveBatch::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_motions"), &VoxelBoxMoveBatch::_b_get_motions);
	ClassDB::bind_method(D_METHOD("get_flags"), &VoxelBoxMoveBatch::_b_get_flags);
	ClassDB::bind_method(D_METHOD("get_climbed_heights"), &VoxelBoxMoveBatch::_b_get_climbed_heights);
	ClassDB::bind_method(D_METHOD("get_ground_voxels"), &VoxelBoxMoveBatch::_b_get_ground_voxels);
	ClassDB::bind_method(D_METHOD("get_ground_positions"), &VoxelBoxMoveBatch::_b_get_ground_positions);

	BIND_BITFIELD_FLAG(FLAG_BLOCKED_NEGATIVE_X);
	BIND_BITFIELD_FLAG(FLAG_BLOCKED_POSITIVE_X);
	BIND_BITFIELD_FLAG(FLAG_BLOCKED_NEGATIVE_Y);
	BIND_BITFIELD_FLAG(FLAG_BLOCKED_POSITIVE_Y);
	BIND_BITFIELD_FLAG(FLAG_BLOCKED_NEGATIVE_Z);
	BIND_BITFIELD_FLAG(FLAG_BLOCKED_POSITIVE_Z);
	BIND_BITFIELD_FLAG(FLAG_ON_GROUND);
	BIND_BITFIELD_FLAG(FLAG_ON_CEILING);
	BIND_BITFIELD_FLAG(FLAG_CLIMBED);
	BIND_BITFIELD_FLAG(FLAG_AREA_LOADED);
}

} // namespace zylann::voxel
