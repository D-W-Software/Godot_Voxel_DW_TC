#include "voxel_box_move_result.h"

#ifdef ZN_GODOT
#include "../../util/godot/core/class_db.h"
#endif

namespace zylann::voxel {

Vector3 VoxelBoxMoveResult::_b_get_motion() const {
	return info.motion;
}

bool VoxelBoxMoveResult::_b_is_on_ground() const {
	return info.on_ground;
}

BitField<VoxelBoxMoveResult::Side> VoxelBoxMoveResult::_b_get_blocked_sides() const {
	return static_cast<Side>(info.blocked_sides);
}

bool VoxelBoxMoveResult::_b_is_on_ceiling() const {
	return (info.blocked_sides & SIDE_POSITIVE_Y) != 0;
}

real_t VoxelBoxMoveResult::_b_get_climbed_height() const {
	return info.climbed_height;
}

Vector3i VoxelBoxMoveResult::_b_get_ground_voxel() const {
	return info.ground_voxel;
}

Vector3 VoxelBoxMoveResult::_b_get_ground_position() const {
	return info.ground_position;
}

bool VoxelBoxMoveResult::_b_is_area_loaded() const {
	return info.area_loaded;
}

bool VoxelBoxMoveResult::_b_is_stuck() const {
	return info.stuck;
}

Object *VoxelBoxMoveResult::_b_get_ground_node() const {
	// Null if it was freed since then
	return ground_node_id.is_valid() ? ObjectDB::get_instance(ground_node_id) : nullptr;
}

Vector3 VoxelBoxMoveResult::_b_get_ground_normal() const {
	return info.ground_normal;
}

void VoxelBoxMoveResult::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_motion"), &VoxelBoxMoveResult::_b_get_motion);
	ClassDB::bind_method(D_METHOD("is_on_ground"), &VoxelBoxMoveResult::_b_is_on_ground);
	ClassDB::bind_method(D_METHOD("get_blocked_sides"), &VoxelBoxMoveResult::_b_get_blocked_sides);
	ClassDB::bind_method(D_METHOD("is_on_ceiling"), &VoxelBoxMoveResult::_b_is_on_ceiling);
	ClassDB::bind_method(D_METHOD("get_climbed_height"), &VoxelBoxMoveResult::_b_get_climbed_height);
	ClassDB::bind_method(D_METHOD("get_ground_voxel"), &VoxelBoxMoveResult::_b_get_ground_voxel);
	ClassDB::bind_method(D_METHOD("get_ground_position"), &VoxelBoxMoveResult::_b_get_ground_position);
	ClassDB::bind_method(D_METHOD("is_area_loaded"), &VoxelBoxMoveResult::_b_is_area_loaded);
	ClassDB::bind_method(D_METHOD("is_stuck"), &VoxelBoxMoveResult::_b_is_stuck);
	ClassDB::bind_method(D_METHOD("get_ground_node"), &VoxelBoxMoveResult::_b_get_ground_node);
	ClassDB::bind_method(D_METHOD("get_ground_normal"), &VoxelBoxMoveResult::_b_get_ground_normal);

	BIND_BITFIELD_FLAG(SIDE_NEGATIVE_X);
	BIND_BITFIELD_FLAG(SIDE_POSITIVE_X);
	BIND_BITFIELD_FLAG(SIDE_NEGATIVE_Y);
	BIND_BITFIELD_FLAG(SIDE_POSITIVE_Y);
	BIND_BITFIELD_FLAG(SIDE_NEGATIVE_Z);
	BIND_BITFIELD_FLAG(SIDE_POSITIVE_Z);
}

} // namespace zylann::voxel
