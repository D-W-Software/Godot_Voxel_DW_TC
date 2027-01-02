#include "voxel_transfer_result.h"
#include "../util/math/conv.h"
#include <utility>

namespace zylann::voxel {

void VoxelTransferResult::set_result(VoxelTransfer &&transfer, Ref<godot::VoxelBuffer> buffer) {
	_transfer = std::move(transfer);
	_buffer = buffer;
}

VoxelTransferResult::Status VoxelTransferResult::get_status() const {
	return static_cast<Status>(_transfer.status);
}

bool VoxelTransferResult::is_ok() const {
	return _transfer.status == VoxelTransfer::STATUS_OK;
}

Ref<godot::VoxelBuffer> VoxelTransferResult::get_buffer() const {
	return _buffer;
}

Vector3i VoxelTransferResult::get_box_position() const {
	return _transfer.box.position;
}

Vector3i VoxelTransferResult::get_box_size() const {
	return _transfer.box.size;
}

int VoxelTransferResult::get_conflict_count() const {
	return static_cast<int>(_transfer.conflicts.size());
}

PackedVector3Array VoxelTransferResult::get_conflict_positions() const {
	PackedVector3Array positions;
	positions.resize(_transfer.conflicts.size());
	Vector3 *dst = positions.ptrw();
	for (size_t i = 0; i < _transfer.conflicts.size(); ++i) {
		dst[i] = to_vec3(_transfer.conflicts[i]);
	}
	return positions;
}

Vector3i VoxelTransferResult::get_conflict_position(const int index) const {
	ERR_FAIL_INDEX_V(index, get_conflict_count(), Vector3i());
	return _transfer.conflicts[index];
}

void VoxelTransferResult::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_status"), &VoxelTransferResult::get_status);
	ClassDB::bind_method(D_METHOD("is_ok"), &VoxelTransferResult::is_ok);
	ClassDB::bind_method(D_METHOD("get_buffer"), &VoxelTransferResult::get_buffer);
	ClassDB::bind_method(D_METHOD("get_box_position"), &VoxelTransferResult::get_box_position);
	ClassDB::bind_method(D_METHOD("get_box_size"), &VoxelTransferResult::get_box_size);
	ClassDB::bind_method(D_METHOD("get_conflict_count"), &VoxelTransferResult::get_conflict_count);
	ClassDB::bind_method(D_METHOD("get_conflict_positions"), &VoxelTransferResult::get_conflict_positions);
	ClassDB::bind_method(D_METHOD("get_conflict_position", "index"), &VoxelTransferResult::get_conflict_position);

	BIND_ENUM_CONSTANT(STATUS_OK);
	BIND_ENUM_CONSTANT(STATUS_SEARCH_NOT_FINISHED);
	BIND_ENUM_CONSTANT(STATUS_VOXELS_CHANGED);
	BIND_ENUM_CONSTANT(STATUS_OVERLAP);
	BIND_ENUM_CONSTANT(STATUS_NOT_LOADED);
	BIND_ENUM_CONSTANT(STATUS_OUT_OF_BOUNDS);
	BIND_ENUM_CONSTANT(STATUS_TOO_LARGE);
	BIND_ENUM_CONSTANT(STATUS_EMPTY);
	BIND_ENUM_CONSTANT(STATUS_CONTAINS_AIR);
	BIND_ENUM_CONSTANT(STATUS_FORMAT_DIFFERS);
}

} // namespace zylann::voxel
