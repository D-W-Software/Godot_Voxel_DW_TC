#include "test_block_serializer.h"
#include "../../storage/metadata/voxel_metadata_factory.h"
#include "../../storage/metadata/voxel_metadata_variant.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../streams/voxel_block_serializer.h"
#include "../../streams/voxel_block_serializer_gd.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/stream_peer_buffer.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/dictionary.h"
#include "../../util/godot/core/typed_array.h"
#include "../../util/godot/core/variant.h"
#include "../../util/io/serialization.h"
#include "../../util/testing/test_macros.h"
#include <limits>

namespace zylann::voxel::tests {

void test_block_serializer_uncompressed() {
	// Create an example buffer
	const Vector3i block_size(8, 9, 10);
	VoxelBuffer voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxel_buffer.create(block_size);
	voxel_buffer.fill_area(42, Vector3i(1, 2, 3), Vector3i(5, 5, 5), 0);
	voxel_buffer.fill_area(43, Vector3i(2, 3, 4), Vector3i(6, 6, 6), 0);
	voxel_buffer.fill_area(44, Vector3i(1, 2, 3), Vector3i(5, 5, 5), 1);

	// Serialize without compression wrapper
	BlockSerializer::SerializeResult result = BlockSerializer::serialize(voxel_buffer);
	ZN_TEST_ASSERT(result.success);
	StdVector<uint8_t> data = result.data;

	ZN_TEST_ASSERT(data.size() > 0);
	ZN_TEST_ASSERT(data[0] == BlockSerializer::BLOCK_FORMAT_VERSION);

	// Deserialize
	VoxelBuffer deserialized_voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span_const(data), deserialized_voxel_buffer));

	// Must be equal
	ZN_TEST_ASSERT(voxel_buffer.equals(deserialized_voxel_buffer));
}

void test_block_serializer_compressed(const CompressedData::Compression compression_mode) {
	// Create an example buffer
	const Vector3i block_size(8, 9, 10);
	VoxelBuffer voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxel_buffer.create(block_size);
	voxel_buffer.fill_area(42, Vector3i(1, 2, 3), Vector3i(5, 5, 5), 0);
	voxel_buffer.fill_area(43, Vector3i(2, 3, 4), Vector3i(6, 6, 6), 0);
	voxel_buffer.fill_area(44, Vector3i(1, 2, 3), Vector3i(5, 5, 5), 1);

	{
		// Serialize
		const BlockSerializer::SerializeResult result =
				BlockSerializer::serialize_and_compress(voxel_buffer, compression_mode);
		ZN_TEST_ASSERT(result.success);
		StdVector<uint8_t> data = result.data;

		ZN_TEST_ASSERT(data.size() > 0);

		// Deserialize
		VoxelBuffer deserialized_voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		ZN_TEST_ASSERT(BlockSerializer::decompress_and_deserialize(to_span_const(data), deserialized_voxel_buffer));

		// Must be equal
		ZN_TEST_ASSERT(voxel_buffer.equals(deserialized_voxel_buffer));
	}
}

void test_block_serializer() {
	test_block_serializer_uncompressed();
	test_block_serializer_compressed(CompressedData::COMPRESSION_NONE);
	test_block_serializer_compressed(CompressedData::COMPRESSION_LZ4);
	test_block_serializer_compressed(CompressedData::COMPRESSION_ZSTD);
}

void test_block_serializer_stream_peer() {
	// Create an example buffer
	const Vector3i block_size(8, 9, 10);
	Ref<godot::VoxelBuffer> voxel_buffer;
	voxel_buffer.instantiate();
	voxel_buffer->create(block_size.x, block_size.y, block_size.z);
	voxel_buffer->fill_area(42, Vector3i(1, 2, 3), Vector3i(5, 5, 5), 0);
	voxel_buffer->fill_area(43, Vector3i(2, 3, 4), Vector3i(6, 6, 6), 0);
	voxel_buffer->fill_area(44, Vector3i(1, 2, 3), Vector3i(5, 5, 5), 1);

	Ref<StreamPeerBuffer> peer;
	peer.instantiate();
	// peer->clear();

	const int64_t size = godot::VoxelBlockSerializer::serialize_to_stream_peer(
			peer, voxel_buffer, godot::VoxelBlockSerializer::COMPRESSION_LZ4
	);

	PackedByteArray data_array = peer->get_data_array();

	// Client

	Ref<godot::VoxelBuffer> voxel_buffer2;
	voxel_buffer2.instantiate();

	Ref<StreamPeerBuffer> peer2;
	peer2.instantiate();
	peer2->set_data_array(data_array);

	godot::VoxelBlockSerializer::deserialize_from_stream_peer(peer2, voxel_buffer2, size, true);

	ZN_TEST_ASSERT(voxel_buffer2->get_buffer().equals(voxel_buffer->get_buffer()));
}

