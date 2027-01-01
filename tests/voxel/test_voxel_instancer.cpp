#include "test_voxel_instancer.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../streams/compressed_data.h"
#include "../../streams/instance_data.h"
#include "../../streams/save_block_data_task.h"
#include "../../streams/voxel_stream_memory.h"
#include "../../terrain/instancing/instance_ground_finder.h"
#include "../../terrain/instancing/instancer_quick_reloading_cache.h"
#include "../../terrain/instancing/load_instance_block_task.h"
#include "../../terrain/instancing/voxel_instance_generator.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/conv.h"
#include "../../util/tasks/async_dependency_tracker.h"
#include "../../util/testing/test_macros.h"
#include <iterator>
#include <limits>

#ifdef VOXEL_ENABLE_SMOOTH_MESHING
#include "../../meshers/transvoxel/voxel_mesher_transvoxel.h"
#endif

namespace zylann::voxel::tests {

void test_instance_data_positions_outside_of_block() {
	const Vector3f positions[] = { Vector3f(1, 17, 2), Vector3f(3, 4, 5), Vector3f(-2, 8, 16) };
	InstanceBlockData src_data;
	src_data.position_range = 16;
	InstanceBlockData::LayerData layer;
	layer.id = 1;
	layer.scale_min = 1.f;
	layer.scale_max = 1.f;
	for (const Vector3f &position : positions) {
		InstanceBlockData::InstanceData d;
		d.transform.origin = position;
		layer.instances.push_back(d);
	}
	src_data.layers.push_back(layer);

	StdVector<uint8_t> serialized_data;
	ZN_TEST_ASSERT(serialize_instance_block_data(src_data, serialized_data));
	InstanceBlockData dst_data;
	ZN_TEST_ASSERT(deserialize_instance_block_data(dst_data, to_span_const(serialized_data)));

	ZN_TEST_ASSERT(dst_data.layers.size() == 1);
	ZN_TEST_ASSERT(dst_data.layers[0].instances.size() == layer.instances.size());
	for (unsigned int i = 0; i < layer.instances.size(); ++i) {
		// Negative positions are not supported by the format, they move to the side of the block
		const Vector3f expected = math::max(positions[i], Vector3f(0, 0, 0));
		ZN_TEST_ASSERT(math::distance(dst_data.layers[0].instances[i].transform.origin, expected) < 0.01f);
	}
}

void test_instance_data_positions_far_from_block() {
	const float block_size = 16;
	const float infinity = std::numeric_limits<float>::infinity();
	const float not_a_number = std::numeric_limits<float>::quiet_NaN();
	const Vector3f positions[] = { Vector3f(1.1f, 2.2f, 3.3f),
								   Vector3f(4, 1000000, 5),
								   Vector3f(not_a_number, 6, infinity),
								   Vector3f(7.7f, 8.8f, -infinity) };
	const float max_position = block_size * InstanceBlockData::MAX_POSITION_RANGE_FACTOR;
	const Vector3f expected_positions[] = {
		positions[0], Vector3f(4, max_position, 5), Vector3f(0, 6, max_position), Vector3f(7.7f, 8.8f, 0)
	};
	InstanceBlockData src_data;
	src_data.position_range = block_size;
	InstanceBlockData::LayerData layer;
	layer.id = 1;
	layer.scale_min = 1.f;
	layer.scale_max = 1.f;
	for (const Vector3f &position : positions) {
		InstanceBlockData::InstanceData d;
		d.transform.origin = position;
		layer.instances.push_back(d);
	}
	src_data.layers.push_back(layer);

	StdVector<uint8_t> serialized_data;
	ZN_TEST_ASSERT(serialize_instance_block_data(src_data, serialized_data));
	InstanceBlockData dst_data;
	ZN_TEST_ASSERT(deserialize_instance_block_data(dst_data, to_span_const(serialized_data)));

	ZN_TEST_ASSERT(dst_data.layers.size() == 1);
	ZN_TEST_ASSERT(dst_data.layers[0].instances.size() == layer.instances.size());
	for (unsigned int i = 0; i < layer.instances.size(); ++i) {
		// The others must stay precise
		const Vector3f position = dst_data.layers[0].instances[i].transform.origin;
		ZN_TEST_ASSERT(math::distance(position, expected_positions[i]) < 0.01f);
	}
}

namespace {
// Two items with 3 and 2 instances
StdVector<uint8_t> serialize_test_instances() {
	InstanceBlockData data;
	data.position_range = 16;
	for (unsigned int i = 0; i < 2; ++i) {
		InstanceBlockData::LayerData layer;
		layer.id = i + 1;
		layer.scale_min = 1.f;
		layer.scale_max = 2.f;
		layer.instances.resize(3 - i);
		data.layers.push_back(layer);
	}
	StdVector<uint8_t> bytes;
	ZN_TEST_ASSERT_V(serialize_instance_block_data(data, bytes), bytes);
	return bytes;
}

// Where the format of the instances of the first item is
const unsigned int TEST_INSTANCE_FORMAT_POSITION = 6 + 12;
} // namespace

// Damaged data must be recognized without reading outside of it
void test_instance_data_damaged() {
	const StdVector<uint8_t> bytes = serialize_test_instances();
	bool is_damaged = true;
	{
		InstanceBlockData data;
		ZN_TEST_ASSERT(deserialize_instance_block_data(data, to_span_const(bytes), &is_damaged));
		ZN_TEST_ASSERT(!is_damaged);
		ZN_TEST_ASSERT(data.layers.size() == 2 && data.layers[1].instances.size() == 2);
	}

	const auto check_damaged = [](const StdVector<uint8_t> &damaged_bytes) {
		// A copy with the exact size, so that tools can find reads past the end
		const StdVector<uint8_t> copy(damaged_bytes.begin(), damaged_bytes.end());
		InstanceBlockData data;
		bool is_copy_damaged = false;
		ZN_TEST_ASSERT(!deserialize_instance_block_data(data, to_span_const(copy), &is_copy_damaged));
		ZN_TEST_ASSERT(is_copy_damaged);
	};

	for (size_t size = 0; size < bytes.size(); ++size) {
		check_damaged(StdVector<uint8_t>(bytes.begin(), bytes.begin() + size));
	}
	{
		StdVector<uint8_t> wrong_end = bytes;
		wrong_end.back() ^= 1;
		check_damaged(wrong_end);
		// Damaged in more than one place
		wrong_end[TEST_INSTANCE_FORMAT_POSITION] = 100;
		check_damaged(wrong_end);
	}
	{
		// More instances than there are
		StdVector<uint8_t> wrong_count = bytes;
		wrong_count[6 + 2] = 0xff;
		wrong_count[6 + 3] = 0xff;
		check_damaged(wrong_count);
	}

	StdVector<uint8_t> compressed;
	StdVector<uint8_t> decompressed;
	for (const CompressedData::Compression compression :
		 { CompressedData::COMPRESSION_LZ4, CompressedData::COMPRESSION_ZSTD }) {
		ZN_TEST_ASSERT(CompressedData::compress(to_span_const(bytes), compressed, compression));
		ZN_TEST_ASSERT(CompressedData::decompress(to_span_const(compressed), decompressed));
		ZN_TEST_ASSERT(decompressed == bytes);
		for (size_t size = 0; size < compressed.size(); ++size) {
			const StdVector<uint8_t> truncated(compressed.begin(), compressed.begin() + size);
			ZN_TEST_ASSERT(!CompressedData::decompress(to_span_const(truncated), decompressed));
		}
		{
			// Asks for 4 Gb
			StdVector<uint8_t> wrong_size = compressed;
			for (unsigned int i = 1; i < 5; ++i) {
				wrong_size[i] = 0xff;
			}
			decompressed.clear();
			ZN_TEST_ASSERT(!CompressedData::decompress(to_span_const(wrong_size), decompressed));
			ZN_TEST_ASSERT(decompressed.size() == 0);
		}
		// The highest compression that is possible is not taken for damage
		const StdVector<uint8_t> zeros(20000000, 0);
		ZN_TEST_ASSERT(CompressedData::compress(to_span_const(zeros), compressed, compression));
		ZN_TEST_ASSERT(CompressedData::decompress(to_span_const(compressed), decompressed));
		ZN_TEST_ASSERT(decompressed == zeros);
	}
	{
		ZN_TEST_ASSERT(CompressedData::compress(Span<const uint8_t>(), compressed, CompressedData::COMPRESSION_LZ4));
		ZN_TEST_ASSERT(CompressedData::decompress(to_span_const(compressed), decompressed));
		ZN_TEST_ASSERT(decompressed.size() == 0);
	}
}

// What a newer version saved can't be read, but it must not be taken for damage, because that could be overwritten
void test_instance_data_of_newer_version() {
	const unsigned int positions[] = { 0, TEST_INSTANCE_FORMAT_POSITION };
	for (const unsigned int position : positions) {
		StdVector<uint8_t> bytes = serialize_test_instances();
		bytes[position] = 100;
		InstanceBlockData data;
		bool is_damaged = true;
		ZN_TEST_ASSERT(!deserialize_instance_block_data(data, to_span_const(bytes), &is_damaged));
		ZN_TEST_ASSERT(!is_damaged);
	}
	// It can also be shorter than what this version saves
	for (size_t size = 1; size < 10; ++size) {
		const StdVector<uint8_t> bytes(size, 100);
		InstanceBlockData data;
		bool is_damaged = true;
		ZN_TEST_ASSERT(!deserialize_instance_block_data(data, to_span_const(bytes), &is_damaged));
		ZN_TEST_ASSERT(!is_damaged);
	}
}

// More than the format can have must not be saved, because it could not be read
void test_instance_data_too_large() {
	const auto check = [](const unsigned int layer_count, const unsigned int instance_count, const bool expected) {
		InstanceBlockData data;
		data.position_range = 16;
		data.layers.resize(layer_count);
		for (unsigned int i = 0; i < layer_count; ++i) {
			data.layers[i].id = i;
			data.layers[i].scale_min = 1.f;
			data.layers[i].scale_max = 2.f;
		}
		data.layers.back().instances.resize(instance_count);

		StdVector<uint8_t> bytes;
		ZN_TEST_ASSERT(serialize_instance_block_data(data, bytes) == expected);
		if (!expected) {
			ZN_TEST_ASSERT(bytes.size() == 0);
			return;
		}
		InstanceBlockData read_data;
		ZN_TEST_ASSERT(deserialize_instance_block_data(read_data, to_span_const(bytes)));
		ZN_TEST_ASSERT(read_data.layers.size() == layer_count);
		ZN_TEST_ASSERT(read_data.layers.back().instances.size() == instance_count);
	};
	check(255, 1, true);
	check(256, 1, false);
	check(1, 65535, true);
	check(1, 65536, false);
}

void test_instance_data_serialization() {
	struct L {
		static InstanceBlockData::InstanceData create_instance(
				const float x,
				const float y,
				const float z,
				const float rotx,
				const float roty,
				const float rotz,
				const float scale
		) {
			InstanceBlockData::InstanceData d;
			d.transform = to_transform3f(Transform3D(
					Basis().rotated(Vector3(rotx, roty, rotz)).scaled(Vector3(scale, scale, scale)), Vector3(x, y, z)
			));
			return d;
		}
	};

	// Create some example data
	InstanceBlockData src_data;
	{
		src_data.position_range = 30;
		{
			InstanceBlockData::LayerData layer;
			layer.id = 1;
			layer.scale_min = 1.f;
			layer.scale_max = 1.f;
			layer.instances.push_back(L::create_instance(0, 0, 0, 0, 0, 0, 1));
			layer.instances.push_back(L::create_instance(10, 0, 0, 3.14, 0, 0, 1));
			layer.instances.push_back(L::create_instance(0, 20, 0, 0, 3.14, 0, 1));
			layer.instances.push_back(L::create_instance(0, 0, 30, 0, 0, 3.14, 1));
			src_data.layers.push_back(layer);
		}
		{
			InstanceBlockData::LayerData layer;
			layer.id = 2;
			layer.scale_min = 1.f;
			layer.scale_max = 4.f;
			layer.instances.push_back(L::create_instance(0, 1, 0, 0, 0, 0, 1));
			layer.instances.push_back(L::create_instance(20, 1, 0, -2.14, 0, 0, 2));
			layer.instances.push_back(L::create_instance(0, 20, 0, 0, -2.14, 0, 3));
			layer.instances.push_back(L::create_instance(0, 1, 20, -1, 0, 2.14, 4));
			src_data.layers.push_back(layer);
		}
	}

	StdVector<uint8_t> serialized_data;

	ZN_TEST_ASSERT(serialize_instance_block_data(src_data, serialized_data));

	InstanceBlockData dst_data;
	ZN_TEST_ASSERT(deserialize_instance_block_data(dst_data, to_span_const(serialized_data)));

	// Compare blocks
	ZN_TEST_ASSERT(src_data.layers.size() == dst_data.layers.size());
	ZN_TEST_ASSERT(dst_data.position_range >= 0.f);
	ZN_TEST_ASSERT(dst_data.position_range == src_data.position_range);

	const float distance_error = math::max(src_data.position_range, InstanceBlockData::POSITION_RANGE_MINIMUM) /
			float(InstanceBlockData::POSITION_RESOLUTION);

	// Compare layers
	for (unsigned int layer_index = 0; layer_index < dst_data.layers.size(); ++layer_index) {
		const InstanceBlockData::LayerData &src_layer = src_data.layers[layer_index];
		const InstanceBlockData::LayerData &dst_layer = dst_data.layers[layer_index];

		ZN_TEST_ASSERT(src_layer.id == dst_layer.id);
		if (src_layer.scale_max - src_layer.scale_min < InstanceBlockData::SIMPLE_11B_V1_SCALE_RANGE_MINIMUM) {
			ZN_TEST_ASSERT(src_layer.scale_min == dst_layer.scale_min);
		} else {
			ZN_TEST_ASSERT(src_layer.scale_min == dst_layer.scale_min);
			ZN_TEST_ASSERT(src_layer.scale_max == dst_layer.scale_max);
		}
		ZN_TEST_ASSERT(src_layer.instances.size() == dst_layer.instances.size());

		const float scale_error =
				math::max(
						src_layer.scale_max - src_layer.scale_min, InstanceBlockData::SIMPLE_11B_V1_SCALE_RANGE_MINIMUM
				) /
				float(InstanceBlockData::SIMPLE_11B_V1_SCALE_RESOLUTION);

		const float rotation_error = 2.f / float(InstanceBlockData::SIMPLE_11B_V1_QUAT_RESOLUTION);

		// Compare instances
		for (unsigned int instance_index = 0; instance_index < src_layer.instances.size(); ++instance_index) {
			const InstanceBlockData::InstanceData &src_instance = src_layer.instances[instance_index];
			const InstanceBlockData::InstanceData &dst_instance = dst_layer.instances[instance_index];

			ZN_TEST_ASSERT(
					math::distance(src_instance.transform.origin, dst_instance.transform.origin) <= distance_error
			);

			const Basis src_basis = to_basis3(src_instance.transform.basis);
			const Basis dst_basis = to_basis3(dst_instance.transform.basis);

			const Vector3 src_scale = src_basis.get_scale();
			const Vector3 dst_scale = src_basis.get_scale();
			ZN_TEST_ASSERT(src_scale.distance_to(dst_scale) <= scale_error);

			// Had to normalize here because Godot doesn't want to give you a Quat if the basis is scaled (even
			// uniformly)
			const Quaternion src_rot = src_basis.orthonormalized().get_quaternion();
			const Quaternion dst_rot = dst_basis.orthonormalized().get_quaternion();
			const float rot_dx = Math::abs(src_rot.x - dst_rot.x);
			const float rot_dy = Math::abs(src_rot.y - dst_rot.y);
			const float rot_dz = Math::abs(src_rot.z - dst_rot.z);
			const float rot_dw = Math::abs(src_rot.w - dst_rot.w);
			ZN_TEST_ASSERT(rot_dx <= rotation_error);
			ZN_TEST_ASSERT(rot_dy <= rotation_error);
			ZN_TEST_ASSERT(rot_dz <= rotation_error);
			ZN_TEST_ASSERT(rot_dw <= rotation_error);
		}
	}
}

// Blocks are loaded and saved again each time something in them changes, which must not move instances step by step
void test_instance_data_saved_many_times() {
	InstanceBlockData src_data;
	src_data.position_range = 16.f;
	{
		InstanceBlockData::LayerData layer;
		layer.id = 1;
		layer.scale_min = 0.5f;
		layer.scale_max = 2.f;
		for (unsigned int i = 0; i < 100; ++i) {
			const Basis basis = Basis(Vector3(1, i % 7, i % 3).normalized(), 0.06 * i).scaled(Vector3(1, 1, 1));
			InstanceBlockData::InstanceData instance;
			instance.transform = Transform3f(to_basis3f(basis * (0.6 + 0.013 * i)), Vector3f(0.15f * i, 8.f, 1.f));
			layer.instances.push_back(instance);
		}
		src_data.layers.push_back(layer);
	}

	InstanceBlockData data;
	src_data.copy_to(data);
	for (unsigned int i = 0; i < 100; ++i) {
		StdVector<uint8_t> serialized_data;
		ZN_TEST_ASSERT(serialize_instance_block_data(data, serialized_data));
		ZN_TEST_ASSERT(deserialize_instance_block_data(data, to_span_const(serialized_data)));
	}

	ZN_TEST_ASSERT(data.layers.size() == 1);
	ZN_TEST_ASSERT(data.layers[0].instances.size() == src_data.layers[0].instances.size());
	for (unsigned int i = 0; i < data.layers[0].instances.size(); ++i) {
		const Transform3f &src = src_data.layers[0].instances[i].transform;
		const Transform3f &dst = data.layers[0].instances[i].transform;
		ZN_TEST_ASSERT(math::distance(src.origin, dst.origin) < 0.05f);
		// Rotation and scale
		ZN_TEST_ASSERT(math::distance(src.basis.xform(Vector3f(1, 0, 0)), dst.basis.xform(Vector3f(1, 0, 0))) < 0.05f);
		ZN_TEST_ASSERT(math::distance(src.basis.xform(Vector3f(0, 1, 0)), dst.basis.xform(Vector3f(0, 1, 0))) < 0.05f);
	}
}

void test_voxel_stream_memory_instances() {
	Ref<VoxelStreamMemory> stream;
	stream.instantiate();

	struct L {
		static VoxelStream::InstancesQueryData load(VoxelStreamMemory &p_stream, const Vector3i position) {
			VoxelStream::InstancesQueryData q{ nullptr, position, 0, VoxelStream::RESULT_ERROR };
			p_stream.load_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
			return q;
		}
	};

	const Vector3i position(1, 2, 3);
	{
		UniquePtr<InstanceBlockData> data = make_unique_instance<InstanceBlockData>();
		data->position_range = 16;
		InstanceBlockData::LayerData layer;
		layer.id = 5;
		layer.scale_min = 1.f;
		layer.scale_max = 1.f;
		layer.instances.push_back(InstanceBlockData::InstanceData());
		data->layers.push_back(layer);
		VoxelStream::InstancesQueryData q{ std::move(data), position, 0, VoxelStream::RESULT_BLOCK_FOUND };
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&q, 1));
	}

	const VoxelStream::InstancesQueryData saved = L::load(**stream, position);
	ZN_TEST_ASSERT(saved.result == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(saved.data != nullptr);
	ZN_TEST_ASSERT(saved.data->layers.size() == 1);
	ZN_TEST_ASSERT(saved.data->layers[0].id == 5);
	ZN_TEST_ASSERT(saved.data->layers[0].instances.size() == 1);

	const VoxelStream::InstancesQueryData not_saved = L::load(**stream, Vector3i());
	ZN_TEST_ASSERT(not_saved.result == VoxelStream::RESULT_BLOCK_NOT_FOUND);
}

