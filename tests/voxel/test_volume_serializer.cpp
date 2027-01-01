#include "test_volume_serializer.h"
#include "../../constants/voxel_constants.h"
#include "../../edition/voxel_tool.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_format.h"
#include "../../storage/voxel_format_gd.h"
#include "../../storage/voxel_light.h"
#include "../../streams/compressed_data.h"
#include "../../streams/voxel_block_serializer.h"
#include "../../terrain/volume/volume_contents.h"
#include "../../terrain/volume/voxel_volume.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/dictionary.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/godot/core/variant.h"
#include "../../util/io/serialization.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <limits>

namespace zylann::voxel::tests {

namespace {

typedef StdVector<uint8_t> Bytes;

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
// Marker, version, depth of each channel, origin, number of blocks
constexpr unsigned int VERSION_OFFSET = 4;
constexpr unsigned int DEPTHS_OFFSET = 5;
constexpr unsigned int ORIGIN_OFFSET = 13;
constexpr unsigned int BLOCK_COUNT_OFFSET = 25;
constexpr unsigned int HEADER_SIZE = 29;
constexpr unsigned int CHECKSUM_SIZE = 4;

// Most of these tests load invalid data on purpose
struct ScopedErrorSilencer {
	const bool was_enabled;
	ScopedErrorSilencer() : was_enabled(Engine::get_singleton()->is_printing_error_messages()) {
		Engine::get_singleton()->set_print_error_messages(false);
	}
	~ScopedErrorSilencer() {
		Engine::get_singleton()->set_print_error_messages(was_enabled);
	}
};

int rand_range(RandomPCG &rng, const int min_value, const int max_value) {
	return min_value + static_cast<int>(rng.rand(max_value - min_value + 1));
}

Vector3i rand_vector3i(RandomPCG &rng, const int min_value, const int max_value) {
	const int x = rand_range(rng, min_value, max_value);
	const int y = rand_range(rng, min_value, max_value);
	const int z = rand_range(rng, min_value, max_value);
	return Vector3i(x, y, z);
}

class VolumeHolder {
public:
	VolumeHolder() : volume(memnew(VoxelVolume)), tool(volume->get_voxel_tool()) {}
	~VolumeHolder() {
		memdelete(volume);
	}

	void set_voxel(const Vector3i pos, const VoxelBuffer::ChannelId channel, const uint64_t value) {
		tool->set_channel(channel);
		tool->set_voxel(pos, value);
	}
	Bytes save() const {
		const PackedByteArray array = volume->save_to_bytes();
		const Span<const uint8_t> span = to_span(array);
		return Bytes(span.data(), span.data() + span.size());
	}
	Error load(const Bytes &bytes) {
		PackedByteArray array;
		zylann::godot::copy_to(array, to_span_const(bytes));
		return volume->load_from_bytes(array);
	}

	VoxelVolume *volume;
	Ref<VoxelTool> tool;
};

// Written apart from the one of the tested code, to compare both with the description of the format
uint32_t get_crc32(Span<const uint8_t> data) {
	uint32_t crc = 0xffffffff;
	for (const uint8_t byte : data) {
		for (unsigned int bit = 0; bit < 8; ++bit) {
			const bool flip = ((crc ^ (byte >> bit)) & 1) != 0;
			crc >>= 1;
			if (flip) {
				crc ^= 0xedb88320;
			}
		}
	}
	return crc ^ 0xffffffff;
}

void append_32(Bytes &bytes, const uint32_t v) {
	MemoryWriter writer(bytes, ENDIANNESS_LITTLE_ENDIAN);
	writer.store_32(v);
}

void set_32(Bytes &bytes, const unsigned int offset, const uint32_t v) {
	for (unsigned int i = 0; i < 4; ++i) {
		bytes[offset + i] = (v >> (8 * i)) & 0xff;
	}
}

Bytes with_checksum(Bytes bytes) {
	append_32(bytes, get_crc32(to_span_const(bytes)));
	return bytes;
}

Bytes without_checksum(const Bytes &bytes) {
	ZN_TEST_ASSERT(bytes.size() >= HEADER_SIZE + CHECKSUM_SIZE);
	return Bytes(bytes.begin(), bytes.end() - CHECKSUM_SIZE);
}

Bytes get_header(const Bytes &bytes) {
	return Bytes(bytes.begin(), bytes.begin() + HEADER_SIZE);
}

Bytes get_decompressed_blocks(const Bytes &bytes) {
	Bytes blocks;
	const Span<const uint8_t> compressed =
			to_span_const(bytes).sub(HEADER_SIZE, bytes.size() - HEADER_SIZE - CHECKSUM_SIZE);
	ZN_TEST_ASSERT(CompressedData::decompress(compressed, blocks));
	return blocks;
}

// Has a valid checksum
Bytes join(
		const Bytes &header,
		const Bytes &blocks,
		const CompressedData::Compression compression = CompressedData::COMPRESSION_LZ4
) {
	Bytes compressed;
	ZN_TEST_ASSERT(CompressedData::compress(to_span_const(blocks), compressed, compression));
	Bytes bytes = header;
	bytes.insert(bytes.end(), compressed.begin(), compressed.end());
	return with_checksum(bytes);
}

Bytes encode(const Variant &v) {
	Bytes bytes;
	bytes.resize(zylann::godot::get_variant_encoded_size(v));
	ZN_TEST_ASSERT(bytes.size() > 0);
	ZN_TEST_ASSERT(zylann::godot::encode_variant(v, to_span(bytes)) == bytes.size());
	return bytes;
}

// A block written by hand, with all channels uniform. Each test makes one thing in it wrong.
struct RawBlock {
	Vector3i position;
	unsigned int version = 4;
	Vector3i size = Vector3i(16, 16, 16);
	uint64_t type = 1;
	uint64_t color = 0;
	std::array<VoxelBuffer::Depth, VoxelBuffer::MAX_CHANNELS> depths = VoxelFormat().depths;
	unsigned int compression = VoxelBuffer::COMPRESSION_UNIFORM;
	// Metadata of the whole block, then that of voxels. Nothing is written if it is empty.
	Bytes metadata;
	int metadata_size_error = 0;
	uint32_t end = 0x900df00d;
	unsigned int extra_bytes = 0;
	int size_error = 0;

	void add_metadata(const Vector3i pos, const uint8_t metadata_type, const Bytes &value) {
		MemoryWriter writer(metadata, ENDIANNESS_LITTLE_ENDIAN);
		if (metadata.empty()) {
			writer.store_8(VoxelMetadata::TYPE_EMPTY);
		}
		writer.store_16(pos.x);
		writer.store_16(pos.y);
		writer.store_16(pos.z);
		writer.store_8(metadata_type);
		writer.store_buffer(to_span_const(value));
	}

