#ifndef VOXEL_VOLUME_CONTENTS_H
#define VOXEL_VOLUME_CONTENTS_H

#include "../../storage/voxel_buffer.h"
#include "../../util/math/box3i.h"
#include <cstdint>

namespace zylann::voxel {

// Voxels that have zero in all of these channels are air. Blocky meshers use the first one, cubes meshers the second.
static constexpr uint32_t VOLUME_MATTER_CHANNELS_MASK =
		(1 << VoxelBuffer::CHANNEL_TYPE) | (1 << VoxelBuffer::CHANNEL_COLOR);

struct VolumeContents {
	// Voxels that are not air
	uint64_t voxel_count = 0;
	// Smallest box with all voxels that are not air or have metadata. Its size is zero if there are none.
	Box3i box;
};

// Voxels having this value in this channel don't count
struct VolumeContentsMask {
	unsigned int channel;
	uint64_t value;
};

// Searches all voxels of a buffer. Only looks at the channels in `channels_mask`. `mask` can be null.
VolumeContents get_volume_contents(
		const VoxelBuffer &voxels,
		const uint32_t channels_mask,
		const VolumeContentsMask *mask
);

// Like `Box3i::get_bounding_box`, but empty boxes don't count
Box3i merge_volume_boxes(const Box3i a, const Box3i b);

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_CONTENTS_H
