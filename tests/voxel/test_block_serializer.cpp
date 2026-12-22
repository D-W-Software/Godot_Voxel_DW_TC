#include "test_block_serializer.h"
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
#if defined(ZN_GODOT)
		// Modules have access to the actual size
		ZN_TEST_ASSERT(success);
		ZN_TEST_ASSERT(read_size == expected_size);
#else
		// Must not succeed with the wrong size
		ZN_TEST_ASSERT(!success || read_size == expected_size);
		ZN_TEST_ASSERT(!success);
#endif
	}
}

} // namespace zylann::voxel::tests