namespace {

// Hides errors that tests cause on purpose. Their text comes from Godot, and depends on its version.
struct ScopedErrorSilencer {
	const bool was_enabled;
	ScopedErrorSilencer() : was_enabled(Engine::get_singleton()->is_printing_error_messages()) {
		Engine::get_singleton()->set_print_error_messages(false);
	}
	~ScopedErrorSilencer() {
		Engine::get_singleton()->set_print_error_messages(was_enabled);
	}
};

StdVector<uint8_t> encode_variant_to_vector(const Variant &v) {
	StdVector<uint8_t> data;
	data.resize(zylann::godot::get_variant_encoded_size(v));
	ZN_TEST_ASSERT(zylann::godot::encode_variant(v, to_span(data)) == data.size());
	return data;
}

Array create_typed_array_example() {
	TypedArray<Vector3> typed_array;
	typed_array.push_back(Vector3(1, 2, 3));
	typed_array.push_back(Vector3(4, 5, 6));
	return typed_array;
}

Dictionary create_dictionary_example() {
	Dictionary dict;
	dict["name"] = "Hello";
	dict["items"] = create_typed_array_example();
	dict["position"] = Vector3(1.5, 2.5, 3.5);
	return dict;
}

void create_metadata_example(VoxelBuffer &vb) {
	vb.create(Vector3i(4, 5, 6));
	vb.fill_area(42, Vector3i(1, 1, 1), Vector3i(3, 3, 3), 0);
	godot::set_as_variant(vb.get_block_metadata(), create_dictionary_example());
	vb.get_or_create_voxel_metadata(Vector3i(0, 1, 2))->set_u64(0x123456789abcdef0);
	godot::set_as_variant(*vb.get_or_create_voxel_metadata(Vector3i(1, 2, 3)), create_typed_array_example());
	godot::set_as_variant(*vb.get_or_create_voxel_metadata(Vector3i(2, 3, 4)), "World");
	godot::set_as_variant(*vb.get_or_create_voxel_metadata(Vector3i(3, 4, 5)), create_dictionary_example());
}

StdVector<uint8_t> serialize_to_vector(const VoxelBuffer &vb) {
	const BlockSerializer::SerializeResult result = BlockSerializer::serialize(vb);
	ZN_TEST_ASSERT(result.success);
	return result.data;
}

// Assembles block data from the part before metadata, metadata itself, and the end marker
StdVector<uint8_t> make_block_data(
		Span<const uint8_t> voxel_data,
		Span<const uint8_t> metadata,
		Span<const uint8_t> epilogue
) {
	StdVector<uint8_t> data;
	MemoryWriter mw(data, ENDIANNESS_LITTLE_ENDIAN);
	mw.store_buffer(voxel_data);
	mw.store_32(metadata.size());
	if (metadata.size() > 0) {
		mw.store_buffer(metadata);
	}
	mw.store_buffer(epilogue);
	return data;
}

} // namespace

void test_block_serializer_metadata_variants() {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_metadata_example(vb);

	const StdVector<uint8_t> data = serialize_to_vector(vb);
	VoxelBuffer vb2(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), vb2));
	ZN_TEST_ASSERT(vb2.equals(vb));
	ZN_TEST_ASSERT(vb2.get_voxel_metadata().size() == 4);
	ZN_TEST_ASSERT(godot::get_as_variant(vb2.get_block_metadata()) == Variant(create_dictionary_example()));

	const VoxelMetadata *typed_meta = vb2.get_voxel_metadata(Vector3i(1, 2, 3));
	ZN_TEST_ASSERT(typed_meta != nullptr);
	const Array typed_array = godot::get_as_variant(*typed_meta);
	ZN_TEST_ASSERT(typed_array.is_typed());
	ZN_TEST_ASSERT(typed_array == create_typed_array_example());

	// The size must be found even if there is more data after the variant
	Ref<StreamPeerBuffer> object;
	object.instantiate();
	Array values;
	values.push_back(Variant());
	values.push_back(true);
	values.push_back(int64_t(1) << 40);
	values.push_back(0.1);
	values.push_back("Hello");
	values.push_back(create_dictionary_example());
	// Objects are decoded as an ID, which is not the same when encoded again
	values.push_back(object);
	values.push_back(values.duplicate());

	for (int i = 0; i < values.size(); ++i) {
		StdVector<uint8_t> variant_data = encode_variant_to_vector(values[i]);
		const size_t expected_size = variant_data.size();
		variant_data.resize(expected_size + 13, 0xff);
		Variant decoded;
		size_t read_size = 0;
		ZN_TEST_ASSERT(zylann::godot::decode_variant(to_span(variant_data), decoded, read_size));
		ZN_TEST_ASSERT(read_size == expected_size);
	}
}

void test_block_serializer_saved_metadata() {
	// Block saved in format version 4. It must keep loading the same way.
	// clang-format off
	const uint8_t saved_data[] = {
		// Version, size
		4, 2, 0, 2, 0, 2, 0,
		// 8-bit uniform channels
		1, 5, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0,
		// Metadata size
		102, 0, 0, 0,
		// Block metadata: "Hello"
		32, 4, 0, 0, 0, 5, 0, 0, 0, 'H', 'e', 'l', 'l', 'o', 0, 0, 0,
		// (0, 1, 0): Array[int] containing 7 and 8
		0, 0, 1, 0, 0, 0, 32, 28, 0, 1, 0, 2, 0, 0, 0, 2, 0, 0, 0, //
		2, 0, 0, 0, 7, 0, 0, 0, 2, 0, 0, 0, 8, 0, 0, 0,
		// (1, 0, 0): 64-bit integer
		1, 0, 0, 0, 0, 0, 1, 42, 0, 0, 0, 0, 0, 0, 0,
		// (1, 1, 1): { "a": true }
		1, 0, 1, 0, 1, 0, 32, 27, 0, 0, 0, 1, 0, 0, 0, //
		4, 0, 0, 0, 1, 0, 0, 0, 'a', 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0,
		// End marker
		0x0d, 0xf0, 0x0d, 0x90
	};
	// clang-format on
	const StdVector<uint8_t> data(saved_data, saved_data + sizeof(saved_data));

	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), vb));
	ZN_TEST_ASSERT(vb.get_size() == Vector3i(2, 2, 2));
	ZN_TEST_ASSERT(vb.get_voxel(Vector3i(1, 1, 1), 0) == 5);
	ZN_TEST_ASSERT(godot::get_as_variant(vb.get_block_metadata()) == Variant("Hello"));
	ZN_TEST_ASSERT(vb.get_voxel_metadata().size() == 3);

	const VoxelMetadata *array_meta = vb.get_voxel_metadata(Vector3i(0, 1, 0));
	ZN_TEST_ASSERT(array_meta != nullptr);
	const Array array = godot::get_as_variant(*array_meta);
	ZN_TEST_ASSERT(array.is_typed());
	ZN_TEST_ASSERT(array.size() == 2);
	ZN_TEST_ASSERT(static_cast<int64_t>(array[0]) == 7);
	ZN_TEST_ASSERT(static_cast<int64_t>(array[1]) == 8);

	const VoxelMetadata *int_meta = vb.get_voxel_metadata(Vector3i(1, 0, 0));
	ZN_TEST_ASSERT(int_meta != nullptr);
	ZN_TEST_ASSERT(int_meta->get_u64() == 42);

	const VoxelMetadata *dict_meta = vb.get_voxel_metadata(Vector3i(1, 1, 1));
	ZN_TEST_ASSERT(dict_meta != nullptr);
	const Dictionary dict = godot::get_as_variant(*dict_meta);
	ZN_TEST_ASSERT(dict.size() == 1);
	ZN_TEST_ASSERT(static_cast<bool>(dict["a"]));

	// The format is unchanged
	ZN_TEST_ASSERT(serialize_to_vector(vb) == data);
}