// A block can be saved while some of its items are still loading. The saved instances of these must not get lost, also
// if the block loads again from the cache.
void test_instance_layers_to_keep() {
	const Vector3i block_pos(1, 2, 3);
	const unsigned int block_size = 16;

	struct L {
		static void add_layer(InstanceBlockData &data, const uint16_t id, const unsigned int instance_count) {
			InstanceBlockData::LayerData layer;
			layer.id = id;
			layer.scale_min = 1.f;
			layer.scale_max = 1.f;
			layer.instances.resize(instance_count);
			data.layers.push_back(layer);
		}
	};

	Ref<VoxelStreamMemory> stream;
	stream.instantiate();
	{
		VoxelStream::InstancesQueryData query{
			make_unique_instance<InstanceBlockData>(), block_pos, 0, VoxelStream::RESULT_BLOCK_FOUND
		};
		query.data->position_range = block_size;
		L::add_layer(*query.data, 1, 10);
		L::add_layer(*query.data, 2, 20);
		L::add_layer(*query.data, 4, 30);
		L::add_layer(*query.data, 5, 40);
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&query, 1));
	}

	// Item 1 changed, item 2 was loading, item 3 was loading and has nothing saved, item 4 is not in the library, item
	// 5 is not persistent anymore
	InstanceBlockData data;
	data.position_range = block_size;
	L::add_layer(data, 1, 5);
	data.keep_other_layers = true;
	data.layer_ids_to_drop.push_back(5);

	{
		std::shared_ptr<InstancerQuickReloadingCache> cache = make_shared_instance<InstancerQuickReloadingCache>();
		UniquePtr<InstanceBlockData> cached_data = make_unique_instance<InstanceBlockData>();
		data.copy_to(*cached_data);
		cache->map[block_pos] = { std::move(cached_data), 1 };

		std::shared_ptr<InstancerTaskOutputQueue> output_queue = make_shared_instance<InstancerTaskOutputQueue>();
		StdVector<uint16_t> pending_layer_ids;
		pending_layer_ids.push_back(1);
		pending_layer_ids.push_back(2);
		pending_layer_ids.push_back(3);
		LoadInstanceChunkTask task(
				output_queue,
				stream,
				Ref<VoxelGenerator>(),
				cache,
				Ref<VoxelInstanceLibrary>(),
				Array(),
				-1,
				-1,
				block_pos,
				0,
				block_size,
				block_size,
				UP_MODE_POSITIVE_Y,
				1,
				std::move(pending_layer_ids)
		);
		ThreadedTaskContext context(0, TaskPriority());
		task.run(context);

		// None for item 4, which was not requested
		ZN_TEST_ASSERT(output_queue->results.size() == 3);
		for (const InstanceLoadingTaskOutput &output : output_queue->results) {
			ZN_TEST_ASSERT(output.nothing_to_load == (output.layer_id == 3));
			if (output.layer_id == 1) {
				ZN_TEST_ASSERT(output.transforms.size() == 5);
			} else if (output.layer_id == 2) {
				ZN_TEST_ASSERT(output.transforms.size() == 20);
			}
		}
	}

	ZN_TEST_ASSERT(load_instance_layers_to_keep(**stream, block_pos, 0, data));
	ZN_TEST_ASSERT(!data.keep_other_layers);
	ZN_TEST_ASSERT(data.layer_ids_to_drop.size() == 0);
	ZN_TEST_ASSERT(data.layers.size() == 3);
	ZN_TEST_ASSERT(data.layers[0].id == 1);
	ZN_TEST_ASSERT(data.layers[0].instances.size() == 5);
	ZN_TEST_ASSERT(data.layers[1].id == 2);
	ZN_TEST_ASSERT(data.layers[1].instances.size() == 20);
	ZN_TEST_ASSERT(data.layers[2].id == 4);
	ZN_TEST_ASSERT(data.layers[2].instances.size() == 30);
}

