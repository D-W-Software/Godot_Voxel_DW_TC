#include "voxel_transfer.h"
#include "../constants/voxel_constants.h"
#include "../util/containers/fixed_array.h"
#include "../util/errors.h"
#include "../util/math/funcs.h"
#include "../util/profiling.h"
#include "connected_voxels.h"
#include "voxel_area_reader.h"
#include "voxel_buffer.h"
#include "voxel_data.h"
#include <limits>
#include <utility>

namespace zylann::voxel {

namespace {

constexpr int BLOCK_SIZE_PO2 = constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr int BLOCK_SIZE = 1 << BLOCK_SIZE_PO2;
constexpr unsigned int BLOCK_VOLUME = BLOCK_SIZE * BLOCK_SIZE * BLOCK_SIZE;
constexpr uint64_t AIR = 0;

using MetadataPair = FlatMapMoveOnly<Vector3i, VoxelMetadata>::Pair;

// Where a voxel is in its block and in the buffer, as ZXY indices
struct MovedVoxel {
	uint32_t block_index;
	uint32_t buffer_index;
};

// Voxels that are in the same block
struct BlockPart {
	Vector3i block_position;
	// In the list of all voxels
	uint32_t begin = 0;
	uint32_t count = 0;
	// Only valid while the block is locked
	std::shared_ptr<VoxelBuffer> voxels;
};

// What is moved, sorted by block
struct Parts {
	StdVector<BlockPart> blocks;
	StdVector<MovedVoxel> voxels;