void test_block_serializer_invalid_metadata() {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_metadata_example(vb);
	const StdVector<uint8_t> data = serialize_to_vector(vb);

	VoxelBuffer vb_without_metadata(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb.copy_to(vb_without_metadata, false);
	const StdVector<uint8_t> data_without_metadata = serialize_to_vector(vb_without_metadata);

	const size_t epilogue_size = sizeof(uint32_t);
	const size_t metadata_header_pos = data_without_metadata.size() - epilogue_size;
	const size_t metadata_pos = metadata_header_pos + sizeof(uint32_t);
	const size_t metadata_size = data.size() - epilogue_size - metadata_pos;
	const Span<const uint8_t> data_span = to_span(data);
	const Span<const uint8_t> voxel_data = data_span.sub(0, metadata_header_pos);
	const Span<const uint8_t> metadata = data_span.sub(metadata_pos, metadata_size);
	const Span<const uint8_t> epilogue = data_span.sub(data.size() - epilogue_size);

	ZN_TEST_ASSERT(make_block_data(voxel_data, metadata, epilogue) == data);

	// What should be loaded when only the first items are valid: nothing, then block metadata, then one more voxel each
	StdVector<StdVector<uint8_t>> expected_data;
	// Size of the metadata from which each of the above is expected
	StdVector<size_t> expected_min_sizes;
	expected_data.push_back(data_without_metadata);
	expected_min_sizes.push_back(0);
	{
		VoxelBuffer partial(VoxelBuffer::ALLOCATOR_DEFAULT);
		vb.copy_to(partial, false);
		partial.get_block_metadata().copy_from(vb.get_block_metadata());
		const unsigned int item_count = vb.get_voxel_metadata().size();
		for (unsigned int i = 0; i <= item_count; ++i) {
			expected_data.push_back(serialize_to_vector(partial));
			expected_min_sizes.push_back(expected_data.back().size() - epilogue_size - metadata_pos);
			if (i < item_count) {
				const Vector3i pos = vb.get_voxel_metadata().get_key_at_index(i);
				partial.get_or_create_voxel_metadata(pos)->copy_from(vb.get_voxel_metadata().get_value_at_index(i));
			}
		}
	}
	ZN_TEST_ASSERT(expected_data.size() == 6);
	ZN_TEST_ASSERT(expected_data.back() == data);

	struct L {
		static void check(const StdVector<uint8_t> &block_data, const StdVector<uint8_t> &expected) {
			VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
			// Metadata from a previous use must not remain
			loaded.create(Vector3i(4, 5, 6));
			loaded.get_block_metadata().set_u64(1);
			loaded.get_or_create_voxel_metadata(Vector3i(3, 3, 3))->set_u64(2);
			// Voxels are kept, so this succeeds
			ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(block_data), loaded));
			// Compares voxels, block metadata and voxel metadata
			ZN_TEST_ASSERT(serialize_to_vector(loaded) == expected);
		}
	};

	ScopedErrorSilencer error_silencer;

	// Truncated metadata
	unsigned int expected_index = 0;
	for (size_t size = 0; size < metadata_size; ++size) {
		if (size >= expected_min_sizes[expected_index + 1]) {
			++expected_index;
		}
		// Items before the cut are kept, and the one being cut is not
		L::check(make_block_data(voxel_data, metadata.sub(0, size), epilogue), expected_data[expected_index]);
	}
	ZN_TEST_ASSERT(expected_index == 4);

	// Metadata size larger than the data
	{
		StdVector<uint8_t> corrupted = data;
		corrupted[metadata_header_pos] += 1;
		VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
		ZN_TEST_ASSERT(!BlockSerializer::deserialize(to_span(corrupted), loaded));
	}
	// Unknown type of metadata, in each item
	for (unsigned int i = 0; i + 1 < expected_data.size(); ++i) {
		StdVector<uint8_t> corrupted = data;
		// Voxel metadata starts with a position
		const size_t type_pos = metadata_pos + expected_min_sizes[i] + (i == 0 ? 0 : 3 * sizeof(uint16_t));
		corrupted[type_pos] = VoxelMetadata::TYPE_CUSTOM_BEGIN - 1;
		L::check(corrupted, expected_data[i]);
	}
	// Unknown type of variant in block metadata
	{
		StdVector<uint8_t> corrupted = data;
		corrupted[metadata_pos + 1] = 0xff;
		L::check(corrupted, expected_data[0]);
	}
	// Position outside of the block, in the second voxel metadata
	{
		StdVector<uint8_t> corrupted = data;
		// High byte of X
		corrupted[metadata_pos + expected_min_sizes[2] + 1] = 0xff;
		L::check(corrupted, expected_data[2]);
	}
}