// If the instances to keep can't be read, saving the block without them would lose them
void test_instance_layers_to_keep_with_failed_read() {
	class FailingStream : public VoxelStreamMemory {
	public:
		void load_instance_blocks(Span<InstancesQueryData> out_blocks) override {
			if (fail_loads) {
				for (InstancesQueryData &query : out_blocks) {
					query.result = RESULT_ERROR;
				}
				return;
			}
			VoxelStreamMemory::load_instance_blocks(out_blocks);
		}

		bool fail_loads = false;
	};

	const Vector3i block_pos(1, 2, 3);
	const unsigned int block_size = 16;

	struct L {
		static UniquePtr<InstanceBlockData> create_data(const uint16_t layer_id, const unsigned int instance_count) {
			InstanceBlockData::LayerData layer;
			layer.id = layer_id;
			layer.scale_min = 1.f;
			layer.scale_max = 1.f;
			layer.instances.resize(instance_count);
			UniquePtr<InstanceBlockData> data = make_unique_instance<InstanceBlockData>();
			data->position_range = block_size;
			data->layers.push_back(layer);
			return data;
		}

		static unsigned int get_saved_count(VoxelStream &stream, const Vector3i position, const uint16_t layer_id) {
			VoxelStream::InstancesQueryData query{ nullptr, position, 0, VoxelStream::RESULT_ERROR };
			stream.load_instance_blocks(Span<VoxelStream::InstancesQueryData>(&query, 1));
			ZN_TEST_ASSERT_V(query.result == VoxelStream::RESULT_BLOCK_FOUND && query.data != nullptr, 0);
			for (const InstanceBlockData::LayerData &layer : query.data->layers) {
				if (layer.id == layer_id) {
					return layer.instances.size();
				}
			}
			return 0;
		}
	};

	Ref<FailingStream> stream;
	stream.instantiate();
	{
		VoxelStream::InstancesQueryData query{ L::create_data(2, 20), block_pos, 0, VoxelStream::RESULT_BLOCK_FOUND };
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&query, 1));
	}

	std::shared_ptr<StreamingDependency> stream_dependency;
	StreamingDependency::reset(stream_dependency, stream, Ref<VoxelGenerator>());
	ThreadedTaskContext context(0, TaskPriority());

	// Item 1 changed, item 2 was loading
	const auto save = [&](const unsigned int instance_count) {
		UniquePtr<InstanceBlockData> data = L::create_data(1, instance_count);
		data->keep_other_layers = true;
		std::shared_ptr<AsyncDependencyTracker> tracker = make_shared_instance<AsyncDependencyTracker>(1);
		SaveBlockDataTask task(VolumeID(), block_pos, 0, std::move(data), stream_dependency, tracker, false);
		task.run(context);
		ZN_TEST_ASSERT_V(tracker->is_complete(), false);
		// Tells the instancer to save it again
		ZN_TEST_ASSERT_V(
				stream_dependency->save_tracker->is_failed({ block_pos, 0, true }, task.get_save_id()) ==
						tracker->has_failed(),
				false
		);
		return !tracker->has_failed();
	};

	stream->fail_loads = true;
	ZN_TEST_ASSERT(!save(10));
	{
		// Loading what was not saved gives it, and tells that the other item is not known
		std::shared_ptr<InstancerQuickReloadingCache> cache = make_shared_instance<InstancerQuickReloadingCache>();
		UniquePtr<InstanceBlockData> cached_data = L::create_data(1, 10);
		cached_data->keep_other_layers = true;
		cache->map[block_pos] = { std::move(cached_data), 1 };

		std::shared_ptr<InstancerTaskOutputQueue> output_queue = make_shared_instance<InstancerTaskOutputQueue>();
		StdVector<uint16_t> pending_layer_ids;
		pending_layer_ids.push_back(1);
		pending_layer_ids.push_back(2);
		LoadInstanceChunkTask task(
				output_queue,
				stream,
				Ref<VoxelGenerator>(),
				cache,
				Ref<VoxelInstanceLibrary>(),
				Array(),
				-1,
				-1,
				block_pos,
				0,
				block_size,
				block_size,
				UP_MODE_POSITIVE_Y,
				1,
				std::move(pending_layer_ids)
		);
		task.run(context);
		ZN_TEST_ASSERT(output_queue->results.size() == 2);
		for (const InstanceLoadingTaskOutput &output : output_queue->results) {
			ZN_TEST_ASSERT(!output.nothing_to_load);
			ZN_TEST_ASSERT(output.read_failed == (output.layer_id == 2));
			ZN_TEST_ASSERT(output.transforms.size() == (output.layer_id == 1 ? 10 : 0));
		}
	}
	stream->fail_loads = false;
	ZN_TEST_ASSERT(L::get_saved_count(**stream, block_pos, 1) == 0);
	ZN_TEST_ASSERT(L::get_saved_count(**stream, block_pos, 2) == 20);

	ZN_TEST_ASSERT(save(5));
	ZN_TEST_ASSERT(L::get_saved_count(**stream, block_pos, 1) == 5);
	ZN_TEST_ASSERT(L::get_saved_count(**stream, block_pos, 2) == 20);
}