	Span<const MovedVoxel> get_voxels(const BlockPart &block) const {
		return to_span(voxels).sub(block.begin, block.count);
	}
};

Vector3i get_position_in_block(const uint32_t index) {
	return Vector3i(
			(index >> BLOCK_SIZE_PO2) & (BLOCK_SIZE - 1),
			index & (BLOCK_SIZE - 1),
			(index >> (2 * BLOCK_SIZE_PO2)) & (BLOCK_SIZE - 1)
	);
}

uint32_t get_index_in_block(const Vector3i position) {
	return Vector3iUtil::get_zxy_index(position & (BLOCK_SIZE - 1), Vector3iUtil::create(BLOCK_SIZE));
}

// Calls `f` with a value of the type that has the given depth
template <typename F>
void dispatch_depth(const VoxelBuffer::Depth depth, F f) {
	switch (depth) {
		case VoxelBuffer::DEPTH_8_BIT:
			f(uint8_t());
			break;
		case VoxelBuffer::DEPTH_16_BIT:
			f(uint16_t());
			break;
		case VoxelBuffer::DEPTH_32_BIT:
			f(uint32_t());
			break;
		case VoxelBuffer::DEPTH_64_BIT:
			f(uint64_t());
			break;
		default:
			ZN_CRASH_MSG("Unknown voxel depth");
			break;
	}
}

// Calls `f(moved_voxel, value)` with the value of each voxel in a block
template <typename F>
void for_each_value(const VoxelBuffer &block, const unsigned int channel, Span<const MovedVoxel> voxels, F f) {
	Span<const uint8_t> bytes;
	if (!block.get_channel_as_bytes_read_only(channel, bytes)) {
		const uint64_t value = block.get_voxel(Vector3i(), channel);
		for (const MovedVoxel &voxel : voxels) {
			f(voxel, value);
		}
		return;
	}
	dispatch_depth(block.get_channel_depth(channel), [&bytes, &voxels, &f](const auto type) {
		using T = std::remove_const_t<decltype(type)>;
		const Span<const T> values = bytes.reinterpret_cast_to<const T>();
		for (const MovedVoxel &voxel : voxels) {
			f(voxel, static_cast<uint64_t>(values[voxel.block_index]));
		}
	});
}

// Value of all voxels in a channel that has no memory for each of them
bool get_uniform_value(const VoxelBuffer &buffer, const unsigned int channel, uint64_t &out_value) {
	if (buffer.get_channel_compression(channel) != VoxelBuffer::COMPRESSION_UNIFORM) {
		return false;
	}
	out_value = buffer.get_voxel(Vector3i(), channel);
	return true;
}

void set_values(
		VoxelBuffer &dst,
		const unsigned int channel,
		Span<const MovedVoxel> voxels,
		uint32_t MovedVoxel::*dst_index,
		const uint64_t value
) {
	uint64_t uniform_value;
	if (get_uniform_value(dst, channel, uniform_value) && uniform_value == value) {
		return;
	}
	dst.decompress_channel(channel);
	Span<uint8_t> bytes;
	ZN_ASSERT_RETURN(dst.get_channel_as_bytes(channel, bytes));
	dispatch_depth(dst.get_channel_depth(channel), [&](const auto type) {
		using T = std::remove_const_t<decltype(type)>;
		Span<T> values = bytes.reinterpret_cast_to<T>();
		for (const MovedVoxel &voxel : voxels) {
			values[voxel.*dst_index] = static_cast<T>(value);
		}
	});
}

// Both must have the same depth
void copy_values(
		const VoxelBuffer &src,
		VoxelBuffer &dst,
		const unsigned int channel,
		Span<const MovedVoxel> voxels,
		uint32_t MovedVoxel::*src_index,
		uint32_t MovedVoxel::*dst_index
) {
	uint64_t uniform_value;
	if (get_uniform_value(src, channel, uniform_value)) {
		set_values(dst, channel, voxels, dst_index, uniform_value);
		return;
	}
	ZN_ASSERT_RETURN(src.get_channel_depth(channel) == dst.get_channel_depth(channel));
	dst.decompress_channel(channel);
	Span<const uint8_t> src_bytes;
	Span<uint8_t> dst_bytes;
	ZN_ASSERT_RETURN(src.get_channel_as_bytes_read_only(channel, src_bytes));
	ZN_ASSERT_RETURN(dst.get_channel_as_bytes(channel, dst_bytes));
	dispatch_depth(src.get_channel_depth(channel), [&](const auto type) {
		using T = std::remove_const_t<decltype(type)>;
		const Span<const T> src_values = src_bytes.reinterpret_cast_to<const T>();
		Span<T> dst_values = dst_bytes.reinterpret_cast_to<T>();
		for (const MovedVoxel &voxel : voxels) {
			dst_values[voxel.*dst_index] = src_values[voxel.*src_index];
		}
	});
}

uint64_t get_default_value(const unsigned int channel, const VoxelBuffer::Depth depth) {
	return VoxelBuffer::get_default_raw_value(static_cast<VoxelBuffer::ChannelId>(channel), depth);
}

bool is_default(const VoxelBuffer &buffer, const unsigned int channel) {
	return buffer.is_uniform(channel) &&
			buffer.get_voxel(Vector3i(), channel) == get_default_value(channel, buffer.get_channel_depth(channel));
}

// Values can be moved between channels of the same depth. Default values exist with each depth.
bool can_move_channel(const VoxelBuffer &src, const unsigned int channel, const VoxelBuffer::Depth dst_depth) {
	return src.get_channel_depth(channel) == dst_depth || is_default(src, channel);
}

bool is_box_too_large(const Vector3i size) {
	static constexpr int MAX_SIZE = VoxelBuffer::MAX_SIZE;
	return size.x > MAX_SIZE || size.y > MAX_SIZE || size.z > MAX_SIZE ||
			Vector3iUtil::get_volume_u64(size) > static_cast<uint64_t>(VoxelTransfer::MAX_BOX_VOLUME);
}

bool has_air(Span<const uint16_t> ids) {
	for (const uint16_t id : ids) {
		if (id == AIR) {
			return true;
		}
	}
	return false;
}

// Sorts voxels by block
void get_parts(Span<const Vector3i> positions, const Box3i &box, Parts &parts) {
	const Box3i blocks_box = box.downscaled(BLOCK_SIZE);
	// First the number of voxels in each block, then where the next one goes
	StdVector<uint32_t> cells;
	cells.resize(Vector3iUtil::get_volume_u64(blocks_box.size), 0);

	const auto get_cell = [&blocks_box](const Vector3i position) {
		return Vector3iUtil::get_zxy_index((position >> BLOCK_SIZE_PO2) - blocks_box.position, blocks_box.size);
	};
	for (const Vector3i &position : positions) {
		++cells[get_cell(position)];
	}

	uint32_t next_begin = 0;
	unsigned int cell_index = 0;
	blocks_box.for_each_cell_zxy([&](const Vector3i block_position) {
		uint32_t &cell = cells[cell_index];
		++cell_index;
		if (cell == 0) {
			return;
		}
		BlockPart block;
		block.block_position = block_position;
		block.begin = next_begin;
		block.count = cell;
		cell = next_begin;
		next_begin += block.count;
		parts.blocks.push_back(std::move(block));
	});

	parts.voxels.resize(positions.size());
	for (const Vector3i &position : positions) {
		MovedVoxel &voxel = parts.voxels[cells[get_cell(position)]++];
		voxel.block_index = get_index_in_block(position);
		voxel.buffer_index = Vector3iUtil::get_zxy_index(position - box.position, box.size);
	}
}

// One bit for each voxel of a block
class VoxelMask {
public:
	VoxelMask(Span<const MovedVoxel> voxels) {
		fill(_bits, uint64_t(0));
		for (const MovedVoxel &voxel : voxels) {
			_bits[voxel.block_index >> 6] |= uint64_t(1) << (voxel.block_index & 63);
		}
	}