// Metadata that Godot can't encode is saved as empty, and doesn't change anything else
void test_block_serializer_metadata_not_encodable() {
	// Godot only encodes arrays that are nested up to 1024 deep
	Array nested_array;
	for (unsigned int i = 0; i < 1100; ++i) {
		Array outer;
		outer.push_back(nested_array);
		nested_array = outer;
	}
	const Vector3i positions[] = { Vector3i(0, 1, 2), Vector3i(1, 2, 3), Vector3i(2, 3, 4), Vector3i(3, 4, 5) };
	const unsigned int position_count = sizeof(positions) / sizeof(positions[0]);

	ScopedErrorSilencer error_silencer;
	ZN_TEST_ASSERT(zylann::godot::get_variant_encoded_size(nested_array) == 0);

	// Each bit is an item that can't be encoded. The last one is the metadata of the block, which is saved first.
	for (unsigned int mask = 0; mask < (1 << (position_count + 1)); ++mask) {
		VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_metadata_example(vb);
		VoxelBuffer expected(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_metadata_example(expected);
		for (unsigned int i = 0; i < position_count; ++i) {
			if ((mask & (1 << i)) != 0) {
				godot::set_as_variant(*vb.get_or_create_voxel_metadata(positions[i]), nested_array);
				expected.get_or_create_voxel_metadata(positions[i])->clear();
			}
		}
		if ((mask & (1 << position_count)) != 0) {
			godot::set_as_variant(vb.get_block_metadata(), nested_array);
			expected.get_block_metadata().clear();
		}

		const StdVector<uint8_t> data = serialize_to_vector(vb);
		ZN_TEST_ASSERT(data == serialize_to_vector(expected));

		VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
		bool metadata_complete = false;
		ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), loaded, &metadata_complete));
		ZN_TEST_ASSERT(metadata_complete);
		ZN_TEST_ASSERT(loaded.get_voxel_metadata().size() == position_count);
		ZN_TEST_ASSERT(loaded.equals(expected));
	}

	// Without any other metadata
	for (unsigned int i = 0; i < 2; ++i) {
		VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
		vb.create(Vector3i(4, 5, 6));
		VoxelMetadata &metadata = i == 0 ? vb.get_block_metadata() : *vb.get_or_create_voxel_metadata(positions[0]);
		godot::set_as_variant(metadata, nested_array);

		const StdVector<uint8_t> data = serialize_to_vector(vb);
		VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
		bool metadata_complete = false;
		ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), loaded, &metadata_complete));
		ZN_TEST_ASSERT(metadata_complete);
		ZN_TEST_ASSERT(loaded.get_block_metadata().get_type() == VoxelMetadata::TYPE_EMPTY);
		ZN_TEST_ASSERT(loaded.get_voxel_metadata().size() == i);
	}
}

namespace {

// Custom metadata of which the encoded size is not the one that was announced, or which has no data
class MetadataOfOtherSize : public ICustomVoxelMetadata {
public:
	static const uint8_t ID = VoxelMetadata::TYPE_CUSTOM_BEGIN + 11;

	size_t announced_size = 0;
	size_t written_size = 0;

	size_t get_serialized_size() const override {
		return announced_size;
	}

	size_t serialize(Span<uint8_t> dst) const override {
		ZN_TEST_ASSERT(dst.size() >= announced_size);
		for (size_t i = 0; i < written_size; ++i) {
			dst[i] = 7;
		}
		return written_size;
	}

	bool deserialize(Span<const uint8_t> src, uint64_t &out_read_size) override {
		out_read_size = 0;
		while (out_read_size < src.size() && src[out_read_size] == 7) {
			++out_read_size;
		}
		written_size = out_read_size;
		return true;
	}

	ICustomVoxelMetadata *duplicate() override {
		MetadataOfOtherSize *d = ZN_NEW(MetadataOfOtherSize);
		d->announced_size = announced_size;
		d->written_size = written_size;
		return d;
	}

	uint8_t get_type_index() const override {
		return ID;
	}

	bool equals(const ICustomVoxelMetadata &other) const override {
		return other.get_type_index() == ID &&
				static_cast<const MetadataOfOtherSize &>(other).written_size == written_size;
	}
};

} // namespace

// The size in the block is always that of the bytes that were written
void test_block_serializer_metadata_written_size() {
	struct FactoryScope {
		FactoryScope() {
			VoxelMetadataFactory::get_singleton().add_constructor_by_type<MetadataOfOtherSize>(MetadataOfOtherSize::ID);
		}
		~FactoryScope() {
			VoxelMetadataFactory::get_singleton().remove_constructor(MetadataOfOtherSize::ID);
		}
	};
	FactoryScope factory_scope;

	const size_t written_sizes[] = { 0, 3, 5 };
	for (const size_t written_size : written_sizes) {
		for (size_t announced_size = written_size; announced_size < 20; announced_size += 7) {
			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			create_metadata_example(vb);
			MetadataOfOtherSize *custom = ZN_NEW(MetadataOfOtherSize);
			custom->announced_size = announced_size;
			custom->written_size = written_size;
			vb.get_or_create_voxel_metadata(Vector3i(1, 2, 3))->set_custom(MetadataOfOtherSize::ID, custom);

			VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
			bool metadata_complete = false;
			const StdVector<uint8_t> data = serialize_to_vector(vb);
			ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), loaded, &metadata_complete));
			ZN_TEST_ASSERT(metadata_complete);
			ZN_TEST_ASSERT(loaded.equals(vb));
		}
	}
}

