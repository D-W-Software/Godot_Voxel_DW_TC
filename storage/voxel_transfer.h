#ifndef VOXEL_TRANSFER_H
#define VOXEL_TRANSFER_H

#include "../util/containers/std_vector.h"
#include "../util/math/box3i.h"
#include "../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

// Fork addition: moves groups of voxels of any shape between `VoxelData` and buffers, without losing any. Only depends
// on `VoxelData`, not on terrain nodes.
//
// Everything is done, or nothing is changed. To make sure of that, the box of blocks around the voxels is locked once
// for writing. All checks are made under that lock, and then the changes, so no other thread can change or read voxels
// in between. What can be prepared is done before, so the lock is only held while blocks are compared and written.
//
// Air is the value 0.

class VoxelBuffer;
class VoxelData;
class VoxelIdSet;
struct ConnectedVoxels;

struct VoxelTransfer {
	// Largest number of voxels in the box around what is moved, because buffers have memory for all of them
	static constexpr int64_t MAX_BOX_VOLUME = 64 * 1024 * 1024;

	enum Status : uint8_t {
		// Everything was done. With all others, nothing was changed.
		STATUS_OK,
		// The search for the voxels was stopped, so there may be more
		STATUS_SEARCH_NOT_FINISHED,
		// Some voxels are no longer what the search has found
		STATUS_VOXELS_CHANGED,
		// Some voxels would replace others
		STATUS_OVERLAP,
		// Some voxels are in blocks that are not loaded
		STATUS_NOT_LOADED,
		// Some voxels are outside of the bounds
		STATUS_OUT_OF_BOUNDS,
		// The box around the voxels is too large for a buffer
		STATUS_TOO_LARGE,
		// There is only air to place
		STATUS_EMPTY,
		// Air was found, which could not be told from the empty space around the voxels
		STATUS_CONTAINS_AIR,
		// A channel has another depth, so values could get lost
		STATUS_FORMAT_DIFFERS
	};

	Status status = STATUS_EMPTY;
	// Around the voxels that were moved, or would have been. Empty if that is not known.
	Box3i box;
	// Voxels that have changed or would be replaced, depending on the status
	StdVector<Vector3i> conflicts;
	// Blocks in which voxels were changed, once each. Only if something was changed. Shapes can have large boxes in which
	// most blocks remain the same.
	StdVector<Vector3i> changed_blocks;
	// Blocks that have changed voxels in them or right beside them, also diagonally, once each. Their meshes can look
	// different. They can be outside of the bounds.
	StdVector<Vector3i> blocks_to_mesh;
};

// Moves voxels that were found into `dst`, which gets the size of the box around them and the format of `data`.
// Each voxel is compared with what the search has found. The values of all channels in `channels_mask` and the metadata
// are moved. What remains is `replacement` in the channel of the search, and default values in the others.
// `dst` has air where no voxel was found. It is only changed if the status is `STATUS_OK`.
// The caller must do what follows edits, with the box and the blocks of the result: none is marked as modified.
void lift_voxels(
		VoxelData &data,
		const ConnectedVoxels &voxels,
		const unsigned int channels_mask,
		const uint64_t replacement,
		VoxelBuffer &dst,
		VoxelTransfer &result
);

// Writes all voxels of `src` that are not air in `channel`, with their metadata. `origin` is where the lowest corner of
// `src` goes. They only replace air, and values in `replaceable_ids`. What is replaced loses its metadata.
// Channels that are not in `channels_mask` remain as they are.
// If `check_only` is true, nothing is changed, and the status tells if it would work.
// The caller must do what follows edits, with the box and the blocks of the result: none is marked as modified.
void place_voxels(
		VoxelData &data,
		const Vector3i origin,
		const VoxelBuffer &src,
		const unsigned int channel,
		const unsigned int channels_mask,
		const VoxelIdSet &replaceable_ids,
		const bool check_only,
		VoxelTransfer &result
);

} // namespace zylann::voxel

#endif // VOXEL_TRANSFER_H