	bool contains(const Vector3i position) const {
		const uint32_t i = get_index_in_block(position);
		return ((_bits[i >> 6] >> (i & 63)) & 1) != 0;
	}

private:
	FixedArray<uint64_t, BLOCK_VOLUME / 64> _bits;
};

void erase_metadata(VoxelBuffer &block, Span<const MovedVoxel> voxels) {
	if (block.get_voxel_metadata().size() == 0) {
		return;
	}
	const VoxelMask mask(voxels);
	block.erase_voxel_metadata_if([&mask](const MetadataPair &pair) { return mask.contains(pair.key); });
}

// Metadata is moved and not copied, because copies of some kinds can share what they refer to
void move_metadata(
		VoxelBuffer &block,
		Span<const MovedVoxel> voxels,
		const Vector3i block_to_buffer,
		StdVector<MetadataPair> &dst
) {
	if (block.get_voxel_metadata().size() == 0) {
		return;
	}
	for (const MovedVoxel &voxel : voxels) {
		const Vector3i position = get_position_in_block(voxel.block_index);
		VoxelMetadata *metadata = block.get_voxel_metadata(position);
		if (metadata != nullptr) {
			dst.push_back(MetadataPair(position + block_to_buffer, std::move(*metadata)));
		}
	}
	erase_metadata(block, voxels);
}

} // namespace

void lift_voxels(
		VoxelData &data,
		const ConnectedVoxels &voxels,
		const unsigned int channels_mask,
		const uint64_t replacement,
		VoxelBuffer &dst,
		VoxelTransfer &result
) {
	ZN_PROFILE_SCOPE();
	result = VoxelTransfer();
	ZN_ASSERT_RETURN(data.get_block_size() == static_cast<unsigned int>(BLOCK_SIZE));
	ZN_ASSERT_RETURN(voxels.positions.size() == voxels.ids.size());
	ZN_ASSERT_RETURN((channels_mask & (1 << voxels.channel)) != 0);

	if (voxels.status != ConnectedVoxels::STATUS_FINISHED) {
		result.status = VoxelTransfer::STATUS_SEARCH_NOT_FINISHED;
		return;
	}
	result.box = voxels.box;
	if (voxels.positions.size() == 0) {
		result.status = VoxelTransfer::STATUS_EMPTY;
		return;
	}
	if (has_air(to_span(voxels.ids))) {
		result.status = VoxelTransfer::STATUS_CONTAINS_AIR;
		return;
	}
	if (is_box_too_large(voxels.box.size)) {
		result.status = VoxelTransfer::STATUS_TOO_LARGE;
		return;
	}
	// The bounds can be smaller than they were
	if (!data.get_bounds().contains(voxels.box)) {
		result.status = VoxelTransfer::STATUS_OUT_OF_BOUNDS;
		return;
	}

	const VoxelFormat format = data.get_format();
	const SmallVector<uint8_t, VoxelBuffer::MAX_CHANNELS> channels = VoxelBuffer::mask_to_channels_list(channels_mask);

	Parts parts;
	get_parts(to_span(voxels.positions), voxels.box, parts);

	VoxelBuffer lifted(dst.get_allocator());
	lifted.create(voxels.box.size, &format);
	// Written here and not under the lock, because the memory is large
	lifted.clear_channel(voxels.channel, AIR);
	lifted.decompress_channel(voxels.channel);
	for (size_t i = 0; i < voxels.positions.size(); ++i) {
		lifted.set_voxel(voxels.ids[i], voxels.positions[i] - voxels.box.position, voxels.channel);
	}
	Span<const uint8_t> expected_bytes;
	ZN_ASSERT_RETURN(lifted.get_channel_as_bytes_read_only(voxels.channel, expected_bytes));

	StdVector<MetadataPair> metadata;
	bool is_loaded = true;
	bool is_format_same = true;
	{
		SpatialLock3D::Write swlock(data.get_spatial_lock(0), BoxBounds3i(voxels.box.downscaled(BLOCK_SIZE)));

		for (BlockPart &block : parts.blocks) {
			block.voxels = data.try_get_block_voxels(block.block_position);
			if (block.voxels == nullptr) {
				is_loaded = false;
				break;
			}
			for (const uint8_t channel : channels) {
				is_format_same = is_format_same && can_move_channel(*block.voxels, channel, format.depths[channel]);
			}
		}

		if (is_loaded && is_format_same) {
			for (const BlockPart &block : parts.blocks) {
				const Vector3i origin = block.block_position * BLOCK_SIZE;
				const VoxelBuffer::Depth depth = format.depths[voxels.channel];
				dispatch_depth(depth, [&](const auto type) {
					using T = std::remove_const_t<decltype(type)>;
					const Span<const T> expected_ids = expected_bytes.reinterpret_cast_to<const T>();
					for_each_value(
							*block.voxels,
							voxels.channel,
							parts.get_voxels(block),
							[&](const MovedVoxel &voxel, const uint64_t value) {
								if (value != expected_ids[voxel.buffer_index]) {
									result.conflicts.push_back(origin + get_position_in_block(voxel.block_index));
								}
							}
					);
				});
			}
		}

		if (is_loaded && is_format_same && result.conflicts.size() == 0) {
			// From here on, nothing can fail
			for (BlockPart &block : parts.blocks) {
				const Span<const MovedVoxel> block_voxels = parts.get_voxels(block);
				for (const uint8_t channel : channels) {
					if (channel == voxels.channel) {
						set_values(*block.voxels, channel, block_voxels, &MovedVoxel::block_index, replacement);
						continue;
					}
					const VoxelBuffer::Depth depth = block.voxels->get_channel_depth(channel);
					if (depth == format.depths[channel]) {
						copy_values(
								*block.voxels,
								lifted,
								channel,
								block_voxels,
								&MovedVoxel::block_index,
								&MovedVoxel::buffer_index
						);
					}
					set_values(
							*block.voxels,
							channel,
							block_voxels,
							&MovedVoxel::block_index,
							get_default_value(channel, depth)
					);
				}
				move_metadata(
						*block.voxels, block_voxels, block.block_position * BLOCK_SIZE - voxels.box.position, metadata
				);
				block.voxels->compress_uniform_channels();
			}
		}
	}

	if (!is_loaded) {
		result.status = VoxelTransfer::STATUS_NOT_LOADED;
		return;
	}
	if (!is_format_same) {
		result.status = VoxelTransfer::STATUS_FORMAT_DIFFERS;
		return;
	}
	if (result.conflicts.size() != 0) {
		result.status = VoxelTransfer::STATUS_VOXELS_CHANGED;
		return;
	}
	lifted.clear_and_set_voxel_metadata(to_span(metadata));
	lifted.compress_uniform_channels();
	dst = std::move(lifted);
	result.status = VoxelTransfer::STATUS_OK;
}

void place_voxels(
		VoxelData &data,
		const Vector3i origin,
		const VoxelBuffer &src,
		const unsigned int channel,
		const unsigned int channels_mask,
		const VoxelIdSet &replaceable_ids,
		const bool check_only,
		VoxelTransfer &result
) {
	ZN_PROFILE_SCOPE();
	result = VoxelTransfer();
	ZN_ASSERT_RETURN(data.get_block_size() == static_cast<unsigned int>(BLOCK_SIZE));
	ZN_ASSERT_RETURN(channel < VoxelBuffer::MAX_CHANNELS);
	ZN_ASSERT_RETURN((channels_mask & (1 << channel)) != 0);

	const Vector3i src_size = src.get_size();
	if (Vector3iUtil::is_empty_size(src_size)) {
		result.status = VoxelTransfer::STATUS_EMPTY;
		return;
	}
	if (is_box_too_large(src_size)) {
		result.status = VoxelTransfer::STATUS_TOO_LARGE;
		return;
	}

	// Voxels to place, first relative to the buffer because positions could be outside of the range of integers
	StdVector<Vector3i> positions;
	Vector3i min_position = src_size;
	Vector3i max_position;
	{
		const auto add_voxel = [&](const Vector3i position) {
			positions.push_back(position);
			min_position = math::min(min_position, position);
			max_position = math::max(max_position, position);
		};
		const Box3i src_box(Vector3i(), src_size);
		Span<const uint8_t> bytes;
		if (src.get_channel_as_bytes_read_only(channel, bytes)) {
			dispatch_depth(src.get_channel_depth(channel), [&](const auto type) {
				using T = std::remove_const_t<decltype(type)>;
				const Span<const T> values = bytes.reinterpret_cast_to<const T>();
				size_t i = 0;
				src_box.for_each_cell_zxy([&](const Vector3i position) {
					if (values[i] != AIR) {
						add_voxel(position);
					}
					++i;
				});
			});
		} else if (src.get_voxel(Vector3i(), channel) != AIR) {
			positions.reserve(src.get_volume());
			src_box.for_each_cell_zxy(add_voxel);
		}
	}
	if (positions.size() == 0) {
		result.status = VoxelTransfer::STATUS_EMPTY;
		return;
	}

	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const int64_t axis_origin = origin[axis];
		// One less, so the end of the box is still within the range
		if (axis_origin + min_position[axis] < std::numeric_limits<int32_t>::min() ||
			axis_origin + max_position[axis] >= std::numeric_limits<int32_t>::max()) {
			result.status = VoxelTransfer::STATUS_OUT_OF_BOUNDS;
			return;
		}
	}
	const Box3i box = Box3i::from_min_max(origin + min_position, origin + max_position + Vector3i(1, 1, 1));
	result.box = box;
	if (!data.get_bounds().contains(box)) {
		result.status = VoxelTransfer::STATUS_OUT_OF_BOUNDS;
		return;
	}