	void write(Bytes &dst) const {
		Bytes block;
		MemoryWriter writer(block, ENDIANNESS_LITTLE_ENDIAN);
		writer.store_8(version);
		writer.store_16(size.x);
		writer.store_16(size.y);
		writer.store_16(size.z);
		for (unsigned int channel = 0; channel < depths.size(); ++channel) {
			writer.store_8(compression | (depths[channel] << 4));
			const uint64_t value = channel == VoxelBuffer::CHANNEL_TYPE ? type
					: channel == VoxelBuffer::CHANNEL_COLOR				? color
																		: 0;
			for (unsigned int i = 0; i < (1u << depths[channel]); ++i) {
				writer.store_8((value >> (8 * i)) & 0xff);
			}
		}
		if (!metadata.empty()) {
			writer.store_32(metadata.size() + metadata_size_error);
			writer.store_buffer(to_span_const(metadata));
		}
		writer.store_32(end);
		for (unsigned int i = 0; i < extra_bytes; ++i) {
			writer.store_8(0);
		}

		MemoryWriter dst_writer(dst, ENDIANNESS_LITTLE_ENDIAN);
		dst_writer.store_32(position.x);
		dst_writer.store_32(position.y);
		dst_writer.store_32(position.z);
		dst_writer.store_32(block.size() + size_error);
		dst_writer.store_buffer(to_span_const(block));
	}
};

constexpr uint8_t METADATA_VARIANT = 32;
constexpr uint8_t METADATA_U64 = VoxelMetadata::TYPE_U64;

Bytes make_header(const uint32_t block_count) {
	Bytes bytes = { 'V', 'X', 'V', 'O', 1 };
	for (const VoxelBuffer::Depth depth : VoxelFormat().depths) {
		bytes.push_back(depth);
	}
	append_32(bytes, 0);
	append_32(bytes, 0);
	append_32(bytes, 0);
	append_32(bytes, block_count);
	return bytes;
}

Bytes make_volume(const StdVector<RawBlock> &blocks) {
	Bytes blocks_data;
	for (const RawBlock &block : blocks) {
		block.write(blocks_data);
	}
	return join(make_header(blocks.size()), blocks_data);
}

Bytes make_volume_with_metadata(const Variant &v) {
	RawBlock block;
	block.add_metadata(Vector3i(1, 2, 3), METADATA_VARIANT, encode(v));
	return make_volume({ block });
}

RawBlock block_at(const Vector3i position) {
	RawBlock block;
	block.position = position;
	return block;
}

// `change(RawBlock &)` makes something in the block wrong
template <typename F>
Error load_changed(VolumeHolder &volume, F change) {
	RawBlock block;
	// Without this, a wrong size of the metadata would not be possible
	block.add_metadata(Vector3i(1, 2, 3), METADATA_VARIANT, encode(5));
	change(block);
	return volume.load(make_volume({ block }));
}

StdVector<Vector3i> get_block_positions(const VoxelVolume &volume) {
	StdVector<Vector3i> positions;
	if (!volume.get_used_box().is_empty()) {
		volume.get_storage().get_block_positions_in_voxel_area(volume.get_used_box(), 0, positions);
	}
	return positions;
}

// Makes a copy whose channels are uniform if possible
void copy_block(const VoxelVolume &volume, const Vector3i bpos, VoxelBuffer &dst) {
	const std::shared_ptr<VoxelBuffer> voxels = volume.get_storage().try_get_block_voxels(bpos);
	ZN_TEST_ASSERT(voxels != nullptr);
	voxels->copy_to(dst, true);
	dst.compress_uniform_channels();
}

void check_same_volumes(const VoxelVolume &a, const VoxelVolume &b) {
	ZN_TEST_ASSERT(a.get_used_box() == b.get_used_box());
	ZN_TEST_ASSERT(a.get_voxel_count() == b.get_voxel_count());
	ZN_TEST_ASSERT(a.get_origin() == b.get_origin());
	ZN_TEST_ASSERT(a.get_storage().get_block_count() == b.get_storage().get_block_count());
	const StdVector<Vector3i> positions = get_block_positions(a);
	ZN_TEST_ASSERT(positions.size() == a.get_storage().get_block_count());
	for (const Vector3i bpos : positions) {
		VoxelBuffer block_a(VoxelBuffer::ALLOCATOR_DEFAULT);
		VoxelBuffer block_b(VoxelBuffer::ALLOCATOR_DEFAULT);
		copy_block(a, bpos, block_a);
		copy_block(b, bpos, block_b);
		ZN_TEST_ASSERT(block_a.has_format(a.get_storage().get_format()));
		ZN_TEST_ASSERT(block_a.equals(block_b));
		// Checked here too, because nothing else would notice if `equals` ignored it
		ZN_TEST_ASSERT(block_a.get_voxel_metadata().size() == block_b.get_voxel_metadata().size());
	}
}

// Searches all voxels, so it notices if the volume doesn't know what is in it
void check_valid_volume(const VolumeHolder &holder) {
	const VoxelVolume &volume = *holder.volume;
	uint64_t voxel_count = 0;
	Box3i used_box;
	const StdVector<Vector3i> positions = get_block_positions(volume);
	ZN_TEST_ASSERT(positions.size() == volume.get_storage().get_block_count());
	for (const Vector3i bpos : positions) {
		VoxelBuffer block(VoxelBuffer::ALLOCATOR_DEFAULT);
		copy_block(volume, bpos, block);
		ZN_TEST_ASSERT(block.has_format(volume.get_storage().get_format()));
		VolumeContents contents = get_volume_contents(block, VOLUME_MATTER_CHANNELS_MASK, nullptr);
		ZN_TEST_ASSERT(!contents.box.is_empty());
		contents.box.position += bpos * BLOCK_SIZE;
		voxel_count += contents.voxel_count;
		used_box = merge_volume_boxes(used_box, contents.box);
	}
	ZN_TEST_ASSERT(used_box == volume.get_used_box());
	ZN_TEST_ASSERT(voxel_count == static_cast<uint64_t>(volume.get_voxel_count()));
	ZN_TEST_ASSERT(math::max(used_box.size.x, math::max(used_box.size.y, used_box.size.z)) <= volume.get_max_size());

	const Bytes bytes = holder.save();
	ZN_TEST_ASSERT(bytes.size() > 0);
	VolumeHolder loaded;
	loaded.volume->set_format(volume.get_format());
	loaded.volume->set_max_size(volume.get_max_size());
	ZN_TEST_ASSERT(loaded.load(bytes) == OK);
	ZN_TEST_ASSERT(loaded.save() == bytes);
}

Variant make_random_metadata(RandomPCG &rng, const unsigned int depth = 0) {
	switch (rng.rand(depth < 3 ? 9 : 6)) {
		case 0:
			return rng.rand(2) == 0;
		case 1:
			return static_cast<int64_t>(rng.rand()) * rand_range(rng, -1000000, 1000000);
		case 2:
			return rng.rand(1000) / 7.0;
		case 3:
			return String("text ") + String::num_int64(rng.rand(1000)) + String::chr(0x20ac);
		case 4:
			return Vector3(rng.rand(100), -1.5, 0);
		case 5: {
			PackedByteArray bytes;
			bytes.resize(rng.rand(20));
			bytes.fill(rng.rand(256));
			return bytes;
		}
		case 6:
		case 7: {
			Dictionary dictionary;
			const unsigned int count = rng.rand(4);
			for (unsigned int i = 0; i < count; ++i) {
				dictionary[make_random_metadata(rng, 3)] = make_random_metadata(rng, depth + 1);
			}
			return dictionary;
		}
		default: {
			// Null can only be inside of something, otherwise it removes the metadata
			Array array;
			array.push_back(Variant());
			const unsigned int count = rng.rand(4);
			for (unsigned int i = 0; i < count; ++i) {
				array.push_back(make_random_metadata(rng, depth + 1));
			}
			return array;
		}
	}
}

// Sets depths and all channels that volumes can have
void fill_randomly(VolumeHolder &holder, RandomPCG &rng, const int extent) {
	Ref<godot::VoxelFormat> format;
	format.instantiate();
	for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		const VoxelFormat::DepthRange range =
				VoxelFormat::get_supported_depths(static_cast<VoxelBuffer::ChannelId>(channel));
		unsigned int depth = 0;
		// The range is in bytes
		do {
			depth = rng.rand(VoxelBuffer::DEPTH_COUNT);
		} while (!range.contains(1 << depth));
		format->set_channel_depth(
				static_cast<godot::VoxelBuffer::ChannelId>(channel), static_cast<godot::VoxelBuffer::Depth>(depth)
		);
	}
	holder.volume->set_format(format);
	holder.volume->set_origin(rand_vector3i(rng, -1000000, 1000000));

