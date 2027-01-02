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
#include <cstring>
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
	// What the search has found, one for each voxel. Only used to lift.
	StdVector<uint16_t> expected_ids;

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

// Writes one value for each voxel into a buffer
template <typename TValue>
void write_values(
		VoxelBuffer &dst,
		const unsigned int channel,
		Span<const MovedVoxel> voxels,
		Span<const TValue> src_values
) {
	dst.decompress_channel(channel);
	Span<uint8_t> bytes;
	ZN_ASSERT_RETURN(dst.get_channel_as_bytes(channel, bytes));
	dispatch_depth(dst.get_channel_depth(channel), [&](const auto type) {
		using T = std::remove_const_t<decltype(type)>;
		Span<T> values = bytes.reinterpret_cast_to<T>();
		for (size_t i = 0; i < voxels.size(); ++i) {
			values[voxels[i].buffer_index] = static_cast<T>(src_values[i]);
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

// Sorts voxels by block. `get_position(i)` is where each one is in the terrain, and `box` the box around them. They go
// into a buffer that has its lowest corner at `buffer_origin`. Calls `on_voxel_added(i, index_in_parts)` for each one.
template <typename FGetPosition, typename FOnVoxelAdded>
void get_parts(
		const size_t voxel_count,
		FGetPosition get_position,
		const Box3i &box,
		const Vector3i buffer_origin,
		const Vector3i buffer_size,
		Parts &parts,
		FOnVoxelAdded on_voxel_added
) {
	const Box3i blocks_box = box.downscaled(BLOCK_SIZE);
	// First the number of voxels in each block, then where the next one goes
	StdVector<uint32_t> cells;
	cells.resize(Vector3iUtil::get_volume_u64(blocks_box.size), 0);

	const auto get_cell = [&blocks_box](const Vector3i position) {
		return Vector3iUtil::get_zxy_index((position >> BLOCK_SIZE_PO2) - blocks_box.position, blocks_box.size);
	};
	for (size_t i = 0; i < voxel_count; ++i) {
		++cells[get_cell(get_position(i))];
	}

	uint32_t next_begin = 0;
	size_t cell_index = 0;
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

	parts.voxels.resize(voxel_count);
	for (size_t i = 0; i < voxel_count; ++i) {
		const Vector3i position = get_position(i);
		const uint32_t voxel_index = cells[get_cell(position)]++;
		MovedVoxel &voxel = parts.voxels[voxel_index];
		voxel.block_index = get_index_in_block(position);
		voxel.buffer_index = Vector3iUtil::get_zxy_index(position - buffer_origin, buffer_size);
		on_voxel_added(i, voxel_index);
	}
}

// Calls `f(index)` for each value that is not air, in order
template <typename T, typename F>
void for_each_solid_value(Span<const T> values, F f) {
	// Looks at several values at once, because scattered shapes are in boxes with a lot of air
	static constexpr size_t GROUP_SIZE = 64 / sizeof(T);
	size_t group_begin = 0;
	for (; group_begin + GROUP_SIZE <= values.size(); group_begin += GROUP_SIZE) {
		FixedArray<uint64_t, 8> group;
		memcpy(group.data(), values.data() + group_begin, sizeof(group));
		if ((group[0] | group[1] | group[2] | group[3] | group[4] | group[5] | group[6] | group[7]) == 0) {
			continue;
		}
		for (size_t i = group_begin; i < group_begin + GROUP_SIZE; ++i) {
			if (values[i] != AIR) {
				f(i);
			}
		}
	}
	for (size_t i = group_begin; i < values.size(); ++i) {
		if (values[i] != AIR) {
			f(i);
		}
	}
}

// Gets the ZXY indices of all voxels in a buffer that are not air, in order
void get_solid_voxels(const VoxelBuffer &buffer, const unsigned int channel, StdVector<uint32_t> &indices) {
	Span<const uint8_t> bytes;
	if (!buffer.get_channel_as_bytes_read_only(channel, bytes)) {
		if (buffer.get_voxel(Vector3i(), channel) != AIR) {
			indices.resize(Vector3iUtil::get_volume_u64(buffer.get_size()));
			for (size_t i = 0; i < indices.size(); ++i) {
				indices[i] = static_cast<uint32_t>(i);
			}
		}
		return;
	}
	dispatch_depth(buffer.get_channel_depth(channel), [&bytes, &indices](const auto type) {
		using T = std::remove_const_t<decltype(type)>;
		for_each_solid_value(bytes.reinterpret_cast_to<const T>(), [&indices](const size_t i) {
			indices.push_back(static_cast<uint32_t>(i));
		});
	});
}

// Box around voxels, in the space of their buffer
Box3i get_box_around(Span<const uint32_t> indices, const Vector3i buffer_size) {
	Vector3i min_position = buffer_size;
	Vector3i max_position;
	for (const uint32_t i : indices) {
		const Vector3i position = Vector3iUtil::from_zxy_index(i, buffer_size);
		min_position = math::min(min_position, position);
		max_position = math::max(max_position, position);
	}
	return Box3i::from_min_max(min_position, max_position + Vector3i(1, 1, 1));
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

// Gets which blocks an edit concerns. `box` is the box around the voxels in the terrain.
void get_edited_blocks(const Parts &parts, const Box3i &box, VoxelTransfer &result) {
	const Box3i blocks_box = box.padded(1).downscaled(BLOCK_SIZE);
	StdVector<uint8_t> is_added;
	is_added.resize(Vector3iUtil::get_volume_u64(blocks_box.size), 0);
	result.changed_blocks.reserve(parts.blocks.size());
	for (const BlockPart &block : parts.blocks) {
		result.changed_blocks.push_back(block.block_position);
		const Vector3i origin = block.block_position * BLOCK_SIZE;
		for (const MovedVoxel &voxel : parts.get_voxels(block)) {
			const Box3i voxel_box(origin + get_position_in_block(voxel.block_index), Vector3i(1, 1, 1));
			voxel_box.padded(1).downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i block_position) {
				const Vector3i cell = block_position - blocks_box.position;
				uint8_t &is_block_added = is_added[Vector3iUtil::get_zxy_index(cell, blocks_box.size)];
				if (is_block_added == 0) {
					is_block_added = 1;
					result.blocks_to_mesh.push_back(block_position);
				}
			});
		}
	}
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
	parts.expected_ids.resize(voxels.positions.size());
	get_parts(
			voxels.positions.size(),
			[&voxels](const size_t i) { return voxels.positions[i]; },
			voxels.box,
			voxels.box.position,
			voxels.box.size,
			parts,
			[&voxels, &parts](const size_t i, const uint32_t voxel_index) {
				parts.expected_ids[voxel_index] = voxels.ids[i];
			}
	);

	// Values of channels other than the one of the search, in the order of `parts.voxels`. They are only written into
	// the buffer after the lock, because it can have much more memory than there are voxels.
	struct LiftedChannel {
		uint32_t block_index;
		uint8_t channel;
	};
	StdVector<LiftedChannel> lifted_channels;
	StdVector<uint64_t> lifted_values;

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
				uint32_t voxel_index = block.begin;
				for_each_value(
						*block.voxels,
						voxels.channel,
						parts.get_voxels(block),
						[&](const MovedVoxel &voxel, const uint64_t value) {
							if (value != parts.expected_ids[voxel_index]) {
								result.conflicts.push_back(origin + get_position_in_block(voxel.block_index));
							}
							++voxel_index;
						}
				);
			}
		}

		if (is_loaded && is_format_same && result.conflicts.size() == 0) {
			// From here on, nothing can fail
			for (size_t i = 0; i < parts.blocks.size(); ++i) {
				const BlockPart &block = parts.blocks[i];
				const Span<const MovedVoxel> block_voxels = parts.get_voxels(block);
				for (const uint8_t channel : channels) {
					if (channel == voxels.channel) {
						set_values(*block.voxels, channel, block_voxels, &MovedVoxel::block_index, replacement);
						continue;
					}
					const uint64_t default_value = get_default_value(channel, block.voxels->get_channel_depth(channel));
					uint64_t uniform_value;
					if (get_uniform_value(*block.voxels, channel, uniform_value) && uniform_value == default_value) {
						continue;
					}
					lifted_channels.push_back(LiftedChannel{ static_cast<uint32_t>(i), channel });
					for_each_value(
							*block.voxels,
							channel,
							block_voxels,
							[&lifted_values](const MovedVoxel &, const uint64_t value) {
								lifted_values.push_back(value);
							}
					);
					set_values(*block.voxels, channel, block_voxels, &MovedVoxel::block_index, default_value);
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

	VoxelBuffer lifted(dst.get_allocator());
	lifted.create(voxels.box.size, &format);
	lifted.clear_channel(voxels.channel, AIR);
	write_values(lifted, voxels.channel, to_span_const(parts.voxels), to_span_const(parts.expected_ids));
	Span<const uint64_t> remaining_values = to_span_const(lifted_values);
	for (const LiftedChannel &lifted_channel : lifted_channels) {
		const Span<const MovedVoxel> block_voxels = parts.get_voxels(parts.blocks[lifted_channel.block_index]);
		write_values(lifted, lifted_channel.channel, block_voxels, remaining_values.sub(0, block_voxels.size()));
		remaining_values = remaining_values.sub(block_voxels.size());
	}
	lifted.clear_and_set_voxel_metadata(to_span(metadata));
	lifted.compress_uniform_channels();
	dst = std::move(lifted);
	get_edited_blocks(parts, voxels.box, result);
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

	StdVector<uint32_t> solid_voxels;
	get_solid_voxels(src, channel, solid_voxels);
	if (solid_voxels.size() == 0) {
		result.status = VoxelTransfer::STATUS_EMPTY;
		return;
	}
	// Relative to the buffer, because positions could be outside of the range of integers
	const Box3i solid_box = get_box_around(to_span_const(solid_voxels), src_size);
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const int64_t axis_origin = origin[axis];
		if (axis_origin + solid_box.position[axis] < std::numeric_limits<int32_t>::min() ||
			axis_origin + solid_box.position[axis] + solid_box.size[axis] > std::numeric_limits<int32_t>::max()) {
			result.status = VoxelTransfer::STATUS_OUT_OF_BOUNDS;
			return;
		}
	}
	const Box3i box(origin + solid_box.position, solid_box.size);
	result.box = box;
	if (!data.get_bounds().contains(box)) {
		result.status = VoxelTransfer::STATUS_OUT_OF_BOUNDS;
		return;
	}

	Parts parts;
	get_parts(
			solid_voxels.size(),
			[&solid_voxels, origin, src_size](const size_t i) {
				return origin + Vector3iUtil::from_zxy_index(solid_voxels[i], src_size);
			},
			box,
			origin,
			src_size,
			parts,
			[](const size_t, const uint32_t) {}
	);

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
			// The buffer can be a block of the same data. Then it would change while it is read.
			VoxelBuffer src_copy(VoxelBuffer::ALLOCATOR_DEFAULT);
			const VoxelBuffer *unchanged_src = &src;
			for (const BlockPart &block : parts.blocks) {
				if (block.voxels.get() == &src) {
					src.copy_to(src_copy, false);
					unchanged_src = &src_copy;
					break;
				}
			}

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
								*unchanged_src,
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
		if (!check_only) {
			get_edited_blocks(parts, box, result);
		}
		result.status = VoxelTransfer::STATUS_OK;
	}
}

} // namespace zylann::voxel