namespace {

enum OldMetadata { //
	OLD_METADATA_NONE,
	OLD_METADATA_BLOCK,
	OLD_METADATA_VOXELS,
	OLD_METADATA_BLOCK_AND_VOXELS
};

const OldMetadata g_old_metadata_cases[] = { OLD_METADATA_NONE,
											 OLD_METADATA_BLOCK,
											 OLD_METADATA_VOXELS,
											 OLD_METADATA_BLOCK_AND_VOXELS };

// The functions below write blocks as bytes, following `doc/source/specs/block_format_v*.md`.

template <size_t N>
void append(StdVector<uint8_t> &dst, const uint8_t (&src)[N]) {
	dst.insert(dst.end(), src, src + N);
}

// Everything before metadata. The block is 1x2x3.
StdVector<uint8_t> make_versioned_voxel_data(const uint8_t version) {
	StdVector<uint8_t> data;
	data.push_back(version);
	append(data, { 1, 0, 2, 0, 3, 0 });
	// Channel 0: 16-bit, uncompressed
	append(data, { 0x10, 100, 0, 101, 0, 102, 0, 103, 0, 104, 0, 105, 0 });
	// Channel 1 (SDF): 8-bit, uncompressed. Contains -1, 0, 1, 0, -1, 1.
	if (version == 2) {
		append(data, { 0x00, 0, 127, 255, 127, 0, 255 });
	} else {
		append(data, { 0x00, 0x81, 0, 127, 0, 0x81, 127 });
	}
	// Channel 2: 8-bit, uncompressed
	append(data, { 0x00, 1, 2, 3, 4, 5, 6 });
	// Channels 3 to 5: 16-bit, 32-bit and 64-bit, uniform
	append(data, { 0x11, 0x34, 0x12 });
	append(data, { 0x21, 0x78, 0x56, 0x34, 0x12 });
	append(data, { 0x31, 8, 7, 6, 5, 4, 3, 2, 1 });
	// Channels 6 and 7: 8-bit, uniform
	append(data, { 0x01, 7, 0x01, 0 });
	return data;
}

// In versions 2 and 3, metadata is made of encoded variants. Version 4 has a type before each of them.
StdVector<uint8_t> make_versioned_metadata(const uint8_t version, const OldMetadata contents) {
	const bool has_types = version >= 4;
	StdVector<uint8_t> data;
	if (contents == OLD_METADATA_NONE) {
		return data;
	}
	if (contents == OLD_METADATA_VOXELS) {
		// No block metadata
		if (has_types) {
			append(data, { 0 });
		} else {
			append(data, { 0, 0, 0, 0 });
		}
	} else {
		// "Hello"
		if (has_types) {
			append(data, { 32 });
		}
		append(data, { 4, 0, 0, 0, 5, 0, 0, 0, 'H', 'e', 'l', 'l', 'o', 0, 0, 0 });
	}
	if (contents != OLD_METADATA_BLOCK) {
		// (0, 1, 0): 42
		append(data, { 0, 0, 1, 0, 0, 0 });
		if (has_types) {
			append(data, { 32 });
		}
		append(data, { 2, 0, 0, 0, 42, 0, 0, 0 });
		// (0, 1, 2): "Hi"
		append(data, { 0, 0, 1, 0, 2, 0 });
		if (has_types) {
			append(data, { 32 });
		}
		append(data, { 4, 0, 0, 0, 2, 0, 0, 0, 'H', 'i', 0, 0 });
	}
	return data;
}

const uint8_t g_epilogue[] = { 0x0d, 0xf0, 0x0d, 0x90 };

StdVector<uint8_t> make_versioned_block(const uint8_t version, const OldMetadata contents) {
	StdVector<uint8_t> voxel_data = make_versioned_voxel_data(version);
	if (contents == OLD_METADATA_NONE) {
		append(voxel_data, g_epilogue);
		return voxel_data;
	}
	const StdVector<uint8_t> metadata = make_versioned_metadata(version, contents);
	return make_block_data(to_span(voxel_data), to_span(metadata), Span<const uint8_t>(g_epilogue, sizeof(g_epilogue)));
}

// Loads a block saved with an old version, and checks that it is saved as the given block of version 4
void check_old_block(const StdVector<uint8_t> &old_data, const StdVector<uint8_t> &expected_data) {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(old_data), vb));
	ZN_TEST_ASSERT(serialize_to_vector(vb) == expected_data);
}

// The block is 1x2x1, and only its SDF channel is not a uniform 8-bit channel
StdVector<uint8_t> make_versioned_sdf_block(const uint8_t version, const StdVector<uint8_t> &sdf_channel) {
	StdVector<uint8_t> data;
	data.push_back(version);
	append(data, { 1, 0, 2, 0, 1, 0 });
	append(data, { 0x01, 1 });
	data.insert(data.end(), sdf_channel.begin(), sdf_channel.end());
	for (unsigned int channel_index = 2; channel_index < 8; ++channel_index) {
		append(data, { 0x01, 200 });
	}
	append(data, g_epilogue);
	return data;
}

} // namespace

