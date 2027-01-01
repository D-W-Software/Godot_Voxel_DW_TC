#include "volume_contents.h"
#include "../../util/containers/small_vector.h"
#include "../../util/containers/span.h"

namespace zylann::voxel {

namespace {

// `bool is_matter(size_t index, Vector3i pos)`
template <typename F>
void count_voxels(const Vector3i size, VolumeContents &contents, F is_matter) {
	size_t i = 0;
	Vector3i pos;
	for (pos.z = 0; pos.z < size.z; ++pos.z) {
		for (pos.x = 0; pos.x < size.x; ++pos.x) {
			int first_y = -1;
			int last_y = -1;
			for (pos.y = 0; pos.y < size.y; ++pos.y) {
				if (is_matter(i, pos)) {
					++contents.voxel_count;
					last_y = pos.y;
					if (first_y == -1) {
						first_y = pos.y;
					}
				}
				++i;
			}
			if (first_y != -1) {
				const Box3i column(Vector3i(pos.x, first_y, pos.z), Vector3i(1, last_y - first_y + 1, 1));
				contents.box = merge_volume_boxes(contents.box, column);
			}
		}
	}
}

template <typename T>
void count_voxels_in_channel(const VoxelBuffer &voxels, const unsigned int channel, VolumeContents &contents) {
	Span<const T> values;
	ZN_ASSERT_RETURN(voxels.get_channel_data_read_only(channel, values));
	count_voxels(voxels.get_size(), contents, [&values](const size_t i, const Vector3i) { return values[i] != 0; });
}

} // namespace

VolumeContents get_volume_contents(
		const VoxelBuffer &voxels,
		const uint32_t channels_mask,
		const VolumeContentsMask *mask
) {
	VolumeContents contents;
	const Vector3i size = voxels.get_size();

	// Most blocks have one channel with matter, and it is often uniform
	SmallVector<uint8_t, VoxelBuffer::MAX_CHANNELS> channels;
	bool full = false;
	for (const uint8_t channel : VoxelBuffer::mask_to_channels_list(channels_mask & VOLUME_MATTER_CHANNELS_MASK)) {
		if (voxels.get_channel_compression(channel) != VoxelBuffer::COMPRESSION_UNIFORM) {
			channels.push_back(channel);
		} else if (voxels.get_voxel(Vector3i(), channel) != 0) {
			full = true;
		}
	}

	if (full && mask == nullptr) {
		contents.voxel_count = Vector3iUtil::get_volume_u64(size);
		contents.box = Box3i(Vector3i(), size);
		return contents;
	}

	const VoxelBuffer::Depth depth =
			channels.size() == 1 ? voxels.get_channel_depth(channels[0]) : VoxelBuffer::DEPTH_COUNT;
	if (mask == nullptr && depth == VoxelBuffer::DEPTH_16_BIT) {
		count_voxels_in_channel<uint16_t>(voxels, channels[0], contents);
	} else if (mask == nullptr && depth == VoxelBuffer::DEPTH_8_BIT) {
		count_voxels_in_channel<uint8_t>(voxels, channels[0], contents);
	} else if (full || channels.size() > 0) {
		count_voxels(size, contents, [&voxels, &channels, full, mask](const size_t, const Vector3i pos) {
			if (mask != nullptr && voxels.get_voxel(pos, mask->channel) == mask->value) {
				return false;
			}
			if (full) {
				return true;
			}
			for (const uint8_t channel : channels) {
				if (voxels.get_voxel(pos, channel) != 0) {
					return true;
				}
			}
			return false;
		});
	}

	voxels.for_each_voxel_metadata_in_area(
			Box3i(Vector3i(), size),
			[&voxels, &contents, mask](const Vector3i pos, const VoxelMetadata &) {
				if (mask == nullptr || voxels.get_voxel(pos, mask->channel) != mask->value) {
					contents.box = merge_volume_boxes(contents.box, Box3i(pos, Vector3i(1, 1, 1)));
				}
			}
	);
	return contents;
}

Box3i merge_volume_boxes(const Box3i a, const Box3i b) {
	if (a.is_empty()) {
		return b;
	}
	if (b.is_empty()) {
		return a;
	}
	return Box3i::get_bounding_box(a, b);
}

} // namespace zylann::voxel