	// Far from the origin or close to it
	const Vector3i center = rng.rand(2) == 0 ? Vector3i() : rand_vector3i(rng, -500000000, 500000000);
	static const VoxelBuffer::ChannelId channels[] = { VoxelBuffer::CHANNEL_TYPE,	 VoxelBuffer::CHANNEL_COLOR,
													   VoxelBuffer::CHANNEL_INDICES, VoxelBuffer::CHANNEL_WEIGHTS,
													   VoxelBuffer::CHANNEL_DATA6,	 VoxelBuffer::CHANNEL_DATA7 };
	VoxelTool &tool = **holder.tool;
	const unsigned int edit_count = 5 + rng.rand(40);
	for (unsigned int i = 0; i < edit_count; ++i) {
		const Vector3i pos = center + rand_vector3i(rng, -extent, extent);
		// Values that don't fit into the channel are cut
		const uint64_t value = (static_cast<uint64_t>(rng.rand()) << 32) | rng.rand();
		tool.set_channel(channels[i % 6]);
		switch (rng.rand(4)) {
			case 0:
				tool.set_value(value);
				tool.do_box(pos, pos + rand_vector3i(rng, 0, 20));
				break;
			case 1:
				tool.set_voxel_metadata(pos, make_random_metadata(rng));
				break;
			default:
				tool.set_voxel(pos, value);
				break;
		}
	}
}

} // namespace

void test_volume_serializer_random_volumes() {
	RandomPCG rng;
	rng.seed(349);
	unsigned int negative_count = 0;
	unsigned int metadata_count = 0;
	// The same for all, so what was in it before must be gone
	VolumeHolder loaded;
	for (unsigned int i = 0; i < 40; ++i) {
		VolumeHolder holder;
		fill_randomly(holder, rng, 4 + rng.rand(40));
		const Bytes bytes = holder.save();
		ZN_TEST_ASSERT(bytes.size() > 0);
		loaded.volume->set_format(holder.volume->get_format());
		ZN_TEST_ASSERT(loaded.load(bytes) == OK);
		check_same_volumes(*holder.volume, *loaded.volume);
		check_valid_volume(loaded);
		ZN_TEST_ASSERT(loaded.save() == bytes);

		negative_count += holder.volume->get_used_box().position.x < 0 ? 1 : 0;
		for (const Vector3i bpos : get_block_positions(*holder.volume)) {
			VoxelBuffer block(VoxelBuffer::ALLOCATOR_DEFAULT);
			copy_block(*holder.volume, bpos, block);
			metadata_count += block.get_voxel_metadata().size();
		}
	}
	// Otherwise the test shows less than it should
	ZN_TEST_ASSERT(negative_count > 5);
	ZN_TEST_ASSERT(metadata_count > 100);

	// Empty, but with an origin
	VolumeHolder empty;
	const int min_int = std::numeric_limits<int32_t>::min();
	const int max_int = std::numeric_limits<int32_t>::max();
	empty.volume->set_origin(Vector3i(min_int, max_int, -1));
	loaded.volume->set_format(empty.volume->get_format());
	ZN_TEST_ASSERT(loaded.load(empty.save()) == OK);
	check_same_volumes(*empty.volume, *loaded.volume);
	ZN_TEST_ASSERT(loaded.volume->is_empty());
	ZN_TEST_ASSERT(loaded.volume->get_origin() == Vector3i(min_int, max_int, -1));

	// Only metadata
	VolumeHolder only_metadata;
	only_metadata.tool->set_voxel_metadata(Vector3i(-1, -17, 3), 5);
	ZN_TEST_ASSERT(loaded.load(only_metadata.save()) == OK);
	check_same_volumes(*only_metadata.volume, *loaded.volume);
	ZN_TEST_ASSERT(loaded.volume->is_empty());
	ZN_TEST_ASSERT(loaded.tool->get_voxel_metadata(Vector3i(-1, -17, 3)) == Variant(5));

	// Full blocks don't take more than some bytes each
	VolumeHolder full;
	full.tool->set_value(1);
	full.tool->do_box(Vector3i(-16, -16, -16), Vector3i(15, 15, 15));
	const Bytes full_bytes = full.save();
	ZN_TEST_ASSERT(full_bytes.size() < 200);
	ZN_TEST_ASSERT(loaded.load(full_bytes) == OK);
	check_same_volumes(*full.volume, *loaded.volume);

	// At the limits of what volumes can have
	for (const int sign : { -1, 1 }) {
		VolumeHolder far;
		const int coordinate = sign < 0 ? -constants::MAX_VOLUME_EXTENT : constants::MAX_VOLUME_EXTENT - 1;
		const Vector3i pos(coordinate, coordinate, coordinate);
		far.set_voxel(pos, VoxelBuffer::CHANNEL_TYPE, 7);
		ZN_TEST_ASSERT(far.volume->get_voxel_count() == 1);
		ZN_TEST_ASSERT(loaded.load(far.save()) == OK);
		check_same_volumes(*far.volume, *loaded.volume);
		loaded.tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(loaded.tool->get_voxel(pos) == 7);
	}
}