	for (Vector3i &position : positions) {
		position += origin;
	}
	Parts parts;
	get_parts(to_span(positions), box, parts);
	// Indices in the buffer were made for the smaller box
	for (size_t i = 0; i < parts.blocks.size(); ++i) {
		const BlockPart &block = parts.blocks[i];
		const Vector3i block_to_buffer = block.block_position * BLOCK_SIZE - origin;
		for (uint32_t j = block.begin; j < block.begin + block.count; ++j) {
			MovedVoxel &voxel = parts.voxels[j];
			voxel.buffer_index =
					Vector3iUtil::get_zxy_index(get_position_in_block(voxel.block_index) + block_to_buffer, src_size);
		}
	}

	const SmallVector<uint8_t, VoxelBuffer::MAX_CHANNELS> channels = VoxelBuffer::mask_to_channels_list(channels_mask);
	// Searched before the lock
	FixedArray<bool, VoxelBuffer::MAX_CHANNELS> is_src_default;
	for (const uint8_t channel_index : channels) {
		is_src_default[channel_index] = is_default(src, channel_index);
	}

	// Copied before the lock, in the order of blocks
	StdVector<StdVector<MetadataPair>> metadata;
	const bool has_metadata = !check_only && src.get_voxel_metadata().size() != 0;
	if (has_metadata) {
		metadata.resize(parts.blocks.size());
		for (size_t i = 0; i < parts.blocks.size(); ++i) {
			const BlockPart &block = parts.blocks[i];
			const Vector3i block_to_buffer = block.block_position * BLOCK_SIZE - origin;
			for (const MovedVoxel &voxel : parts.get_voxels(block)) {
				const Vector3i position = get_position_in_block(voxel.block_index);
				const VoxelMetadata *src_metadata = src.get_voxel_metadata(position + block_to_buffer);
				if (src_metadata != nullptr) {
					VoxelMetadata copy;
					copy.copy_from(*src_metadata);
					metadata[i].push_back(MetadataPair(position, std::move(copy)));
				}
			}
		}
	}

