#include "voxel_connection_result.h"
#include "../util/math/conv.h"
#include <utility>

namespace zylann::voxel {

void VoxelConnectionResult::set_voxels(ConnectedVoxels &&voxels) {
	_voxels = std::move(voxels);
}

VoxelConnectionResult::Status VoxelConnectionResult::get_status() const {
	return static_cast<Status>(_voxels.status);
}

bool VoxelConnectionResult::is_finished() const {
	return _voxels.status == ConnectedVoxels::STATUS_FINISHED;
}

int VoxelConnectionResult::get_channel() const {
	return _voxels.channel;
}

int VoxelConnectionResult::get_voxel_count() const {
	return static_cast<int>(_voxels.positions.size());
}

PackedVector3Array VoxelConnectionResult::get_positions() const {
	PackedVector3Array positions;
	positions.resize(_voxels.positions.size());
	Vector3 *dst = positions.ptrw();
	for (size_t i = 0; i < _voxels.positions.size(); ++i) {
		dst[i] = to_vec3(_voxels.positions[i]);
	}
	return positions;
}

PackedInt32Array VoxelConnectionResult::get_distances() const {
	PackedInt32Array distances;
	zylann::godot::copy_to(distances, to_span(_voxels.distances));
	return distances;
}

PackedInt32Array VoxelConnectionResult::get_ids() const {
	PackedInt32Array ids;
	ids.resize(_voxels.ids.size());
	int32_t *dst = ids.ptrw();
	for (size_t i = 0; i < _voxels.ids.size(); ++i) {
		dst[i] = _voxels.ids[i];
	}
	return ids;
}

Vector3i VoxelConnectionResult::get_position(const int index) const {
	ERR_FAIL_INDEX_V(index, get_voxel_count(), Vector3i());
	return _voxels.positions[index];
}

int VoxelConnectionResult::get_distance(const int index) const {
	ERR_FAIL_INDEX_V(index, get_voxel_count(), 0);
	return _voxels.distances[index];
}

int VoxelConnectionResult::get_id(const int index) const {
	ERR_FAIL_INDEX_V(index, get_voxel_count(), 0);
	return _voxels.ids[index];
}

Vector3i VoxelConnectionResult::get_box_position() const {
	return _voxels.box.position;
}

Vector3i VoxelConnectionResult::get_box_size() const {
	return _voxels.box.size;
}

void VoxelConnectionResult::_bind_methods() {
	using Self = VoxelConnectionResult;

	ClassDB::bind_method(D_METHOD("get_status"), &Self::get_status);
	ClassDB::bind_method(D_METHOD("is_finished"), &Self::is_finished);
	ClassDB::bind_method(D_METHOD("get_channel"), &Self::get_channel);
	ClassDB::bind_method(D_METHOD("get_voxel_count"), &Self::get_voxel_count);
	ClassDB::bind_method(D_METHOD("get_positions"), &Self::get_positions);
	ClassDB::bind_method(D_METHOD("get_distances"), &Self::get_distances);
	ClassDB::bind_method(D_METHOD("get_ids"), &Self::get_ids);
	ClassDB::bind_method(D_METHOD("get_position", "index"), &Self::get_position);
	ClassDB::bind_method(D_METHOD("get_distance", "index"), &Self::get_distance);
	ClassDB::bind_method(D_METHOD("get_id", "index"), &Self::get_id);
	ClassDB::bind_method(D_METHOD("get_box_position"), &Self::get_box_position);
	ClassDB::bind_method(D_METHOD("get_box_size"), &Self::get_box_size);

	BIND_ENUM_CONSTANT(STATUS_FINISHED);
	BIND_ENUM_CONSTANT(STATUS_LIMIT_VOXEL_COUNT);
	BIND_ENUM_CONSTANT(STATUS_LIMIT_SIZE);
	BIND_ENUM_CONSTANT(STATUS_NOT_LOADED);
	BIND_ENUM_CONSTANT(STATUS_START_DOES_NOT_BELONG);
	BIND_ENUM_CONSTANT(STATUS_CALLBACK_FAILED);
}

} // namespace zylann::voxel