void test_volume_serializer_order_of_edits() {
	RandomPCG rng;
	rng.seed(1234);

	struct Edit {
		Vector3i pos;
		uint64_t type;
		uint64_t color;
		int metadata;
	};

	for (unsigned int run = 0; run < 10; ++run) {
		// Each position is there once
		StdVector<Edit> edits;
		for (int z = -2; z < 2; ++z) {
			for (int y = -2; y < 2; ++y) {
				for (int x = -2; x < 2; ++x) {
					const Vector3i pos = Vector3i(x, y, z) * 11 + rand_vector3i(rng, 0, 10);
					const int metadata = rng.rand(3) == 0 ? rand_range(rng, 1, 1000) : 0;
					edits.push_back({ pos, 1 + rng.rand(9), rng.rand(3), metadata });
				}
			}
		}
		// Uniform when it was filled at once, and not if each voxel was set
		const Vector3i full_block_pos(32, 0, 0);
		const Box3i full_block(full_block_pos, Vector3iUtil::create(BLOCK_SIZE));

		VolumeHolder a;
		for (const Edit &edit : edits) {
			a.set_voxel(edit.pos, VoxelBuffer::CHANNEL_TYPE, edit.type);
			a.set_voxel(edit.pos, VoxelBuffer::CHANNEL_COLOR, edit.color);
			if (edit.metadata != 0) {
				a.tool->set_voxel_metadata(edit.pos, edit.metadata);
			}
		}
		a.tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
		a.tool->set_value(3);
		a.tool->do_box(full_block.position, full_block.position + full_block.size - Vector3i(1, 1, 1));
		const Bytes bytes = a.save();

		for (unsigned int i = edits.size() - 1; i > 0; --i) {
			std::swap(edits[i], edits[rng.rand(i + 1)]);
		}
		VolumeHolder b;
		// First something else, which is then replaced or removed
		b.tool->set_value(9);
		b.tool->do_box(Vector3i(-60, -30, -30), Vector3i(20, 30, 30));
		b.tool->set_channel(VoxelBuffer::CHANNEL_COLOR);
		b.tool->do_box(Vector3i(-10, -10, -10), Vector3i(5, 5, 5));
		for (unsigned int i = 0; i < 20; ++i) {
			b.tool->set_voxel_metadata(rand_vector3i(rng, -25, 20), "wrong");
		}
		for (const Edit &edit : edits) {
			b.tool->set_voxel_metadata(edit.pos, Array());
		}
		for (const VoxelBuffer::ChannelId channel : { VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::CHANNEL_COLOR }) {
			b.tool->set_channel(channel);
			b.tool->set_value(0);
			if (run % 2 == 0) {
				b.tool->do_box(Vector3i(-60, -30, -30), Vector3i(20, 30, 30));
			}
		}
		for (const Vector3i bpos : get_block_positions(*b.volume)) {
			StdVector<Vector3i> metadata_positions;
			VoxelBuffer block(VoxelBuffer::ALLOCATOR_DEFAULT);
			copy_block(*b.volume, bpos, block);
			block.for_each_voxel_metadata_in_area(
					Box3i(Vector3i(), block.get_size()),
					[&metadata_positions, bpos](const Vector3i rpos, const VoxelMetadata &) {
						metadata_positions.push_back(bpos * BLOCK_SIZE + rpos);
					}
			);
			for (const Vector3i pos : metadata_positions) {
				b.tool->set_voxel_metadata(pos, Variant());
			}
		}
		if (run % 2 != 0) {
			// Here the blocks with metadata were never empty
			for (const VoxelBuffer::ChannelId channel : { VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::CHANNEL_COLOR }) {
				b.tool->set_channel(channel);
				b.tool->do_box(Vector3i(-60, -30, -30), Vector3i(20, 30, 30));
			}
		}
		ZN_TEST_ASSERT(b.volume->get_used_box().is_empty());
		full_block.for_each_cell([&b](const Vector3i pos) { b.set_voxel(pos, VoxelBuffer::CHANNEL_TYPE, 3); });
		for (const Edit &edit : edits) {
			if (edit.metadata != 0) {
				b.tool->set_voxel_metadata(edit.pos, edit.metadata);
			}
			b.set_voxel(edit.pos, VoxelBuffer::CHANNEL_TYPE, 10);
			b.set_voxel(edit.pos, VoxelBuffer::CHANNEL_COLOR, edit.color);
			b.set_voxel(edit.pos, VoxelBuffer::CHANNEL_TYPE, edit.type);
		}
		const std::shared_ptr<VoxelBuffer> full_voxels =
				b.volume->get_storage().try_get_block_voxels(Vector3i(2, 0, 0));
		ZN_TEST_ASSERT(full_voxels != nullptr);
		full_voxels->decompress_channel(VoxelBuffer::CHANNEL_TYPE);
		full_voxels->decompress_channel(VoxelBuffer::CHANNEL_DATA7);

		ZN_TEST_ASSERT(b.save() == bytes);
		// Saving changes nothing
		ZN_TEST_ASSERT(
				full_voxels->get_channel_compression(VoxelBuffer::CHANNEL_TYPE) == VoxelBuffer::COMPRESSION_NONE
		);
		ZN_TEST_ASSERT(b.save() == bytes);

		// One other voxel or metadata gives other bytes
		b.set_voxel(edits[0].pos, VoxelBuffer::CHANNEL_TYPE, 11);
		ZN_TEST_ASSERT(b.save() != bytes);
		b.set_voxel(edits[0].pos, VoxelBuffer::CHANNEL_TYPE, edits[0].type);
		ZN_TEST_ASSERT(b.save() == bytes);
		b.tool->set_voxel_metadata(edits[0].pos, 1001);
		ZN_TEST_ASSERT(b.save() != bytes);
	}
}

void test_volume_serializer_light() {
	VolumeHolder dark;
	dark.tool->set_value(1);
	dark.tool->do_box(Vector3i(-3, -3, -3), Vector3i(3, 3, 3));
	const Bytes bytes = dark.save();

	VolumeHolder lit;
	Ref<godot::VoxelFormat> format;
	format.instantiate();
	format->set_channel_depth(godot::VoxelBuffer::CHANNEL_DATA5, godot::VoxelBuffer::DEPTH_16_BIT);
	lit.volume->set_format(format);
	lit.tool->set_value(1);
	lit.tool->do_box(Vector3i(-3, -3, -3), Vector3i(3, 3, 3));
	lit.tool->set_channel(light::CHANNEL);
	lit.tool->set_value(0xf123);
	lit.tool->do_box(Vector3i(-2, -2, -2), Vector3i(2, 2, 2));
	ZN_TEST_ASSERT(lit.tool->get_voxel(Vector3i(1, 1, 1)) == 0xf123);
	// Not the light, and not that it is colored
	ZN_TEST_ASSERT(lit.save() == bytes);
	// Saving doesn't remove it from the volume
	ZN_TEST_ASSERT(lit.tool->get_voxel(Vector3i(1, 1, 1)) == 0xf123);

	ZN_TEST_ASSERT(lit.load(bytes) == OK);
	check_valid_volume(lit);
	ZN_TEST_ASSERT(lit.tool->get_voxel(Vector3i(1, 1, 1)) == 0);
	ZN_TEST_ASSERT(lit.volume->get_voxel_count() == 7 * 7 * 7);
	lit.tool->set_voxel(Vector3i(1, 1, 1), 0xf123);
	ZN_TEST_ASSERT(lit.tool->get_voxel(Vector3i(1, 1, 1)) == 0xf123);

	// Data that has something in this channel anyway
	Bytes blocks = get_decompressed_blocks(bytes);
	// Position, size, version, block size, and the channels before, of which only the type is not uniform
	const unsigned int light_offset = 16 + 7 + (1 + 4096 * 2) + (1 + 2) + (1 + 1) + (1 + 2) + (1 + 2) + 1;
	ZN_TEST_ASSERT(blocks[light_offset - 1] == VoxelBuffer::COMPRESSION_UNIFORM);
	ZN_TEST_ASSERT(blocks[light_offset] == 0);
	blocks[light_offset] = 0xff;
	VolumeHolder loaded;
	ZN_TEST_ASSERT(loaded.load(join(get_header(bytes), blocks)) == OK);
	check_same_volumes(*dark.volume, *loaded.volume);
}

