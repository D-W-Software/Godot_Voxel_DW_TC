#ifndef VOXEL_CONNECTION_RESULT_H
#define VOXEL_CONNECTION_RESULT_H

#include "../storage/connected_voxels.h"
#include "../util/godot/classes/ref_counted.h"
#include "../util/godot/core/class_db.h"
#include "../util/godot/core/packed_arrays.h"

namespace zylann::voxel {

// Fork addition: gives the result of `VoxelToolTerrain::find_connected_voxels` to scripts
class VoxelConnectionResult : public RefCounted {
	GDCLASS(VoxelConnectionResult, RefCounted)
public:
	enum Status { //
		STATUS_FINISHED = ConnectedVoxels::STATUS_FINISHED,
		STATUS_LIMIT_VOXEL_COUNT = ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT,
		STATUS_LIMIT_SIZE = ConnectedVoxels::STATUS_LIMIT_SIZE,
		STATUS_NOT_LOADED = ConnectedVoxels::STATUS_NOT_LOADED,
		STATUS_START_DOES_NOT_BELONG = ConnectedVoxels::STATUS_START_DOES_NOT_BELONG,
		STATUS_CALLBACK_FAILED = ConnectedVoxels::STATUS_CALLBACK_FAILED
	};

	// Only before scripts can see this object
	void set_voxels(ConnectedVoxels &&voxels);

	inline const ConnectedVoxels &get_voxels() const {
		return _voxels;
	}

	Status get_status() const;
	bool is_finished() const;
	int get_channel() const;

	int get_voxel_count() const;
	PackedVector3Array get_positions() const;
	PackedInt32Array get_distances() const;
	PackedInt32Array get_ids() const;

	// These print an error and return 0 if the index is out of range
	Vector3i get_position(int index) const;
	int get_distance(int index) const;
	int get_id(int index) const;

	Vector3i get_box_position() const;
	Vector3i get_box_size() const;

private:
	static void _bind_methods();

	ConnectedVoxels _voxels;
};

} // namespace zylann::voxel

VARIANT_ENUM_CAST(zylann::voxel::VoxelConnectionResult::Status)

#endif // VOXEL_CONNECTION_RESULT_H