void test_block_serializer_old_versions() {
	for (uint8_t version = 2; version <= 4; ++version) {
		for (const OldMetadata contents : g_old_metadata_cases) {
			const StdVector<uint8_t> data = make_versioned_block(version, contents);
			check_old_block(data, make_versioned_block(4, contents));

			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), vb));

			ZN_TEST_ASSERT(vb.get_size() == Vector3i(1, 2, 3));
			ZN_TEST_ASSERT(vb.get_voxel(Vector3i(0, 0, 0), 0) == 100);
			ZN_TEST_ASSERT(vb.get_voxel(Vector3i(0, 1, 0), 0) == 101);
			ZN_TEST_ASSERT(vb.get_voxel(Vector3i(0, 0, 1), 0) == 102);
			ZN_TEST_ASSERT(vb.get_voxel_f(Vector3i(0, 0, 0), VoxelBuffer::CHANNEL_SDF) < 0.f);
			ZN_TEST_ASSERT(vb.get_voxel_f(Vector3i(0, 1, 0), VoxelBuffer::CHANNEL_SDF) == 0.f);
			ZN_TEST_ASSERT(vb.get_voxel_f(Vector3i(0, 0, 1), VoxelBuffer::CHANNEL_SDF) > 0.f);
			ZN_TEST_ASSERT(vb.get_voxel(Vector3i(0, 1, 2), 2) == 6);
			ZN_TEST_ASSERT(vb.get_voxel(Vector3i(0, 1, 2), 5) == 0x0102030405060708);

			const bool has_block_metadata =
					(contents == OLD_METADATA_BLOCK || contents == OLD_METADATA_BLOCK_AND_VOXELS);
			ZN_TEST_ASSERT(
					godot::get_as_variant(vb.get_block_metadata()) ==
					(has_block_metadata ? Variant("Hello") : Variant())
			);
			if (contents == OLD_METADATA_VOXELS || contents == OLD_METADATA_BLOCK_AND_VOXELS) {
				ZN_TEST_ASSERT(vb.get_voxel_metadata().size() == 2);
				const VoxelMetadata *int_meta = vb.get_voxel_metadata(Vector3i(0, 1, 0));
				ZN_TEST_ASSERT(int_meta != nullptr);
				ZN_TEST_ASSERT(godot::get_as_variant(*int_meta) == Variant(42));
				const VoxelMetadata *string_meta = vb.get_voxel_metadata(Vector3i(0, 1, 2));
				ZN_TEST_ASSERT(string_meta != nullptr);
				ZN_TEST_ASSERT(godot::get_as_variant(*string_meta) == Variant("Hi"));
			} else {
				ZN_TEST_ASSERT(vb.get_voxel_metadata().size() == 0);
			}
		}
	}

	// Version 2 had another encoding of 8-bit and 16-bit SDF. It is converted for each depth and compression.
	struct SDFCase {
		StdVector<uint8_t> v2;
		StdVector<uint8_t> v4;
	};
	const SDFCase sdf_cases[] = {
		// 8-bit: -1 and 1
		{ { 0x00, 0, 255 }, { 0x00, 0x81, 0x7f } },
		{ { 0x01, 0 }, { 0x01, 0x81 } },
		// 16-bit: -1 and 0, then 1
		{ { 0x10, 0x00, 0x00, 0xff, 0x7f }, { 0x10, 0x01, 0x80, 0x00, 0x00 } },
		{ { 0x11, 0xff, 0xff }, { 0x11, 0xff, 0x7f } },
		// 32-bit: unchanged
		{ { 0x20, 1, 2, 3, 4, 5, 6, 7, 8 }, { 0x20, 1, 2, 3, 4, 5, 6, 7, 8 } },
		{ { 0x21, 1, 2, 3, 4 }, { 0x21, 1, 2, 3, 4 } },
	};
	for (const SDFCase &sdf_case : sdf_cases) {
		const StdVector<uint8_t> expected_data = make_versioned_sdf_block(4, sdf_case.v4);
		check_old_block(make_versioned_sdf_block(2, sdf_case.v2), expected_data);
		check_old_block(make_versioned_sdf_block(3, sdf_case.v4), expected_data);
	}
}