void test_volume_serializer_cut_data() {
	RandomPCG rng;
	rng.seed(77);
	VolumeHolder holder;
	holder.set_voxel(Vector3i(-3, 4, 5), VoxelBuffer::CHANNEL_TYPE, 300);
	holder.set_voxel(Vector3i(20, 4, 5), VoxelBuffer::CHANNEL_COLOR, 3);
	holder.tool->set_voxel_metadata(Vector3i(20, 4, 5), make_random_metadata(rng, 2));
	holder.volume->set_origin(Vector3i(1, 2, 3));
	const Bytes bytes = holder.save();

	VolumeHolder target;
	target.set_voxel(Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE, 2);
	target.volume->set_origin(Vector3i(7, 8, 9));
	const Bytes target_bytes = target.save();

	ScopedErrorSilencer error_silencer;
	for (unsigned int size = 0; size < bytes.size(); ++size) {
		const Error expected_error = size < DEPTHS_OFFSET ? ERR_FILE_UNRECOGNIZED : ERR_FILE_CORRUPT;
		const Bytes cut(bytes.begin(), bytes.begin() + size);
		ZN_TEST_ASSERT(target.load(cut) == expected_error);
		// Also if the checksum fits to what is left. Only then the other checks have something to do.
		ZN_TEST_ASSERT(target.load(with_checksum(cut)) == expected_error || size == bytes.size() - CHECKSUM_SIZE);
		if (size == bytes.size() - CHECKSUM_SIZE) {
			check_same_volumes(*target.volume, *holder.volume);
			ZN_TEST_ASSERT(target.load(target_bytes) == OK);
		}
		ZN_TEST_ASSERT(target.volume->get_origin() == Vector3i(7, 8, 9));
		ZN_TEST_ASSERT(target.volume->get_voxel_count() == 1);
	}

	// The blocks are cut before they are compressed
	const Bytes header = get_header(bytes);
	const Bytes blocks = get_decompressed_blocks(bytes);
	for (unsigned int size = 0; size < blocks.size(); size += (size > 60 && size < 8000 ? 97 : 1)) {
		ZN_TEST_ASSERT(target.load(join(header, Bytes(blocks.begin(), blocks.begin() + size))) == ERR_FILE_CORRUPT);
	}
	ZN_TEST_ASSERT(target.save() == target_bytes);
	// More than there should be
	Bytes long_blocks = blocks;
	long_blocks.push_back(0);
	ZN_TEST_ASSERT(target.load(join(header, long_blocks)) == ERR_FILE_CORRUPT);
	Bytes long_bytes = bytes;
	long_bytes.push_back(0);
	ZN_TEST_ASSERT(target.load(long_bytes) == ERR_FILE_CORRUPT);

	// An empty volume with something after the header
	VolumeHolder empty;
	Bytes empty_bytes = without_checksum(empty.save());
	empty_bytes.push_back(0);
	ZN_TEST_ASSERT(target.load(with_checksum(empty_bytes)) == ERR_FILE_CORRUPT);
	ZN_TEST_ASSERT(target.save() == target_bytes);
	ZN_TEST_ASSERT(target.load(join(header, blocks)) == OK);
	check_same_volumes(*target.volume, *holder.volume);
}

void test_volume_serializer_random_damage() {
	RandomPCG rng;
	rng.seed(4321);
	VolumeHolder holder;
	for (unsigned int i = 0; i < 12; ++i) {
		const Vector3i pos = rand_vector3i(rng, -12, 12);
		holder.set_voxel(pos, VoxelBuffer::CHANNEL_TYPE, 1 + rng.rand(300));
		holder.tool->set_voxel_metadata(pos + Vector3i(1, 0, 0), make_random_metadata(rng));
	}
	const Bytes bytes = holder.save();

	VolumeHolder target;
	target.volume->set_max_size(64);
	target.set_voxel(Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE, 2);
	target.volume->set_origin(Vector3i(7, 8, 9));
	const Bytes target_bytes = target.save();

	ScopedErrorSilencer error_silencer;

	// The checksum notices every change of one byte
	for (unsigned int i = 0; i < bytes.size(); ++i) {
		Bytes damaged = bytes;
		damaged[i] ^= 1 + rng.rand(255);
		ZN_TEST_ASSERT(target.load(damaged) != OK);
	}
	ZN_TEST_ASSERT(target.save() == target_bytes);

	struct Counts {
		unsigned int errors = 0;
		unsigned int valid = 0;
	};
	struct L {
		static void check(VolumeHolder &target, const Bytes &target_bytes, const Bytes &damaged, Counts &counts) {
			if (target.load(damaged) != OK) {
				++counts.errors;
				ZN_TEST_ASSERT(target.volume->get_voxel_count() == 1);
				ZN_TEST_ASSERT(target.volume->get_origin() == Vector3i(7, 8, 9));
				if (counts.errors % 16 == 0) {
					ZN_TEST_ASSERT(target.save() == target_bytes);
				}
				return;
			}
			++counts.valid;
			check_valid_volume(target);
			ZN_TEST_ASSERT(target.load(target_bytes) == OK);
		}
		static void damage(Bytes &data, RandomPCG &rng, const unsigned int begin, const unsigned int end) {
			const unsigned int pos = begin + rng.rand(end - begin);
			switch (rng.rand(6)) {
				case 0:
					data.erase(data.begin() + pos);
					break;
				case 1:
					data.insert(data.begin() + pos, rng.rand(256));
					break;
				case 2:
					// Close to the value it had, for sizes and counts
					data[pos] += rng.rand(2) == 0 ? 1 : 255;
					break;
				case 3:
					data[pos] = rng.rand(2) == 0 ? 0 : 255;
					break;
				default:
					data[pos] = rng.rand(256);
					break;
			}
		}
	};

	// Changes behind the checksum
	Counts counts;
	const Bytes content = without_checksum(bytes);
	for (unsigned int i = 0; i < 4000; ++i) {
		Bytes damaged = content;
		const unsigned int change_count = 1 + rng.rand(3);
		for (unsigned int j = 0; j < change_count; ++j) {
			// Half of them in the header
			L::damage(damaged, rng, DEPTHS_OFFSET, rng.rand(2) == 0 ? HEADER_SIZE + 5 : damaged.size());
		}
		L::check(target, target_bytes, with_checksum(damaged), counts);
	}
	ZN_TEST_ASSERT(counts.errors > 1000);
	ZN_TEST_ASSERT(counts.valid > 100);

	// Changes behind the compression, which would refuse most of them
	const Bytes header = get_header(bytes);
	const Bytes blocks = get_decompressed_blocks(bytes);
	StdVector<unsigned int> block_offsets;
	for (unsigned int offset = 0; offset < blocks.size();) {
		block_offsets.push_back(offset);
		MemoryReader reader(to_span_const(blocks), ENDIANNESS_LITTLE_ENDIAN);
		reader.pos = offset + 12;
		offset += 16 + reader.get_32();
	}
	block_offsets.push_back(blocks.size());
	ZN_TEST_ASSERT(block_offsets.size() > 5);
	counts = Counts();
	for (unsigned int i = 0; i < 4000; ++i) {
		Bytes damaged = blocks;
		const unsigned int change_count = 1 + rng.rand(3);
		for (unsigned int j = 0; j < change_count; ++j) {
			// Most bytes are voxels, which can have any value. Everything else is close to the borders of blocks.
			const unsigned int border = block_offsets[rng.rand(block_offsets.size())];
			const unsigned int distance = rng.rand(4) == 0 ? 300 : 30;
			const unsigned int begin = border > distance ? border - distance : 0;
			const unsigned int end = math::min<unsigned int>(border + distance, damaged.size());
			L::damage(damaged, rng, math::min(begin, end - 1), end);
		}
		L::check(target, target_bytes, join(header, damaged), counts);
	}
	ZN_TEST_ASSERT(counts.errors > 1000);
	ZN_TEST_ASSERT(counts.valid > 100);
	ZN_TEST_ASSERT(target.save() == target_bytes);
}