	bool is_loaded = true;
	bool is_format_same = true;
	{
		SpatialLock3D::Write swlock(data.get_spatial_lock(0), BoxBounds3i(box.downscaled(BLOCK_SIZE)));

		for (BlockPart &block : parts.blocks) {
			block.voxels = data.try_get_writable_block_voxels(block.block_position);
			if (block.voxels == nullptr) {
				is_loaded = false;
				break;
			}
			for (const uint8_t channel_index : channels) {
				is_format_same = is_format_same &&
						(is_src_default[channel_index] ||
						 src.get_channel_depth(channel_index) == block.voxels->get_channel_depth(channel_index));
			}
		}

		if (is_loaded && is_format_same) {
			for (const BlockPart &block : parts.blocks) {
				const Vector3i block_origin = block.block_position * BLOCK_SIZE;
				for_each_value(
						*block.voxels,
						channel,
						parts.get_voxels(block),
						[&](const MovedVoxel &voxel, const uint64_t value) {
							if (value != AIR && !replaceable_ids.contains(value)) {
								result.conflicts.push_back(block_origin + get_position_in_block(voxel.block_index));
							}
						}
				);
			}
		}

		if (is_loaded && is_format_same && result.conflicts.size() == 0 && !check_only) {
			// From here on, nothing can fail
			for (size_t i = 0; i < parts.blocks.size(); ++i) {
				const BlockPart &block = parts.blocks[i];
				const Span<const MovedVoxel> block_voxels = parts.get_voxels(block);
				for (const uint8_t channel_index : channels) {
					if (is_src_default[channel_index]) {
						set_values(
								*block.voxels,
								channel_index,
								block_voxels,
								&MovedVoxel::block_index,
								get_default_value(channel_index, block.voxels->get_channel_depth(channel_index))
						);
					} else {
						copy_values(
								src,
								*block.voxels,
								channel_index,
								block_voxels,
								&MovedVoxel::buffer_index,
								&MovedVoxel::block_index
						);
					}
				}
				erase_metadata(*block.voxels, block_voxels);
				if (has_metadata) {
					for (MetadataPair &pair : metadata[i]) {
						VoxelMetadata *dst_metadata = block.voxels->get_or_create_voxel_metadata(pair.key);
						ZN_ASSERT_CONTINUE(dst_metadata != nullptr);
						*dst_metadata = std::move(pair.value);
					}
				}
				block.voxels->compress_uniform_channels();
			}
		}
	}

	if (!is_loaded) {
		result.status = VoxelTransfer::STATUS_NOT_LOADED;
	} else if (!is_format_same) {
		result.status = VoxelTransfer::STATUS_FORMAT_DIFFERS;
	} else if (result.conflicts.size() != 0) {
		result.status = VoxelTransfer::STATUS_OVERLAP;
	} else {
		result.status = VoxelTransfer::STATUS_OK;
	}
}

} // namespace zylann::voxel