void test_block_serializer_old_versions_invalid() {
	struct L {
		static void check_fails(const StdVector<uint8_t> &data) {
			// Copy, so reading past the end can be detected by memory checkers
			const StdVector<uint8_t> exact_data(data.begin(), data.end());
			VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
			ZN_TEST_ASSERT(!BlockSerializer::deserialize(to_span(exact_data), vb));
		}
	};

	ScopedErrorSilencer error_silencer;

	// Block sizes of zero on one axis, with data that fits: an uncompressed channel followed by uniform ones
	for (uint8_t version = 2; version <= 4; ++version) {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			StdVector<uint8_t> data = { version, 1, 0, 1, 0, 1, 0, 0x00 };
			data[1 + 2 * axis] = 0;
			for (unsigned int i = 1; i < VoxelBuffer::MAX_CHANNELS; ++i) {
				data.push_back(0x01);
				data.push_back(0x00);
			}
			append(data, g_epilogue);
			L::check_fails(data);
		}
	}

	for (uint8_t version = 2; version <= 3; ++version) {
		const StdVector<uint8_t> data = make_versioned_block(version, OLD_METADATA_BLOCK_AND_VOXELS);
		const StdVector<uint8_t> voxel_data = make_versioned_voxel_data(version);
		const StdVector<uint8_t> metadata = make_versioned_metadata(version, OLD_METADATA_BLOCK_AND_VOXELS);
		const Span<const uint8_t> epilogue(g_epilogue, sizeof(g_epilogue));

		// Truncated anywhere, with and without a valid end marker
		for (size_t size = 0; size < data.size(); ++size) {
			StdVector<uint8_t> truncated(data.begin(), data.begin() + size);
			L::check_fails(truncated);

			// Without anything after voxels, this is a valid block. When only the end marker is cut, it is added again.
			if (size != voxel_data.size() && size != data.size() - epilogue.size()) {
				append(truncated, g_epilogue);
				// A cut inside of the end marker leaves more data than expected
				L::check_fails(truncated);
			}
		}
		// Wrong metadata size
		for (const int offset : { -1, 1, 100 }) {
			StdVector<uint8_t> corrupted = data;
			corrupted[voxel_data.size()] += offset;
			L::check_fails(corrupted);
		}
		{
			StdVector<uint8_t> corrupted = data;
			for (unsigned int i = 0; i < sizeof(uint32_t); ++i) {
				corrupted[voxel_data.size() + i] = 0xff;
			}
			L::check_fails(corrupted);
		}
		// Block sizes that are too large for the data. The number of voxels of the second one is 0 in 32 bits.
		{
			StdVector<uint8_t> corrupted = data;
			for (unsigned int i = 1; i < 7; ++i) {
				corrupted[i] = 0xff;
			}
			L::check_fails(corrupted);

			const uint8_t large_size[] = { 0x00, 0x80, 0x00, 0x80, 0x04, 0x00 };
			for (unsigned int i = 0; i < 6; ++i) {
				corrupted[1 + i] = large_size[i];
			}
			L::check_fails(corrupted);
		}
		// Unknown compression, then unknown depth, in the first channel
		for (const uint8_t format : { uint8_t(0x12), uint8_t(0x40) }) {
			StdVector<uint8_t> corrupted = data;
			corrupted[7] = format;
			L::check_fails(corrupted);
		}

		// Metadata that can't be decoded, in a block that is otherwise valid. Like in version 4, voxels are kept, and
		// metadata before the error too.
		const StdVector<uint8_t> v4_voxel_data = make_versioned_voxel_data(4);
		const StdVector<uint8_t> v4_metadata = make_versioned_metadata(4, OLD_METADATA_BLOCK_AND_VOXELS);
		// Sizes up to the end of each item: block metadata, first voxel, second voxel
		const size_t item_ends[] = { 16, 30, 48 };
		const size_t v4_item_ends[] = { 17, 32, 51 };
		ZN_TEST_ASSERT(metadata.size() == item_ends[2]);
		ZN_TEST_ASSERT(v4_metadata.size() == v4_item_ends[2]);

		for (size_t size = 0; size < metadata.size(); ++size) {
			StdVector<uint8_t> expected_data = make_versioned_block(4, OLD_METADATA_NONE);
			for (unsigned int i = 0; i < 2; ++i) {
				if (size >= item_ends[i]) {
					expected_data = make_block_data(
							to_span(v4_voxel_data), to_span(v4_metadata).sub(0, v4_item_ends[i]), epilogue
					);
				}
			}
			check_old_block(
					make_block_data(to_span(voxel_data), to_span(metadata).sub(0, size), epilogue), expected_data
			);
		}
		// Unknown type of variant in the first voxel
		{
			StdVector<uint8_t> corrupted = metadata;
			corrupted[item_ends[0] + 3 * sizeof(uint16_t)] = 0xff;
			check_old_block(
					make_block_data(to_span(voxel_data), to_span(corrupted), epilogue),
					make_versioned_block(4, OLD_METADATA_BLOCK)
			);
		}
	}
}

void test_block_serializer_invalid_voxel_data() {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb.create(Vector3i(2, 3, 4));
	// Uncompressed, then uniform channels of each depth. `CHANNEL_INDICES` only supports 8 and 16 bits. The last
	// channel is uniform, so nothing but the end marker follows its value.
	const VoxelBuffer::Depth depths[VoxelBuffer::MAX_CHANNELS] = {
		VoxelBuffer::DEPTH_8_BIT, //
		VoxelBuffer::DEPTH_32_BIT, //
		VoxelBuffer::DEPTH_64_BIT, //
		VoxelBuffer::DEPTH_16_BIT, //
		VoxelBuffer::DEPTH_16_BIT, //
		VoxelBuffer::DEPTH_32_BIT, //
		VoxelBuffer::DEPTH_64_BIT, //
		VoxelBuffer::DEPTH_8_BIT //
	};
	const unsigned int uncompressed_channel_count = 4;
	for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
		vb.set_channel_depth(channel_index, depths[channel_index]);
		vb.clear_channel(channel_index, 10 + channel_index);
		if (channel_index < uncompressed_channel_count) {
			vb.set_voxel(20 + channel_index, 1, 2, 3, channel_index);
		}
	}
	const StdVector<uint8_t> data_without_metadata = serialize_to_vector(vb);
	vb.get_block_metadata().set_u64(1);
	vb.get_or_create_voxel_metadata(Vector3i(1, 2, 3))->set_u64(2);
	const StdVector<uint8_t> data = serialize_to_vector(vb);

	const size_t voxel_data_size = data_without_metadata.size() - sizeof(g_epilogue);

	struct L {
		static bool load(const StdVector<uint8_t> &block_data, VoxelBuffer &dst) {
			// Copy, so reading past the end can be detected by memory checkers. Development builds also check it.
			const StdVector<uint8_t> exact_data(block_data.begin(), block_data.end());
			return BlockSerializer::deserialize(to_span(exact_data), dst);
		}

		static void check_fails(const StdVector<uint8_t> &block_data) {
			VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
			ZN_TEST_ASSERT(!load(block_data, loaded));
		}
	};

	// Valid blocks load as they were saved
	for (const StdVector<uint8_t> &valid_data : { data_without_metadata, data }) {
		VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
		ZN_TEST_ASSERT(L::load(valid_data, loaded));
		ZN_TEST_ASSERT(serialize_to_vector(loaded) == valid_data);
	}

	ScopedErrorSilencer error_silencer;

	// Cut at every length, with a valid end marker
	for (size_t size = 0; size < data.size() - sizeof(g_epilogue); ++size) {
		// Without anything after voxels, this is a valid block
		if (size != voxel_data_size) {
			StdVector<uint8_t> truncated(data.begin(), data.begin() + size);
			append(truncated, g_epilogue);
			L::check_fails(truncated);
		}
	}

	// Block sizes that are too large for the data. The number of voxels of the second one is 0 in 32 bits.
	const uint8_t large_sizes[2][6] = { { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
										{ 0x00, 0x80, 0x00, 0x80, 0x04, 0x00 } };
	for (const uint8_t (&large_size)[6] : large_sizes) {
		StdVector<uint8_t> corrupted = data;
		for (unsigned int i = 0; i < 6; ++i) {
			corrupted[1 + i] = large_size[i];
		}
		L::check_fails(corrupted);
	}
}