void test_volume_serializer_invalid_header() {
	VolumeHolder target;
	target.set_voxel(Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE, 2);
	const Bytes target_bytes = target.save();
	const Bytes valid_bytes = make_volume({ RawBlock() });
	VolumeHolder loaded;
	ZN_TEST_ASSERT(loaded.load(valid_bytes) == OK);
	ZN_TEST_ASSERT(loaded.volume->get_voxel_count() == 4096);
	// What the tests write by hand is the same as what is saved
	ZN_TEST_ASSERT(loaded.save() == valid_bytes);

	ScopedErrorSilencer error_silencer;
	const Bytes content = without_checksum(valid_bytes);
	struct L {
		static Error load(VolumeHolder &volume, Bytes bytes, const unsigned int offset, const uint8_t value) {
			bytes[offset] = value;
			return volume.load(with_checksum(bytes));
		}
	};
	ZN_TEST_ASSERT(L::load(target, content, 0, 'v') == ERR_FILE_UNRECOGNIZED);
	ZN_TEST_ASSERT(L::load(target, content, 3, 'X') == ERR_FILE_UNRECOGNIZED);
	ZN_TEST_ASSERT(L::load(target, content, VERSION_OFFSET, 0) == ERR_FILE_UNRECOGNIZED);
	ZN_TEST_ASSERT(L::load(target, content, VERSION_OFFSET, 2) == ERR_FILE_UNRECOGNIZED);
	for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		const unsigned int offset = DEPTHS_OFFSET + channel;
		ZN_TEST_ASSERT(L::load(target, content, offset, 4) == ERR_FILE_CORRUPT);
		ZN_TEST_ASSERT(L::load(target, content, offset, 255) == ERR_FILE_CORRUPT);
		// No conversion, also if the values would fit
		ZN_TEST_ASSERT(L::load(target, content, offset, 3) == ERR_INVALID_PARAMETER);
		ZN_TEST_ASSERT(L::load(target, content, offset, content[offset] == 0 ? 1 : 0) == ERR_INVALID_PARAMETER);
	}

	// Number of blocks: there is one
	for (const unsigned int block_count : { 0, 2, 1000 }) {
		Bytes bytes = content;
		set_32(bytes, BLOCK_COUNT_OFFSET, block_count);
		ZN_TEST_ASSERT(target.load(with_checksum(bytes)) == ERR_FILE_CORRUPT);
	}
	for (const uint32_t block_count : { 17u * 17u * 17u + 1u, 0x80000000u, 0xffffffffu }) {
		Bytes bytes = content;
		set_32(bytes, BLOCK_COUNT_OFFSET, block_count);
		ZN_TEST_ASSERT(target.load(with_checksum(bytes)) == ERR_PARAMETER_RANGE_ERROR);
	}

	// Compression
	const Bytes blocks = get_decompressed_blocks(valid_bytes);
	const Bytes header = get_header(valid_bytes);
	for (unsigned int i = 0; i < CompressedData::COMPRESSION_COUNT; ++i) {
		const CompressedData::Compression compression = static_cast<CompressedData::Compression>(i);
		const Error expected = compression == CompressedData::COMPRESSION_LZ4 ? OK : ERR_FILE_CORRUPT;
		VolumeHolder other;
		ZN_TEST_ASSERT(other.load(join(header, blocks, compression)) == expected);
	}
	ZN_TEST_ASSERT(L::load(target, content, HEADER_SIZE, CompressedData::COMPRESSION_COUNT) == ERR_FILE_CORRUPT);
	// Decompressed size
	for (const uint32_t size : { 0u, 1u, static_cast<uint32_t>(blocks.size() - 1), 0x7fffffffu, 0xffffffffu }) {
		Bytes bytes = content;
		set_32(bytes, HEADER_SIZE + 1, size);
		ZN_TEST_ASSERT(target.load(with_checksum(bytes)) == ERR_FILE_CORRUPT);
	}
	ZN_TEST_ASSERT(target.save() == target_bytes);

	// The origin can have any value
	Bytes bytes = content;
	for (unsigned int i = ORIGIN_OFFSET; i < BLOCK_COUNT_OFFSET; ++i) {
		bytes[i] = 0xff;
	}
	ZN_TEST_ASSERT(target.load(with_checksum(bytes)) == OK);
	ZN_TEST_ASSERT(target.volume->get_origin() == Vector3i(-1, -1, -1));
}

void test_volume_serializer_invalid_blocks() {
	VolumeHolder target;
	target.set_voxel(Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE, 2);
	const Bytes target_bytes = target.save();

	ScopedErrorSilencer error_silencer;

	const Error corrupt = ERR_FILE_CORRUPT;
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.version = 2; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.version = 3; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.version = 5; }) == corrupt);
	for (unsigned int axis = 0; axis < 3; ++axis) {
		for (const int size : { 0, 1, 8, 15, 17, 32, 65535 }) {
			ZN_TEST_ASSERT(load_changed(target, [axis, size](RawBlock &b) { b.size[axis] = size; }) == corrupt);
		}
	}
	for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		ZN_TEST_ASSERT(load_changed(target, [channel](RawBlock &b) {
						   b.depths[channel] = VoxelBuffer::DEPTH_64_BIT;
					   }) == corrupt);
	}
	// Says that there are 4096 values
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.compression = 0; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.compression = 2; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.metadata_size_error = -1; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.metadata_size_error = 1; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.metadata_size_error = -100000; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.end = 0x900df00e; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.extra_bytes = 1; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.size_error = 1; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.size_error = -1; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.size_error = -1000; }) == corrupt);
	ZN_TEST_ASSERT(load_changed(target, [](RawBlock &b) { b.size_error = 0x7fffffff; }) == corrupt);

	// The block serializer would convert this one
	RawBlock old_version;
	old_version.version = 3;
	ZN_TEST_ASSERT(target.load(make_volume({ old_version })) == corrupt);

	// Two channels have each other's depth, so the size is right. The color is also the format of a uniform channel,
	// for code that expects one at its position.
	RawBlock swapped_depths;
	swapped_depths.color = 1;
	ZN_TEST_ASSERT(swapped_depths.depths[VoxelBuffer::CHANNEL_SDF] == VoxelBuffer::DEPTH_16_BIT);
	ZN_TEST_ASSERT(swapped_depths.depths[VoxelBuffer::CHANNEL_COLOR] == VoxelBuffer::DEPTH_8_BIT);
	swapped_depths.depths[VoxelBuffer::CHANNEL_SDF] = VoxelBuffer::DEPTH_8_BIT;
	swapped_depths.depths[VoxelBuffer::CHANNEL_COLOR] = VoxelBuffer::DEPTH_16_BIT;
	ZN_TEST_ASSERT(target.load(make_volume({ swapped_depths })) == corrupt);

	// Only air. With metadata it is fine, without it volumes don't keep such blocks.
	RawBlock air;
	air.type = 0;
	ZN_TEST_ASSERT(target.load(make_volume({ air })) == corrupt);
	// An invalid block after valid ones
	ZN_TEST_ASSERT(target.load(make_volume({ block_at(Vector3i(-1, 0, 0)), air })) == corrupt);

	// Order, which is by x, then y, then z
	ZN_TEST_ASSERT(target.load(make_volume({ block_at(Vector3i(0, 0, 0)), block_at(Vector3i(0, 0, 0)) })) == corrupt);
	ZN_TEST_ASSERT(target.load(make_volume({ block_at(Vector3i(0, 0, 1)), block_at(Vector3i(0, 0, 0)) })) == corrupt);
	ZN_TEST_ASSERT(target.load(make_volume({ block_at(Vector3i(1, 0, 0)), block_at(Vector3i(0, 1, 1)) })) == corrupt);

	// Outside of what volumes can have
	const int limit = constants::MAX_VOLUME_EXTENT / BLOCK_SIZE + 1;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		for (const int coordinate :
			 { limit, -limit - 1, std::numeric_limits<int>::min(), std::numeric_limits<int>::max() }) {
			Vector3i position;
			position[axis] = coordinate;
			ZN_TEST_ASSERT(target.load(make_volume({ block_at(position) })) == corrupt);
		}
		// This block is partly outside
		Vector3i position;
		position[axis] = -limit;
		ZN_TEST_ASSERT(target.load(make_volume({ block_at(position) })) == corrupt);
	}
	ZN_TEST_ASSERT(target.save() == target_bytes);

	air.add_metadata(Vector3i(15, 0, 0), METADATA_VARIANT, encode(5));
	ZN_TEST_ASSERT(target.load(make_volume({ air })) == OK);
	ZN_TEST_ASSERT(target.volume->get_used_box() == Box3i(Vector3i(15, 0, 0), Vector3i(1, 1, 1)));
	ZN_TEST_ASSERT(
			target.load(make_volume(
					{ block_at(Vector3i(0, 0, 1)), block_at(Vector3i(0, 1, 0)), block_at(Vector3i(1, 0, 0)) }
			)) == OK
	);
	ZN_TEST_ASSERT(target.volume->get_voxel_count() == 3 * 4096);
	check_valid_volume(target);
}

