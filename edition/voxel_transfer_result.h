#ifndef VOXEL_TRANSFER_RESULT_H
#define VOXEL_TRANSFER_RESULT_H

#include "../storage/voxel_buffer_gd.h"
#include "../storage/voxel_transfer.h"
#include "../util/godot/classes/ref_counted.h"
#include "../util/godot/core/class_db.h"
#include "../util/godot/core/packed_arrays.h"

namespace zylann::voxel {

// Fork addition: tells scripts what came out of lifting or placing voxels
class VoxelTransferResult : public RefCounted {
	GDCLASS(VoxelTransferResult, RefCounted)
public:
	enum Status { //
		STATUS_OK = VoxelTransfer::STATUS_OK,
		STATUS_SEARCH_NOT_FINISHED = VoxelTransfer::STATUS_SEARCH_NOT_FINISHED,
		STATUS_VOXELS_CHANGED = VoxelTransfer::STATUS_VOXELS_CHANGED,
		STATUS_OVERLAP = VoxelTransfer::STATUS_OVERLAP,
		STATUS_NOT_LOADED = VoxelTransfer::STATUS_NOT_LOADED,
		STATUS_OUT_OF_BOUNDS = VoxelTransfer::STATUS_OUT_OF_BOUNDS,
		STATUS_TOO_LARGE = VoxelTransfer::STATUS_TOO_LARGE,
		STATUS_EMPTY = VoxelTransfer::STATUS_EMPTY,
		STATUS_CONTAINS_AIR = VoxelTransfer::STATUS_CONTAINS_AIR,
		STATUS_FORMAT_DIFFERS = VoxelTransfer::STATUS_FORMAT_DIFFERS
	};

	// Only before scripts can see this object. `buffer` can be null.
	void set_result(VoxelTransfer &&transfer, Ref<godot::VoxelBuffer> buffer);

	Status get_status() const;
	bool is_ok() const;

	// What was lifted. Null if nothing was.
	Ref<godot::VoxelBuffer> get_buffer() const;

	Vector3i get_box_position() const;
	Vector3i get_box_size() const;

	int get_conflict_count() const;
	PackedVector3Array get_conflict_positions() const;
	// Prints an error and returns 0 if the index is out of range
	Vector3i get_conflict_position(int index) const;

private:
	static void _bind_methods();

	VoxelTransfer _transfer;
	Ref<godot::VoxelBuffer> _buffer;
};

} // namespace zylann::voxel

VARIANT_ENUM_CAST(zylann::voxel::VoxelTransferResult::Status)

#endif // VOXEL_TRANSFER_RESULT_H
