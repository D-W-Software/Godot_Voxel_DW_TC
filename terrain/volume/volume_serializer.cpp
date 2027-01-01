#include "volume_serializer.h"
#include "../../constants/voxel_constants.h"
#include "../../storage/metadata/voxel_metadata_variant.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_format.h"
#include "../../storage/voxel_light.h"
#include "../../streams/compressed_data.h"
#include "../../streams/voxel_block_serializer.h"
#include "../../thirdparty/lz4/lz4.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/dictionary.h"
#include "../../util/io/serialization.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "volume_contents.h"
#include <algorithm>

namespace zylann::voxel::VolumeSerializer {

namespace {

constexpr char MAGIC[] = { 'V', 'X', 'V', 'O' };
constexpr unsigned int MAGIC_SIZE = sizeof(MAGIC);
// Magic, version, depths, origin and block count
constexpr unsigned int HEADER_SIZE =
		MAGIC_SIZE + sizeof(uint8_t) + VoxelBuffer::MAX_CHANNELS + 3 * sizeof(int32_t) + sizeof(uint32_t);
constexpr unsigned int CHECKSUM_SIZE = sizeof(uint32_t);
// Compression format and decompressed size
constexpr unsigned int CONTAINER_HEADER_SIZE = sizeof(uint8_t) + sizeof(uint32_t);
// Position and size
constexpr unsigned int BLOCK_PREFIX_SIZE = 3 * sizeof(int32_t) + sizeof(uint32_t);

// Marker at the end of each block, see `doc/source/specs/block_format_v4.md`
constexpr uint32_t BLOCK_END = 0x900df00d;
constexpr unsigned int BLOCK_END_SIZE = sizeof(BLOCK_END);

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;

// If the format of blocks changes, volumes need a new version too. Older versions of blocks must still be loaded.
constexpr uint8_t BLOCK_FORMAT_VERSION = 4;
static_assert(BLOCK_FORMAT_VERSION == BlockSerializer::BLOCK_FORMAT_VERSION);

// CRC-32 as in PNG and ZIP files. It notices every change of up to 32 bits in a row.
uint32_t get_checksum(Span<const uint8_t> data) {
	FixedArray<uint32_t, 256> table;
	for (uint32_t i = 0; i < table.size(); ++i) {
		uint32_t v = i;
		for (unsigned int bit = 0; bit < 8; ++bit) {
			v = (v & 1) != 0 ? (v >> 1) ^ 0xedb88320 : v >> 1;
		}
		table[i] = v;
	}
	uint32_t checksum = 0xffffffff;
	for (const uint8_t byte : data) {
		checksum = table[(checksum ^ byte) & 0xff] ^ (checksum >> 8);
	}
	return ~checksum;
}

// Light is not saved, and a volume can't tell if this channel has something else
VoxelFormat get_saved_format(VoxelFormat p_format) {
	p_format.depths[light::CHANNEL] = VoxelBuffer::DEPTH_8_BIT;
	return p_format;
}

// The most that the blocks can have before they are compressed
uint64_t get_max_decompressed_size(const VoxelFormat &saved_format, const uint64_t block_count) {
	// Block position and size, and everything in a block that is not voxels or metadata
	uint64_t block_size = BLOCK_PREFIX_SIZE + 64;
	for (const VoxelBuffer::Depth depth : saved_format.depths) {
		block_size += VoxelBuffer::get_size_in_bytes_for_volume(Vector3iUtil::create(BLOCK_SIZE), depth);
	}
	return math::min<uint64_t>(block_count * block_size + MAX_METADATA_SIZE, LZ4_MAX_INPUT_SIZE);
}

uint64_t get_max_block_count(const int max_size) {
	// The first voxel can be the last one of its block
	const uint64_t blocks_per_axis = 1 + (max_size + BLOCK_SIZE - 2) / BLOCK_SIZE;
	return blocks_per_axis * blocks_per_axis * blocks_per_axis;
}

// Objects can have code, and like the other types that are refused here, they mean nothing in another process.
bool is_plain_data(const Variant &v, const unsigned int depth = 0) {
	switch (v.get_type()) {
		case Variant::OBJECT:
			return v.get_validated_object() == nullptr;

		case Variant::CALLABLE:
		case Variant::SIGNAL:
		case Variant::RID:
			return false;

		case Variant::ARRAY: {
			const Array array = v;
			if (depth >= MAX_METADATA_DEPTH || static_cast<int>(array.get_typed_builtin()) == Variant::OBJECT) {
				return false;
			}
			const int64_t size = array.size();
			for (int64_t i = 0; i < size; ++i) {
				if (!is_plain_data(array[i], depth + 1)) {
					return false;
				}
			}
			return true;
		}

		case Variant::DICTIONARY: {
			const Dictionary dictionary = v;
			if (depth >= MAX_METADATA_DEPTH ||
				static_cast<int>(dictionary.get_typed_key_builtin()) == Variant::OBJECT ||
				static_cast<int>(dictionary.get_typed_value_builtin()) == Variant::OBJECT) {
				return false;
			}
			const Array keys = dictionary.keys();
			const Array values = dictionary.values();
			const int64_t size = keys.size();
			for (int64_t i = 0; i < size; ++i) {
				if (!is_plain_data(keys[i], depth + 1) || !is_plain_data(values[i], depth + 1)) {
					return false;
				}
			}
			return true;
		}

		default:
			return true;
	}
}

bool has_only_plain_metadata(const VoxelBuffer &voxels) {
	const FlatMapMoveOnly<Vector3i, VoxelMetadata> &metadata = voxels.get_voxel_metadata();
	for (FlatMapMoveOnly<Vector3i, VoxelMetadata>::ConstIterator it = metadata.begin(); it != metadata.end(); ++it) {
		if (it->value.get_type() == godot::METADATA_TYPE_VARIANT && !is_plain_data(godot::get_as_variant(it->value))) {
			return false;
		}
	}
	return true;
}

// The same voxels can be stored in different ways. This makes a copy that only depends on the voxels.
void copy_normalized(const VoxelBuffer &src, const VoxelFormat &saved_format, VoxelBuffer &dst) {
	dst.create(src.get_size(), &saved_format);
	for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		if (channel == light::CHANNEL) {
			dst.clear_channel(channel, 0);
		} else {
			dst.copy_channel_from(src, channel);
		}
	}
	dst.compress_uniform_channels();
	// It is sorted by position
	dst.copy_voxel_metadata(src);
	dst.get_block_metadata().clear();
}

bool can_read(const MemoryReader &reader, const uint64_t size) {
	return size <= reader.data.size() - reader.pos;
}

Vector3i read_vector3i(MemoryReader &reader) {
	const int x = static_cast<int32_t>(reader.get_32());
	const int y = static_cast<int32_t>(reader.get_32());
	const int z = static_cast<int32_t>(reader.get_32());
	return Vector3i(x, y, z);
}

void write_vector3i(MemoryWriter &writer, const Vector3i v) {
	writer.store_32(v.x);
	writer.store_32(v.y);
	writer.store_32(v.z);
}

// Gets the size of the metadata from the encoded block, without reserving memory. Returns false if it is not a block of
// a volume: the block serializer also takes other sizes, depths and versions, and ignores what follows after the end.
bool get_metadata_size(Span<const uint8_t> bytes, const VoxelFormat &saved_format, uint32_t &out_size) {
	MemoryReader reader(bytes, ENDIANNESS_LITTLE_ENDIAN);
	if (!can_read(reader, sizeof(uint8_t) + 3 * sizeof(uint16_t)) || reader.get_8() != BLOCK_FORMAT_VERSION) {
		return false;
	}
	for (unsigned int axis = 0; axis < 3; ++axis) {
		if (reader.get_16() != BLOCK_SIZE) {
			return false;
		}
	}
	for (const VoxelBuffer::Depth depth : saved_format.depths) {
		if (!can_read(reader, sizeof(uint8_t))) {
			return false;
		}
		const uint8_t channel_format = reader.get_8();
		const uint8_t compression = channel_format & 0xf;
		if (compression >= VoxelBuffer::COMPRESSION_COUNT || (channel_format >> 4) != depth) {
			return false;
		}
		const Vector3i stored_size =
				Vector3iUtil::create(compression == VoxelBuffer::COMPRESSION_UNIFORM ? 1 : BLOCK_SIZE);
		const size_t channel_size = VoxelBuffer::get_size_in_bytes_for_volume(stored_size, depth);
		if (!can_read(reader, channel_size)) {
			return false;
		}
		reader.pos += channel_size;
	}
	// Blocks without metadata don't have its size
	out_size = 0;
	if (reader.data.size() - reader.pos != BLOCK_END_SIZE) {
		if (!can_read(reader, sizeof(uint32_t))) {
			return false;
		}
		out_size = reader.get_32();
		if (out_size == 0 || !can_read(reader, static_cast<uint64_t>(out_size) + BLOCK_END_SIZE)) {
			return false;
		}
		reader.pos += out_size;
	}
	return reader.data.size() - reader.pos == BLOCK_END_SIZE && reader.get_32() == BLOCK_END;
}

static constexpr const char *DAMAGED_MESSAGE = "The data of the volume is damaged";

Error load_block(
		Span<const uint8_t> bytes,
		const VoxelFormat &volume_format,
		const VoxelFormat &saved_format,
		uint64_t &total_metadata_size,
		VoxelBuffer &voxels
) {
	uint32_t metadata_size = 0;
	ERR_FAIL_COND_V_MSG(!get_metadata_size(bytes, saved_format, metadata_size), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
	total_metadata_size += metadata_size;
	// Metadata can take many times its encoded size
	ERR_FAIL_COND_V_MSG(total_metadata_size > MAX_METADATA_SIZE, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);

	bool metadata_complete = false;
	ERR_FAIL_COND_V_MSG(
			!BlockSerializer::deserialize(bytes, voxels, &metadata_complete), ERR_FILE_CORRUPT, DAMAGED_MESSAGE
	);
	// Voxels without their metadata could be saved again, and then it would be lost
	ERR_FAIL_COND_V_MSG(!metadata_complete, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
	ERR_FAIL_COND_V_MSG(
			voxels.get_block_metadata().get_type() != VoxelMetadata::TYPE_EMPTY, ERR_FILE_CORRUPT, DAMAGED_MESSAGE
	);
	// The same position twice would remain in the map
	const FlatMapMoveOnly<Vector3i, VoxelMetadata> &metadata = voxels.get_voxel_metadata();
	for (unsigned int i = 1; i < metadata.size(); ++i) {
		ERR_FAIL_COND_V_MSG(
				metadata.get_key_at_index(i - 1) == metadata.get_key_at_index(i), ERR_FILE_CORRUPT, DAMAGED_MESSAGE
		);
	}
	ERR_FAIL_COND_V_MSG(
			!has_only_plain_metadata(voxels),
			ERR_UNAUTHORIZED,
			"The metadata of the volume has objects, callables, signals or RIDs, or is nested too deep"
	);

	voxels.clear_channel(light::CHANNEL, 0);
	voxels.set_channel_depth(light::CHANNEL, volume_format.depths[light::CHANNEL]);
	return OK;
}

} // namespace

bool save(VoxelData &data, StdVector<Vector3i> block_positions, const Vector3i origin, StdVector<uint8_t> &dst) {
	ZN_PROFILE_SCOPE();

	std::sort(block_positions.begin(), block_positions.end());

	const VoxelFormat saved_format = get_saved_format(data.get_format());
	const uint64_t max_decompressed_size = get_max_decompressed_size(saved_format, block_positions.size());

	StdVector<uint8_t> blocks_data;
	uint64_t total_metadata_size = 0;
	{
		MemoryWriter writer(blocks_data, ENDIANNESS_LITTLE_ENDIAN);
		VoxelBuffer block(VoxelBuffer::ALLOCATOR_POOL);

		for (const Vector3i bpos : block_positions) {
			{
				SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i::from_position(bpos));
				const std::shared_ptr<VoxelBuffer> voxels = data.try_get_block_voxels(bpos);
				ERR_FAIL_COND_V(voxels == nullptr, false);
				ERR_FAIL_COND_V_MSG(
						!has_only_plain_metadata(*voxels),
						false,
						"Volumes can't be saved if their metadata has objects, callables, signals or RIDs, or is "
						"nested too deep"
				);
				copy_normalized(*voxels, saved_format, block);
			}
			const BlockSerializer::SerializeResult result = BlockSerializer::serialize(block);
			ERR_FAIL_COND_V(!result.success, false);

			uint32_t metadata_size = 0;
			ERR_FAIL_COND_V(!get_metadata_size(to_span_const(result.data), saved_format, metadata_size), false);
			total_metadata_size += metadata_size;

			// It could not be loaded again
			ERR_FAIL_COND_V_MSG(
					total_metadata_size > MAX_METADATA_SIZE ||
							blocks_data.size() + BLOCK_PREFIX_SIZE + result.data.size() > max_decompressed_size,
					false,
					"The volume has too many voxels or too much metadata to be saved"
			);
			write_vector3i(writer, bpos);
			writer.store_32(result.data.size());
			writer.store_buffer(to_span_const(result.data));
		}
	}

	dst.clear();
	MemoryWriter writer(dst, ENDIANNESS_LITTLE_ENDIAN);
	for (const char c : MAGIC) {
		writer.store_8(c);
	}
	writer.store_8(FORMAT_VERSION);
	for (const VoxelBuffer::Depth depth : saved_format.depths) {
		writer.store_8(depth);
	}
	write_vector3i(writer, origin);
	writer.store_32(block_positions.size());

	if (block_positions.size() > 0) {
		StdVector<uint8_t> compressed_data;
		// Zstandard would depend on a project setting
		ERR_FAIL_COND_V(
				!CompressedData::compress(
						to_span_const(blocks_data), compressed_data, CompressedData::COMPRESSION_LZ4
				) || compressed_data.size() <= CONTAINER_HEADER_SIZE,
				false
		);
		writer.store_buffer(to_span_const(compressed_data));
	}

	writer.store_32(get_checksum(to_span_const(dst)));
	return true;
}

Error load(
		Span<const uint8_t> bytes,
		const VoxelFormat &volume_format,
		const Box3i bounds,
		const int max_size,
		LoadedVolume &out_volume
) {
	ZN_PROFILE_SCOPE();

	MemoryReader header(bytes, ENDIANNESS_LITTLE_ENDIAN);
	ERR_FAIL_COND_V_MSG(
			!can_read(header, MAGIC_SIZE + sizeof(uint8_t)), ERR_FILE_UNRECOGNIZED, "The data is not a volume"
	);
	for (const char c : MAGIC) {
		ERR_FAIL_COND_V_MSG(header.get_8() != c, ERR_FILE_UNRECOGNIZED, "The data is not a volume");
	}
	ERR_FAIL_COND_V_MSG(
			header.get_8() != FORMAT_VERSION,
			ERR_FILE_UNRECOGNIZED,
			"The data of the volume has a version that is not supported"
	);

	ERR_FAIL_COND_V_MSG(bytes.size() < HEADER_SIZE + CHECKSUM_SIZE, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
	MemoryReader footer(bytes.sub(bytes.size() - CHECKSUM_SIZE), ENDIANNESS_LITTLE_ENDIAN);
	bytes = bytes.sub(0, bytes.size() - CHECKSUM_SIZE);
	ERR_FAIL_COND_V_MSG(footer.get_32() != get_checksum(bytes), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);

	const VoxelFormat saved_format = get_saved_format(volume_format);
	for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		const uint8_t depth = header.get_8();
		ERR_FAIL_COND_V_MSG(depth >= VoxelBuffer::DEPTH_COUNT, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		ERR_FAIL_COND_V_MSG(
				depth != saved_format.depths[channel],
				ERR_INVALID_PARAMETER,
				zylann::format(
						"Channel {} has {} bits per voxel in the data, but {} in the format of the volume",
						VoxelBuffer::get_channel_name(static_cast<VoxelBuffer::ChannelId>(channel)),
						VoxelBuffer::get_depth_bit_count(static_cast<VoxelBuffer::Depth>(depth)),
						VoxelBuffer::get_depth_bit_count(saved_format.depths[channel])
				)
						.c_str()
		);
	}
	out_volume.origin = read_vector3i(header);

	static constexpr const char *too_large_message = "The data has a volume that is larger than the maximum size";
	const uint32_t block_count = header.get_32();
	ERR_FAIL_COND_V_MSG(block_count > get_max_block_count(max_size), ERR_PARAMETER_RANGE_ERROR, too_large_message);
	const Span<const uint8_t> compressed_data = bytes.sub(HEADER_SIZE);
	if (block_count == 0) {
		ERR_FAIL_COND_V_MSG(compressed_data.size() > 0, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		return OK;
	}

	StdVector<uint8_t> blocks_data;
	{
		ERR_FAIL_COND_V_MSG(compressed_data.size() <= CONTAINER_HEADER_SIZE, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		MemoryReader reader(compressed_data, ENDIANNESS_LITTLE_ENDIAN);
		ERR_FAIL_COND_V_MSG(reader.get_8() != CompressedData::COMPRESSION_LZ4, ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		// Memory is reserved for this size
		ERR_FAIL_COND_V_MSG(
				reader.get_32() > get_max_decompressed_size(saved_format, block_count),
				ERR_FILE_CORRUPT,
				DAMAGED_MESSAGE
		);
		ERR_FAIL_COND_V_MSG(
				!CompressedData::decompress(compressed_data, blocks_data), ERR_FILE_CORRUPT, DAMAGED_MESSAGE
		);
	}

	MemoryReader reader(to_span_const(blocks_data), ENDIANNESS_LITTLE_ENDIAN);
	const Box3i block_bounds = bounds.downscaled(BLOCK_SIZE);
	uint64_t total_metadata_size = 0;
	for (uint32_t i = 0; i < block_count; ++i) {
		ERR_FAIL_COND_V_MSG(!can_read(reader, BLOCK_PREFIX_SIZE), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		const Vector3i bpos = read_vector3i(reader);
		ERR_FAIL_COND_V_MSG(!block_bounds.contains(bpos), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		// Also refuses blocks that are there twice
		ERR_FAIL_COND_V_MSG(i > 0 && !(out_volume.blocks.back().position < bpos), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		const uint32_t block_data_size = reader.get_32();
		ERR_FAIL_COND_V_MSG(!can_read(reader, block_data_size), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);

		Block block;
		block.position = bpos;
		block.voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
		const Error error = load_block(
				reader.data.sub(reader.pos, block_data_size),
				volume_format,
				saved_format,
				total_metadata_size,
				*block.voxels
		);
		if (error != OK) {
			return error;
		}
		reader.pos += block_data_size;

		// Volumes never keep blocks that have nothing
		Box3i box = get_volume_contents(*block.voxels, VOLUME_MATTER_CHANNELS_MASK, nullptr).box;
		ERR_FAIL_COND_V_MSG(box.is_empty(), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		box.position += bpos * BLOCK_SIZE;
		ERR_FAIL_COND_V_MSG(!bounds.contains(box), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
		out_volume.used_box = merge_volume_boxes(out_volume.used_box, box);
		const Vector3i size = out_volume.used_box.size;
		ERR_FAIL_COND_V_MSG(
				size.x > max_size || size.y > max_size || size.z > max_size,
				ERR_PARAMETER_RANGE_ERROR,
				too_large_message
		);
		out_volume.blocks.push_back(std::move(block));
	}
	ERR_FAIL_COND_V_MSG(can_read(reader, 1), ERR_FILE_CORRUPT, DAMAGED_MESSAGE);
	return OK;
}

} // namespace zylann::voxel::VolumeSerializer