void test_volume_serializer_invalid_metadata() {
	VolumeHolder target;
	target.set_voxel(Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE, 2);
	const Bytes target_bytes = target.save();

	const Vector3i meta_pos(1, 2, 3);
	struct L {
		// Arrays inside of each other. The innermost one is the given value, which counts too.
		static Variant nest(const unsigned int depth, const Variant &innermost) {
			Variant nested = innermost;
			for (unsigned int i = 1; i < depth; ++i) {
				Array outer;
				outer.push_back(nested);
				nested = outer;
			}
			return nested;
		}
	};

	VoxelVolume *object = target.volume;
	Array array_with_object;
	array_with_object.push_back(object);
	Dictionary dictionary_with_object;
	dictionary_with_object["a"] = array_with_object;
	Dictionary dictionary_with_object_key;
	dictionary_with_object_key[object] = 1;
	Array typed_array;
	typed_array.set_typed(Variant::OBJECT, StringName("Node"), Variant());
	Dictionary typed_key;
	typed_key.set_typed(Variant::OBJECT, StringName("Node"), Variant(), Variant::INT, StringName(), Variant());
	Dictionary typed_value;
	typed_value.set_typed(Variant::INT, StringName(), Variant(), Variant::OBJECT, StringName("Node"), Variant());

	const Variant refused[] = {
		Variant(object),
		array_with_object,
		dictionary_with_object,
		dictionary_with_object_key,
		Variant(Callable(object, StringName("clear"))),
		Variant(Signal(object, StringName("changed"))),
		Variant(RID()),
		typed_array,
		typed_key,
		typed_value,
		L::nest(101, Array()),
		L::nest(101, Dictionary()),
	};
	{
		ScopedErrorSilencer error_silencer;
		unsigned int i = 0;
		for (const Variant &v : refused) {
			ZN_TEST_ASSERT_MSG(
					target.load(make_volume_with_metadata(v)) == ERR_UNAUTHORIZED, format("Loading of value {}", i)
			);
			VolumeHolder holder;
			holder.tool->set_voxel_metadata(meta_pos, v);
			ZN_TEST_ASSERT_MSG(holder.save().empty(), format("Saving of value {}", i));
			++i;
		}

		// An object with all of its properties. The engine refuses to decode it.
		Bytes encoded_object;
		append_32(encoded_object, Variant::OBJECT);
		append_32(encoded_object, 4);
		for (const char c : { 'N', 'o', 'd', 'e' }) {
			encoded_object.push_back(c);
		}
		append_32(encoded_object, 0);
		RawBlock object_block;
		object_block.add_metadata(meta_pos, METADATA_VARIANT, encoded_object);
		ZN_TEST_ASSERT(target.load(make_volume({ object_block })) == ERR_FILE_CORRUPT);

		// Variant that is cut, a type that doesn't exist, and positions outside of the block
		Bytes cut_variant = encode("abcdefgh");
		cut_variant.pop_back();
		cut_variant.pop_back();
		cut_variant.pop_back();
		cut_variant.pop_back();
		RawBlock cut_block;
		cut_block.add_metadata(meta_pos, METADATA_VARIANT, cut_variant);
		ZN_TEST_ASSERT(target.load(make_volume({ cut_block })) == ERR_FILE_CORRUPT);
		RawBlock unknown_type_block;
		unknown_type_block.add_metadata(meta_pos, METADATA_VARIANT + 1, encode(5));
		ZN_TEST_ASSERT(target.load(make_volume({ unknown_type_block })) == ERR_FILE_CORRUPT);
		for (unsigned int axis = 0; axis < 3; ++axis) {
			Vector3i pos = meta_pos;
			pos[axis] = BLOCK_SIZE;
			RawBlock outside_block;
			outside_block.add_metadata(pos, METADATA_VARIANT, encode(5));
			ZN_TEST_ASSERT(target.load(make_volume({ outside_block })) == ERR_FILE_CORRUPT);
		}

		// The same position twice
		RawBlock twice_block;
		twice_block.add_metadata(meta_pos, METADATA_VARIANT, encode(5));
		twice_block.add_metadata(Vector3i(2, 2, 2), METADATA_VARIANT, encode(5));
		twice_block.add_metadata(meta_pos, METADATA_VARIANT, encode(6));
		ZN_TEST_ASSERT(target.load(make_volume({ twice_block })) == ERR_FILE_CORRUPT);

		// More metadata than voxels
		RawBlock many_block;
		for (unsigned int i2 = 0; i2 < 5000; ++i2) {
			many_block.add_metadata(meta_pos, METADATA_U64, Bytes(8));
		}
		ZN_TEST_ASSERT(target.load(make_volume({ many_block })) == ERR_FILE_CORRUPT);
		// The block serializer already stops there, and not only the check for positions that are there twice
		Bytes many_bytes;
		many_block.write(many_bytes);
		VoxelBuffer many_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		bool metadata_complete = true;
		ZN_TEST_ASSERT(
				BlockSerializer::deserialize(to_span_const(many_bytes).sub(16), many_voxels, &metadata_complete)
		);
		ZN_TEST_ASSERT(!metadata_complete);
		ZN_TEST_ASSERT(many_voxels.get_voxel_metadata().size() <= 4096);

		// Metadata of the whole block, which volumes don't have
		RawBlock block_metadata_block;
		block_metadata_block.metadata = Bytes(9);
		block_metadata_block.metadata[0] = METADATA_U64;
		ZN_TEST_ASSERT(target.load(make_volume({ block_metadata_block })) == ERR_FILE_CORRUPT);
	}
	ZN_TEST_ASSERT(target.save() == target_bytes);

	// These are fine
	Array null_array;
	null_array.push_back(Variant(static_cast<Object *>(nullptr)));
	Array typed_strings;
	typed_strings.set_typed(Variant::STRING, StringName(), Variant());
	typed_strings.push_back("a");
	for (const Variant &v :
		 { Variant(null_array), Variant(typed_strings), L::nest(100, Array()), L::nest(100, Dictionary()) }) {
		VolumeHolder holder;
		holder.tool->set_voxel_metadata(meta_pos, v);
		const Bytes bytes = holder.save();
		ZN_TEST_ASSERT(!bytes.empty());
		ZN_TEST_ASSERT(target.load(bytes) == OK);
		ZN_TEST_ASSERT(encode(target.tool->get_voxel_metadata(meta_pos)) == encode(v));
		ZN_TEST_ASSERT(target.load(make_volume_with_metadata(v)) == OK);
		check_valid_volume(target);
	}

	// An array that has itself
	Array cyclic;
	cyclic.push_back(cyclic);
	VolumeHolder cyclic_holder;
	cyclic_holder.tool->set_voxel_metadata(meta_pos, cyclic);
	{
		ScopedErrorSilencer error_silencer;
		ZN_TEST_ASSERT(cyclic_holder.save().empty());
	}
	cyclic.clear();
}