// Items that can have saved instances in a data block that could not be read must not count as loaded
void test_instance_loading_with_failed_read() {
	// One of 8 data blocks can't be read
	class FailingStream : public VoxelStreamMemory {
	public:
		void load_instance_blocks(Span<InstancesQueryData> out_blocks) override {
			VoxelStreamMemory::load_instance_blocks(out_blocks);
			for (InstancesQueryData &query : out_blocks) {
				if (query.position_in_blocks == Vector3i(1, 0, 0)) {
					query.result = RESULT_ERROR;
					query.is_damaged = is_damaged;
				}
			}
		}

		bool is_damaged = false;
	};

	Ref<FailingStream> stream;
	stream.instantiate();
	{
		UniquePtr<InstanceBlockData> data = make_unique_instance<InstanceBlockData>();
		data->position_range = 16;
		InstanceBlockData::LayerData layer;
		layer.id = 2;
		layer.instances.resize(4);
		data->layers.push_back(layer);
		VoxelStream::InstancesQueryData query{ std::move(data), Vector3i(), 0, VoxelStream::RESULT_BLOCK_FOUND };
		stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&query, 1));
	}

	const auto load = [&stream](const uint8_t octants_in_bounds) {
		// Item 1 is known everywhere
		StdVector<KeptInstanceLayer> kept_layers;
		kept_layers.push_back(KeptInstanceLayer());
		kept_layers[0].layer_id = 1;
		kept_layers[0].octant_mask = 0xff;
		kept_layers[0].transforms.resize(3);

		std::shared_ptr<InstancerTaskOutputQueue> output_queue = make_shared_instance<InstancerTaskOutputQueue>();
		StdVector<uint16_t> pending_layer_ids;
		pending_layer_ids.push_back(1);
		pending_layer_ids.push_back(2);
		pending_layer_ids.push_back(3);
		LoadInstanceChunkTask task(
				output_queue,
				stream,
				Ref<VoxelGenerator>(),
				nullptr,
				Ref<VoxelInstanceLibrary>(),
				Array(),
				-1,
				-1,
				Vector3i(),
				0,
				32,
				16,
				UP_MODE_POSITIVE_Y,
				1,
				std::move(pending_layer_ids),
				octants_in_bounds,
				std::move(kept_layers)
		);
		ThreadedTaskContext context(0, TaskPriority());
		task.run(context);
		return output_queue;
	};

	const auto check_loaded = [](const InstancerTaskOutputQueue &queue) {
		ZN_TEST_ASSERT(queue.results.size() == 3);
		for (const InstanceLoadingTaskOutput &output : queue.results) {
			ZN_TEST_ASSERT(!output.read_failed);
			ZN_TEST_ASSERT(output.nothing_to_load == (output.layer_id == 3));
			if (output.layer_id == 2) {
				ZN_TEST_ASSERT(output.transforms.size() == 4);
				ZN_TEST_ASSERT(output.edited_mask == 1);
			}
		}
	};

	{
		const std::shared_ptr<InstancerTaskOutputQueue> queue = load(0xff);
		ZN_TEST_ASSERT(queue->results.size() == 3);
		for (const InstanceLoadingTaskOutput &output : queue->results) {
			ZN_TEST_ASSERT(output.read_failed == (output.layer_id != 1));
			ZN_TEST_ASSERT(!output.nothing_to_load);
			ZN_TEST_ASSERT(output.transforms.size() == (output.layer_id == 1 ? 3 : 0));
		}
	}
	// Nothing is loaded or saved outside of the bounds, so it does not matter there
	check_loaded(*load(0xff & ~(1 << 1)));
	// What is damaged stays lost, so the block is like one that was never saved
	stream->is_damaged = true;
	check_loaded(*load(0xff));
}