void test_block_serializer_reused_buffer() {
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb.create(Vector3i(4, 5, 6));
	vb.fill_area(42, Vector3i(1, 1, 1), Vector3i(3, 3, 3), 0);
	const StdVector<uint8_t> data = serialize_to_vector(vb);

	// The buffer contains another block, with metadata
	VoxelBuffer loaded(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_metadata_example(loaded);

	ZN_TEST_ASSERT(BlockSerializer::deserialize(to_span(data), loaded));
	ZN_TEST_ASSERT(loaded.get_block_metadata().get_type() == VoxelMetadata::TYPE_EMPTY);
	ZN_TEST_ASSERT(loaded.get_voxel_metadata().size() == 0);
	ZN_TEST_ASSERT(serialize_to_vector(loaded) == data);
}

void test_decode_variant_invalid() {
	ScopedErrorSilencer error_silencer;

	// Truncated
	{
		const StdVector<uint8_t> data = encode_variant_to_vector(create_dictionary_example());
		for (size_t size = 0; size < data.size(); ++size) {
			// Copy, so reading past the end can be detected by memory checkers
			const StdVector<uint8_t> truncated(data.begin(), data.begin() + size);
			Variant decoded;
			size_t read_size = 0;
			ZN_TEST_ASSERT(!zylann::godot::decode_variant(to_span(truncated), decoded, read_size));
		}
	}
	// Vectors saved with the other floating-point precision, alone and in an array
	for (unsigned int nested = 0; nested < 2; ++nested) {
		const bool src_is_double = sizeof(real_t) == sizeof(float);
		const uint32_t flag_64 = 1 << 16;

		StdVector<uint8_t> data;
		MemoryWriter mw(data, ENDIANNESS_LITTLE_ENDIAN);
		if (nested == 1) {
			mw.store_32(Variant::ARRAY);
			mw.store_32(1);
		}
		mw.store_32(static_cast<uint32_t>(Variant::VECTOR3) | (src_is_double ? flag_64 : 0));
		for (unsigned int i = 0; i < 3; ++i) {
			if (src_is_double) {
				mw.store_64(0);
			} else {
				mw.store_32(0);
			}
		}
		const size_t expected_size = data.size();
		// More data following
		data.resize(data.size() + 32, 0);

		Variant decoded;
		size_t read_size = 0;
		const bool success = zylann::godot::decode_variant(to_span(data), decoded, read_size);
		ZN_TEST_ASSERT(success);
		ZN_TEST_ASSERT(read_size == expected_size);
	}
}

// Values at any position in the same data are the same as when they are decoded from a copy that starts there
void test_variant_decoder() {
	ScopedErrorSilencer error_silencer;

	StdVector<uint8_t> data;
	StdVector<size_t> value_positions;
	const Variant values[] = { create_dictionary_example(), Variant(), 42, "Hello", Vector3(1, 2, 3) };
	for (const Variant &value : values) {
		// Not aligned
		data.push_back(1);
		value_positions.push_back(data.size());
		const StdVector<uint8_t> value_data = encode_variant_to_vector(value);
		data.insert(data.end(), value_data.begin(), value_data.end());
	}
	const Span<const uint8_t> data_span = to_span(data);

	// One decoder for everything, so failed attempts must not change what follows
	zylann::godot::VariantDecoder decoder(data_span);
	unsigned int success_count = 0;
	for (size_t pos = 0; pos <= data.size(); ++pos) {
		Variant expected;
		size_t expected_size = 0;
		const bool expected_success = zylann::godot::decode_variant(data_span.sub(pos), expected, expected_size);
		Variant decoded;
		size_t read_size = 0;
		ZN_TEST_ASSERT(decoder.decode(pos, decoded, read_size) == expected_success);
		if (expected_success) {
			++success_count;
			ZN_TEST_ASSERT(read_size == expected_size);
			ZN_TEST_ASSERT(encode_variant_to_vector(decoded) == encode_variant_to_vector(expected));
		}
	}
	ZN_TEST_ASSERT(success_count >= value_positions.size());

	// Backwards
	for (size_t i = value_positions.size(); i-- > 0;) {
		Variant decoded;
		size_t read_size = 0;
		ZN_TEST_ASSERT(decoder.decode(value_positions[i], decoded, read_size));
		const size_t next_pos = i + 1 < value_positions.size() ? value_positions[i + 1] - 1 : data.size();
		ZN_TEST_ASSERT(value_positions[i] + read_size == next_pos);
		ZN_TEST_ASSERT(encode_variant_to_vector(decoded) == encode_variant_to_vector(values[i]));
	}

	// Outside of the data, or without any
	Variant decoded;
	size_t read_size = 0;
	ZN_TEST_ASSERT(!decoder.decode(data.size() + 1, decoded, read_size));
	ZN_TEST_ASSERT(!decoder.decode(std::numeric_limits<size_t>::max(), decoded, read_size));
	zylann::godot::VariantDecoder empty_decoder = zylann::godot::VariantDecoder(Span<const uint8_t>());
	ZN_TEST_ASSERT(!empty_decoder.decode(0, decoded, read_size));
}

} // namespace zylann::voxel::tests