void test_volume_serializer_limits() {
	VolumeHolder target;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		// 20 voxels long, from one block into the next
		Vector3i begin;
		Vector3i end;
		begin[axis] = 5;
		end[axis] = 24;
		VolumeHolder holder;
		holder.tool->set_value(1);
		holder.tool->do_box(begin, end);
		const Bytes bytes = holder.save();
		target.volume->set_max_size(20);
		ZN_TEST_ASSERT(target.load(bytes) == OK);
		target.volume->clear();
		target.volume->set_max_size(19);
		{
			ScopedErrorSilencer error_silencer;
			ZN_TEST_ASSERT(target.load(bytes) == ERR_PARAMETER_RANGE_ERROR);
		}
		ZN_TEST_ASSERT(target.volume->get_used_box().is_empty());
	}

	// As many blocks as the maximum size allows: a cube of 18 voxels that starts at the last voxel of a block
	VolumeHolder cube;
	cube.volume->set_max_size(18);
	cube.tool->set_value(1);
	cube.tool->do_box(Vector3i(-1, -1, -1), Vector3i(16, 16, 16));
	ZN_TEST_ASSERT(cube.volume->get_storage().get_block_count() == 27);
	target.volume->set_max_size(18);
	ZN_TEST_ASSERT(target.load(cube.save()) == OK);
	check_same_volumes(*cube.volume, *target.volume);

	// Metadata of 16 MiB in all blocks together. Each has the type of the block's own metadata, then for each voxel a
	// position, a type, the type and size of the array.
	VolumeHolder metadata_holder;
	const uint32_t max_metadata_size = 16 * 1024 * 1024;
	const uint32_t half_size = max_metadata_size / 2 - 1 - (6 + 1 + 4 + 4);
	PackedByteArray half;
	half.resize(half_size);
	half.fill(1);
	metadata_holder.tool->set_voxel_metadata(Vector3i(0, 0, 0), half);
	metadata_holder.tool->set_voxel_metadata(Vector3i(16, 0, 0), half);
	const Bytes metadata_bytes = metadata_holder.save();
	ZN_TEST_ASSERT(!metadata_bytes.empty());
	target.volume->set_max_size(256);
	ZN_TEST_ASSERT(target.load(metadata_bytes) == OK);
	check_same_volumes(*metadata_holder.volume, *target.volume);

	ScopedErrorSilencer error_silencer;
	half.resize(half_size + 4);
	metadata_holder.tool->set_voxel_metadata(Vector3i(16, 0, 0), half);
	ZN_TEST_ASSERT(metadata_holder.save().empty());
	// The same by hand
	RawBlock block_0;
	block_0.type = 0;
	block_0.add_metadata(Vector3i(), METADATA_VARIANT, encode(half));
	RawBlock block_1 = block_0;
	block_1.position.x = 1;
	ZN_TEST_ASSERT(target.load(make_volume({ block_0, block_1 })) == ERR_FILE_CORRUPT);

	ZN_TEST_ASSERT(target.save() == metadata_bytes);
}

void test_volume_serializer_version_1() {
	// Saved with version 1. This must never change: later versions have to load it too.
	// clang-format off
	static const uint8_t data[] = {
		0x56, 0x58, 0x56, 0x4f, 0x01, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x9c, 0xff, 0xff,
		0xff, 0xc8, 0x00, 0x00, 0x00, 0x70, 0x11, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x81, 0x50,
		0x00, 0x00, 0x53, 0xff, 0xff, 0xff, 0xff, 0x00, 0x01, 0x00, 0x72, 0x1d, 0x20, 0x00, 0x00, 0x04,
		0x10, 0x00, 0x02, 0x00, 0x03, 0x14, 0x00, 0x0f, 0x02, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xd0, 0x2f, 0x34, 0x12, 0xde, 0x07, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xd0, 0x0f,
		0x02, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0x3b, 0xc1, 0x11, 0xff, 0x7f, 0x01, 0x00, 0x11, 0x10, 0x32, 0x11, 0x0f, 0x00, 0x01,
		0x02, 0x00, 0x48, 0x0d, 0xf0, 0x0d, 0x90, 0x53, 0x10, 0x2f, 0x44, 0x30, 0x2d, 0x20, 0xff, 0xff,
		0xff, 0xff, 0xff, 0xff, 0x01, 0x18, 0x01, 0x1d, 0x06, 0x0f, 0x02, 0x00, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0xff, 0xff, 0xff, 0xf5, 0x3f, 0x11, 0xff, 0x7f, 0xf2, 0x19, 0xff, 0xff, 0xff, 0xf3,
		0x1f, 0xab, 0x04, 0x04, 0xff, 0xff, 0xff, 0xf3, 0x0f, 0x02, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0xee, 0x08, 0x2c, 0x30, 0x12, 0x24, 0x07, 0x08, 0x63, 0x02, 0x00, 0x03, 0x00, 0x20,
		0x1b, 0x1c, 0x2a, 0x13, 0x04, 0x08, 0x00, 0x11, 0x61, 0x19, 0x00, 0xa0, 0x00, 0x00, 0x07, 0x00,
		0x00, 0x00, 0x0d, 0xf0, 0x0d, 0x90, 0x5f, 0xa2, 0x14, 0x99,
	};
	// clang-format on
	const Bytes bytes(data, data + sizeof(data));

	Dictionary dictionary;
	dictionary["a"] = 7;
	VolumeHolder loaded;
	ZN_TEST_ASSERT(loaded.load(bytes) == OK);
	ZN_TEST_ASSERT(loaded.volume->get_origin() == Vector3i(-100, 200, 70000));
	ZN_TEST_ASSERT(loaded.volume->get_voxel_count() == 3);
	ZN_TEST_ASSERT(loaded.volume->get_used_box() == Box3i(Vector3i(-1, 2, 3), Vector3i(2, 1, 2)));
	ZN_TEST_ASSERT(loaded.volume->get_storage().get_block_count() == 2);
	loaded.tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(loaded.tool->get_voxel(Vector3i(-1, 2, 3)) == 0x1234);
	ZN_TEST_ASSERT(loaded.tool->get_voxel(Vector3i(0, 2, 3)) == 1);
	ZN_TEST_ASSERT(loaded.tool->get_voxel(Vector3i(0, 2, 4)) == 0);
	loaded.tool->set_channel(VoxelBuffer::CHANNEL_COLOR);
	ZN_TEST_ASSERT(loaded.tool->get_voxel(Vector3i(0, 2, 4)) == 0xab);
	ZN_TEST_ASSERT(loaded.tool->get_voxel_metadata(Vector3i(0, 2, 3)) == Variant(dictionary));

	// If this changes, `FORMAT_VERSION` has to change too
	VolumeHolder holder;
	holder.set_voxel(Vector3i(-1, 2, 3), VoxelBuffer::CHANNEL_TYPE, 0x1234);
	holder.set_voxel(Vector3i(0, 2, 3), VoxelBuffer::CHANNEL_TYPE, 1);
	holder.set_voxel(Vector3i(0, 2, 4), VoxelBuffer::CHANNEL_COLOR, 0xab);
	holder.tool->set_voxel_metadata(Vector3i(0, 2, 3), dictionary);
	holder.volume->set_origin(Vector3i(-100, 200, 70000));
	check_same_volumes(*holder.volume, *loaded.volume);
	const Bytes saved = holder.save();
	ZN_TEST_ASSERT(get_header(saved) == get_header(bytes));
	// Another version of LZ4 could compress in another way
	ZN_TEST_ASSERT(get_decompressed_blocks(saved) == get_decompressed_blocks(bytes));
}

} // namespace zylann::voxel::tests