void test_instance_ground_finder() {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	{
		Ref<VoxelBlockyModelEmpty> air;
		air.instantiate();
		library->add_model(air);
		Ref<VoxelBlockyModelCube> cube;
		cube.instantiate();
		library->add_model(cube);
	}
	library->bake();

	Ref<VoxelMesherBlocky> mesher_blocky;
	mesher_blocky.instantiate();
	Ref<VoxelMesherCubes> mesher_cubes;
	mesher_cubes.instantiate();

	VoxelData data;
#ifdef VOXEL_ENABLE_SMOOTH_MESHING
	{
		// SDF is still used where it was before
		Ref<VoxelMesherTransvoxel> mesher_transvoxel;
		mesher_transvoxel.instantiate();
		InstanceGroundFinder finder(data, mesher_transvoxel);
		ZN_TEST_ASSERT(finder.get_mode() == InstanceGroundFinder::MODE_SDF);
	}
#endif
	{
		// It is not known what is in the voxels without a library
		InstanceGroundFinder finder(data, mesher_blocky);
		ZN_TEST_ASSERT(finder.get_mode() == InstanceGroundFinder::MODE_UNKNOWN);
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(), Vector3(0, 1, 0), Vector3i(), 0, Box3i(-1, -1, -1, 2, 2, 2)));
	}
	mesher_blocky->set_library(library);

	data.set_streaming_enabled(true);
	data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	const int block_size = data.get_block_size();
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(block_size));
	const Vector3i solid(4, 5, 6);
	voxels->set_voxel(1, solid, VoxelBuffer::CHANNEL_TYPE);
	voxels->set_voxel(1, solid, VoxelBuffer::CHANNEL_COLOR);
	ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));

	const Ref<VoxelMesher> meshers[] = { mesher_blocky, mesher_cubes };
	for (const Ref<VoxelMesher> &mesher : meshers) {
		InstanceGroundFinder finder(data, mesher);
		const Box3i box(Vector3i(), Vector3iUtil::create(block_size));
		const Vector3 up(0, 1, 0);
		InstanceGroundFinder::Placement placement;
		placement.is_offset_known = true;
		finder.set_placement(placement);

		// On top, slightly inside or above because of rounding, at a side, and below
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 5.998, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6.002, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4, 5.5, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(5, 5.5, 6.5), Vector3(1, 0, 0), Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 5, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 5, 6.5), -up, Vector3i(), 0, box));
		// Positions are relative to the origin
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(0.5, 1, 0.5), up, solid, 0, box));
		// Next to it
		ZN_TEST_ASSERT(finder.is_floating(Vector3(3.5, 6, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(finder.is_floating(Vector3(4.5, 7, 6.5), up, Vector3i(), 0, box));
		// The ground is one voxel away from the edited ones, or further
		ZN_TEST_ASSERT(finder.is_floating(Vector3(3.5, 6, 6.5), up, Vector3i(), 0, Box3i(3, 5, 6, 1, 1, 1)));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(3.5, 6, 6.5), up, Vector3i(), 0, Box3i(3, 1, 6, 1, 1, 1)));
		// Not loaded
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(-4.5, 6, 6.5), up, Vector3i(), 0, Box3i(-8, 0, 0, 8, 8, 8)));

		// The mesh of LOD 1 has a voxel from (4, 4, 6) to (6, 6, 8), made from the one at (4, 4, 6), which is empty.
		// The one at LOD 0 is still there.
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6, 6.5), up, Vector3i(), 1, box));
		ZN_TEST_ASSERT(finder.is_floating(Vector3(5.5, 6, 7.5), up, Vector3i(), 1, box));

		placement.offset = 0.75f;
		finder.set_placement(placement);
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6.75, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(finder.is_floating(Vector3(4.5, 7.5, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(finder.is_floating(Vector3(4.5, 6.75, 6.5), -up, Vector3i(), 0, box));
		placement.can_be_flipped = true;
		finder.set_placement(placement);
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6.75, 6.5), -up, Vector3i(), 0, box));

		// Without knowing how far instances are from the surface
		finder.set_placement(InstanceGroundFinder::Placement());
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(!finder.is_floating(Vector3(4.5, 6.75, 6.5), up, Vector3i(), 0, box));
		ZN_TEST_ASSERT(finder.is_floating(Vector3(4.5, 7.5, 6.5), up, Vector3i(), 0, box));
	}
}

namespace {

Ref<VoxelBlockyModelMesh> make_mesh_model(Span<const Vector3> p_positions, Span<const int> p_indices) {
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedInt32Array indices;
	for (const Vector3 &position : p_positions) {
		positions.push_back(position);
		normals.push_back(Vector3(0, 1, 0));
	}
	for (const int index : p_indices) {
		indices.push_back(index);
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = positions;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_INDEX] = indices;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(mesh);
	return model;
}

Ref<VoxelBlockyModelMesh> make_box_model(const Vector3 a, const Vector3 b) {
	const Vector3 positions[] = {
		Vector3(a.x, a.y, a.z), Vector3(b.x, a.y, a.z), Vector3(b.x, a.y, b.z), Vector3(a.x, a.y, b.z),
		Vector3(a.x, b.y, a.z), Vector3(b.x, b.y, a.z), Vector3(b.x, b.y, b.z), Vector3(a.x, b.y, b.z),
	};
	const int indices[] = {
		0, 1, 2, 0, 2, 3, // Bottom
		4, 5, 6, 4, 6, 7, // Top
		0, 1, 5, 0, 5, 4, // Negative Z
		3, 2, 6, 3, 6, 7, // Positive Z
		0, 3, 7, 0, 7, 4, // Negative X
		1, 2, 6, 1, 6, 5, // Positive X
	};
	return make_mesh_model(
			Span<const Vector3>(positions, std::size(positions)), Span<const int>(indices, std::size(indices))
	);
}

// Two vertical quads along the diagonals of the voxel, which almost touch its sides
Ref<VoxelBlockyModelMesh> make_plant_model() {
	const real_t a = 0.005f;
	const real_t b = 0.995f;
	const Vector3 positions[] = {
		Vector3(a, 0, a), Vector3(b, 0, b), Vector3(b, 0.9, b), Vector3(a, 0.9, a),
		Vector3(a, 0, b), Vector3(b, 0, a), Vector3(b, 0.9, a), Vector3(a, 0.9, b),
	};
	const int indices[] = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
	return make_mesh_model(
			Span<const Vector3>(positions, std::size(positions)), Span<const int>(indices, std::size(indices))
	);
}

} // namespace

// Models that are larger than their voxel, or slightly smaller
void test_instance_ground_finder_models() {
	enum ModelID { AIR, CUBE, HIGH_2, HIGH_3, WIDE, NEGATIVE, INSET_SIDES, INSET_BOTTOM, PLANT };

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	{
		Ref<VoxelBlockyModelEmpty> air;
		air.instantiate();
		library->add_model(air);
		Ref<VoxelBlockyModelCube> cube;
		cube.instantiate();
		library->add_model(cube);
	}
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);

	VoxelData data;
	data.set_streaming_enabled(true);
	data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	const Vector3i block_size = Vector3iUtil::create(data.get_block_size());
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(block_size);
	ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));

	const Vector3i voxel(6, 6, 6);
	const Vector3 up(0, 1, 0);
	const Box3i block_box(Vector3i(), block_size);
	InstanceGroundFinder::Placement placement;
	placement.is_offset_known = true;

	const auto is_floating = [&](const Vector3 position, const Box3i edited_box) {
		InstanceGroundFinder finder(data, mesher);
		finder.set_placement(placement);
		return finder.is_floating(position, up, voxel, 0, edited_box);
	};

	// It is not known what is in the voxels before the library is baked
	ZN_TEST_ASSERT(!is_floating(Vector3(0.5, 1, 0.5), block_box));

	library->add_model(make_box_model(Vector3(0, 0, 0), Vector3(1, 2, 1)));
	library->add_model(make_box_model(Vector3(0, 0, 0), Vector3(1, 3.5, 1)));
	library->add_model(make_box_model(Vector3(0, 0, 0), Vector3(3, 1, 1)));
	library->add_model(make_box_model(Vector3(-2.5, 0, 0), Vector3(1, 1, 1)));
	library->add_model(make_box_model(Vector3(0.005, 0, 0.005), Vector3(0.995, 1, 0.995)));
	library->add_model(make_box_model(Vector3(0, 0.005, 0), Vector3(1, 1, 1)));
	library->add_model(make_plant_model());
	library->bake();

	struct Case {
		ModelID model;
		// Relative to the voxel
		Vector3 position;
	};
	const Case cases[] = {
		{ HIGH_2, Vector3(0.5, 2, 0.5) },
		{ HIGH_2, Vector3(0.5, 2.004, 0.5) },
		{ HIGH_2, Vector3(1, 1.5, 0.5) },
		{ HIGH_3, Vector3(0.5, 3.5, 0.5) },
		{ HIGH_3, Vector3(0, 2.7, 0.5) },
		{ WIDE, Vector3(3, 0.5, 0.5) },
		{ WIDE, Vector3(2.5, 1, 0.5) },
		{ WIDE, Vector3(2.5, 0, 0.5) },
		{ NEGATIVE, Vector3(-2.5, 0.5, 0.5) },
		{ NEGATIVE, Vector3(-2.2, 1, 0.5) },
		{ INSET_SIDES, Vector3(0.005, 0.5, 0.5) },
		{ INSET_SIDES, Vector3(0.5, 0.5, 0.995) },
		{ INSET_SIDES, Vector3(0.995, 0.5, 0.005) },
		{ INSET_BOTTOM, Vector3(0.5, 0.005, 0.5) },
		{ PLANT, Vector3(0.005, 0.5, 0.005) },
		{ PLANT, Vector3(0.997, 0.5, 0.003) },
		{ PLANT, Vector3(0.3, 0.004, 0.3) },
	};
	for (const Case &c : cases) {
		voxels->set_voxel(c.model, voxel, VoxelBuffer::CHANNEL_TYPE);
		const Vector3i air = voxel + math::floor_to_int(c.position) + Vector3i(0, 1, 0);

		// Edits that do not change the model, around it and above
		ZN_TEST_ASSERT(!is_floating(c.position, block_box));
		ZN_TEST_ASSERT(!is_floating(c.position, Box3i(air, Vector3i(1, 1, 1))));
		ZN_TEST_ASSERT(!is_floating(c.position, Box3i(air - Vector3i(0, 1, 0), Vector3i(1, 1, 1))));

		// Only the voxel of the model
		voxels->set_voxel(AIR, voxel, VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(is_floating(c.position, Box3i(voxel, Vector3i(1, 1, 1))));
		// The edited box ends there
		ZN_TEST_ASSERT(is_floating(c.position, Box3i(voxel - Vector3i(2, 2, 2), Vector3i(3, 3, 3))));
		ZN_TEST_ASSERT(is_floating(c.position, Box3i(voxel, Vector3i(3, 3, 3))));
	}

	// At LOD 1, models are twice as large. Their top can be in the middle of a voxel.
	{
		const Vector3i lod_voxel(4, 4, 4);
		const Box3i edited_box(lod_voxel, Vector3i(1, 1, 1));
		const Vector3 position(1, 7, 1);
		const auto is_floating_at_lod1 = [&](const Box3i box) {
			InstanceGroundFinder finder(data, mesher);
			finder.set_placement(placement);
			return finder.is_floating(position, up, lod_voxel, 1, box);
		};
		voxels->set_voxel(HIGH_3, lod_voxel, VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(!is_floating_at_lod1(block_box));
		voxels->set_voxel(AIR, lod_voxel, VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(is_floating_at_lod1(edited_box));
	}

	// A plant and an inset model do not hold what was on the voxel below or beside them
	voxels->set_voxel(PLANT, voxel, VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(is_floating(Vector3(0.3, 0, 0.6), block_box));
	voxels->set_voxel(AIR, voxel, VoxelBuffer::CHANNEL_TYPE);

	// Ground can be in voxels that are not loaded, if a model can reach that far
	ZN_TEST_ASSERT(!is_floating(Vector3(0.5, -3.5, 0.5), block_box));
	ZN_TEST_ASSERT(is_floating(Vector3(0.5, -0.5, 0.5), block_box));

	// This model is too large to look for it around each instance. Instances are kept only near a voxel that has it, or
	// where it could be in voxels that are not loaded.
	const uint32_t too_large_model = library->add_model(make_box_model(Vector3(0, 0, 0), Vector3(1, 100, 1)));
	library->bake();
	const Vector3 position(0.5, 3.5, 0.5);
	ZN_TEST_ASSERT(!is_floating(position, block_box));
	data.set_bounds(block_box);
	ZN_TEST_ASSERT(is_floating(position, block_box));
	voxels->set_voxel(too_large_model, Vector3i(6, 2, 6), VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(!is_floating(position, block_box));
	voxels->set_voxel(AIR, Vector3i(6, 2, 6), VoxelBuffer::CHANNEL_TYPE);
	// Smaller models are found as before
	voxels->set_voxel(HIGH_3, voxel, VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(!is_floating(position, block_box));
	voxels->set_voxel(AIR, voxel, VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(is_floating(position, Box3i(voxel, Vector3i(1, 1, 1))));
}

void test_instance_generator_material_filter_issue774() {
	struct Attrib {
		uint32_t packed_indices;
		uint32_t packed_weights;

		static uint32_t unorm_to_u8(float v) {
			return static_cast<uint32_t>(v * 255.f);
		}

		static Attrib make(
				const uint32_t i0,
				const uint32_t i1,
				const uint32_t i2,
				const uint32_t i3,
				const float w0,
				const float w1,
				const float w2,
				const float w3
		) {
			Attrib a;
			a.packed_indices = i0 | (i1 << 8) | (i2 << 16) | (i3 << 24);
			const uint32_t wi0 = unorm_to_u8(w0);
			const uint32_t wi1 = unorm_to_u8(w1);
			const uint32_t wi2 = unorm_to_u8(w2);
			const uint32_t wi3 = unorm_to_u8(w3);
			a.packed_weights = wi0 | (wi1 << 8) | (wi2 << 16) | (wi3 << 24);
			return a;
		}
	};

	Array mesh_arrays;
	{
		//    o
		//   /|   Z
		//  / |   |
		// o--o   o--X

		PackedVector3Array vertices;
		vertices.push_back(Vector3(0, 0, 0));
		vertices.push_back(Vector3(1, 0, 0));
		vertices.push_back(Vector3(1, 0, 1));

		PackedVector3Array normals;
		normals.push_back(Vector3(0, 1, 0));
		normals.push_back(Vector3(0, 1, 0));
		normals.push_back(Vector3(0, 1, 1));

		PackedInt32Array indices;
		indices.push_back(0);
		indices.push_back(1);
		indices.push_back(2);

		StdVector<Attrib> attribs;
		attribs.push_back(Attrib::make(0, 1, 2, 3, 1.f, 0.f, 0.f, 0.f));
		attribs.push_back(Attrib::make(0, 1, 2, 3, 0.f, 1.f, 0.f, 0.f));
		attribs.push_back(Attrib::make(0, 1, 2, 3, 0.f, 1.f, 0.f, 0.f));
		PackedFloat32Array custom1;
		custom1.resize(2 * attribs.size());
		Span<const float> attribs_f = to_span(attribs).reinterpret_cast_to<const float>();
		zylann::godot::copy_to(custom1, attribs_f);

		mesh_arrays.resize(ArrayMesh::ARRAY_MAX);
		mesh_arrays[ArrayMesh::ARRAY_VERTEX] = vertices;
		mesh_arrays[ArrayMesh::ARRAY_NORMAL] = normals;
		mesh_arrays[ArrayMesh::ARRAY_CUSTOM1] = custom1;
		mesh_arrays[ArrayMesh::ARRAY_INDEX] = indices;
	}

	StdVector<Transform3f> transforms;

	Ref<VoxelInstanceGenerator> generator;
	generator.instantiate();
	generator->set_emit_mode(VoxelInstanceGenerator::EMIT_FROM_FACES);
	generator->set_density(5.f);
	generator->set_voxel_material_filter_enabled(true);
	generator->set_voxel_material_filter_mask(1 << 0);
	generator->set_voxel_material_filter_threshold(0.f);
	generator->generate_transforms(
			transforms,
			Vector3i(0, 0, 0),
			0,
			0,
			mesh_arrays,
			-1,
			-1,
			UP_MODE_POSITIVE_Y,
			0xff,
			16.f,
			Ref<VoxelGenerator>()
	);

	ZN_TEST_ASSERT(transforms.size() > 0);
}

void test_instance_generator_octants() {
	// Flat ground right below the middle of the block. The offset moves instances across it.
	Array mesh_arrays;
	{
		PackedVector3Array vertices;
		vertices.push_back(Vector3(0, 15, 0));
		vertices.push_back(Vector3(32, 15, 0));
		vertices.push_back(Vector3(0, 15, 32));
		vertices.push_back(Vector3(32, 15, 32));
		PackedVector3Array normals;
		for (int i = 0; i < vertices.size(); ++i) {
			normals.push_back(Vector3(0, 1, 0));
		}
		PackedInt32Array indices;
		for (const int32_t i : { 0, 1, 2, 1, 3, 2 }) {
			indices.push_back(i);
		}
		mesh_arrays.resize(ArrayMesh::ARRAY_MAX);
		mesh_arrays[ArrayMesh::ARRAY_VERTEX] = vertices;
		mesh_arrays[ArrayMesh::ARRAY_NORMAL] = normals;
		mesh_arrays[ArrayMesh::ARRAY_INDEX] = indices;
	}

	Ref<VoxelInstanceGenerator> generator;
	generator.instantiate();
	generator->set_emit_mode(VoxelInstanceGenerator::EMIT_FROM_FACES);
	generator->set_density(1.f);
	generator->set_min_scale(0.5f);
	generator->set_max_scale(1.5f);
	generator->set_offset_along_normal(2.f);

	struct L {
		static StdVector<Transform3f> generate(
				VoxelInstanceGenerator &p_generator,
				const Array &arrays,
				const uint8_t octant_mask
		) {
			StdVector<Transform3f> transforms;
			p_generator.generate_transforms(
					transforms,
					Vector3i(0, 0, 0),
					0,
					0,
					arrays,
					-1,
					-1,
					UP_MODE_POSITIVE_Y,
					octant_mask,
					32.f,
					Ref<VoxelGenerator>()
			);
			return transforms;
		}
	};

	const StdVector<Transform3f> all = L::generate(**generator, mesh_arrays, 0xff);
	ZN_TEST_ASSERT(all.size() > 100);

	for (unsigned int octant_index = 0; octant_index < 8; ++octant_index) {
		const StdVector<Transform3f> transforms = L::generate(**generator, mesh_arrays, 1 << octant_index);
		// Each octant must have the instances it has when all of them are generated
		unsigned int i = 0;
		for (const Transform3f &expected : all) {
			if (VoxelInstanceGenerator::get_octant_index(expected.origin, 16.f) != int(octant_index)) {
				continue;
			}
			ZN_TEST_ASSERT(i < transforms.size());
			ZN_TEST_ASSERT(transforms[i].origin == expected.origin);
			for (unsigned int j = 0; j < 3; ++j) {
				ZN_TEST_ASSERT(transforms[i].basis.rows[j] == expected.basis.rows[j]);
			}
			++i;
		}
		ZN_TEST_ASSERT(i == transforms.size());
	}
}

void test_instance_generator_material_filter_unexpected_data() {
	// Blocky mesh, where CUSTOM1 can have bytes for shaders instead of texture indices and weights
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(16, 16));
	cube->set_shader_data(65535);
	cube->set_light_emission(15);
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->add_model(air);
	library->add_model(cube);
	library->bake();

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3i(10, 10, 10));
	voxels.fill_area(1, Vector3i(0, 0, 0), Vector3i(10, 4, 10), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(1, Vector3i(4, 4, 4), VoxelBuffer::CHANNEL_TYPE);

	FixedArray<Array, 2> surface_arrays;
	for (unsigned int i = 0; i < surface_arrays.size(); ++i) {
		Ref<VoxelMesherBlocky> mesher;
		mesher.instantiate();
		mesher->set_library(library);
		mesher->set_shader_data_enabled(i == 1);
		VoxelMesher::Output output;
		const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), 0, false };
		mesher->build(output, input);
		ZN_TEST_ASSERT(output.surfaces.size() == 1);
		surface_arrays[i] = output.surfaces[0].arrays;
	}
	const Array arrays_without_data = surface_arrays[0];
	const Array arrays_with_shader_data = surface_arrays[1];
	ZN_TEST_ASSERT(arrays_without_data[Mesh::ARRAY_CUSTOM1].get_type() == Variant::NIL);
	ZN_TEST_ASSERT(arrays_with_shader_data[Mesh::ARRAY_CUSTOM1].get_type() == Variant::PACKED_BYTE_ARRAY);

	const PackedVector3Array vertices = arrays_without_data[Mesh::ARRAY_VERTEX];
	const PackedInt32Array indices = arrays_without_data[Mesh::ARRAY_INDEX];

	// Every vertex has only texture 0
	PackedFloat32Array texture_data;
	const uint32_t attrib[2] = { 0, 255 };
	float attrib_f[2];
	static_assert(sizeof(attrib) == sizeof(attrib_f));
	memcpy(attrib_f, attrib, sizeof(attrib));
	for (int i = 0; i < vertices.size(); ++i) {
		texture_data.push_back(attrib_f[0]);
		texture_data.push_back(attrib_f[1]);
	}
	Array arrays_with_texture_data = arrays_without_data.duplicate();
	arrays_with_texture_data[Mesh::ARRAY_CUSTOM1] = texture_data;

	// Expected type, but not two numbers per vertex
	PackedFloat32Array short_texture_data = texture_data;
	short_texture_data.resize(vertices.size());
	Array arrays_with_short_data = arrays_without_data.duplicate();
	arrays_with_short_data[Mesh::ARRAY_CUSTOM1] = short_texture_data;

	struct L {
		static StdVector<Transform3f> generate(
				VoxelInstanceGenerator &generator,
				const Array &arrays,
				const int32_t vertex_range_end,
				const int32_t index_range_end
		) {
			StdVector<Transform3f> transforms;
			generator.generate_transforms(
					transforms,
					Vector3i(0, 0, 0),
					0,
					0,
					arrays,
					vertex_range_end,
					index_range_end,
					UP_MODE_POSITIVE_Y,
					0xff,
					16.f,
					Ref<VoxelGenerator>()
			);
			return transforms;
		}

		static bool equals(const StdVector<Transform3f> &a, const StdVector<Transform3f> &b) {
			if (a.size() != b.size()) {
				return false;
			}
			for (unsigned int i = 0; i < a.size(); ++i) {
				if (a[i].origin != b[i].origin) {
					return false;
				}
				for (unsigned int j = 0; j < 3; ++j) {
					if (a[i].basis.rows[j] != b[i].basis.rows[j]) {
						return false;
					}
				}
			}
			return true;
		}
	};

	const VoxelInstanceGenerator::EmitMode emit_modes[] = {
		VoxelInstanceGenerator::EMIT_FROM_VERTICES, //
		VoxelInstanceGenerator::EMIT_FROM_FACES_FAST, //
		VoxelInstanceGenerator::EMIT_FROM_FACES, //
		VoxelInstanceGenerator::EMIT_ONE_PER_TRIANGLE //
	};
	for (const VoxelInstanceGenerator::EmitMode emit_mode : emit_modes) {
		Ref<VoxelInstanceGenerator> generator;
		generator.instantiate();
		generator->set_emit_mode(emit_mode);
		generator->set_density(1.f);

		// Without range, and with one like meshes that also have transitions
		for (const bool with_range : { false, true }) {
			const int32_t vertex_end = with_range ? vertices.size() : -1;
			const int32_t index_end = with_range ? indices.size() : -1;

			generator->set_voxel_material_filter_enabled(false);
			const StdVector<Transform3f> unfiltered =
					L::generate(**generator, arrays_without_data, vertex_end, index_end);
			ZN_TEST_ASSERT(unfiltered.size() > 0);
			ZN_TEST_ASSERT(
					L::equals(L::generate(**generator, arrays_with_shader_data, vertex_end, index_end), unfiltered)
			);

			generator->set_voxel_material_filter_enabled(true);
			generator->set_voxel_material_filter_threshold(0.f);

			generator->set_voxel_material_filter_mask(1);
			ZN_TEST_ASSERT(
					L::equals(L::generate(**generator, arrays_with_texture_data, vertex_end, index_end), unfiltered)
			);

			// No texture can be found without the expected data
			generator->set_voxel_material_filter_mask(0xffffffff);
			ZN_TEST_ASSERT(L::generate(**generator, arrays_without_data, vertex_end, index_end).size() == 0);
			ZN_TEST_ASSERT(L::generate(**generator, arrays_with_shader_data, vertex_end, index_end).size() == 0);
			ZN_TEST_ASSERT(L::generate(**generator, arrays_with_short_data, vertex_end, index_end).size() == 0);
		}
	}
}

} // namespace zylann::voxel::tests
