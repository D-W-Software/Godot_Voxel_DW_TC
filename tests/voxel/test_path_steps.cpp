#include "test_path_steps.h"
#include "../../generators/voxel_generator.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/pathfinding/path_voxel_reader.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <memory>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;

// Voxel IDs of the readers in these tests: 0 to 99 are known, others are not
std::shared_ptr<const PathVoxels> make_plain_path_voxels(const VoxelBuffer::ChannelId channel) {
	std::shared_ptr<PathVoxels> path_voxels = make_shared_instance<PathVoxels>();
	path_voxels->channel = channel;
	path_voxels->voxels.resize(100);
	return path_voxels;
}

uint32_t get_generated_value(const Vector3i pos) {
	return static_cast<uint32_t>(pos.x * 7 + pos.y * 31 + pos.z * 57) % 120;
}

// Counts how often it is used, and can call a function each time
class BlockGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		++block_count;
		if (on_block != nullptr) {
			on_block(*data);
		}
		const Vector3i origin = input.origin_in_voxels;
		Box3i(Vector3i(), input.voxel_buffer.get_size()).for_each_cell_zxy([&input, origin](const Vector3i rpos) {
			input.voxel_buffer.set_voxel(get_generated_value(origin + rpos), rpos, VoxelBuffer::CHANNEL_TYPE);
		});
		return Result();
	}

	int get_used_channels_mask() const override {
		return 1 << VoxelBuffer::CHANNEL_TYPE;
	}

	int block_count = 0;
	void (*on_block)(VoxelData &) = nullptr;
	VoxelData *data = nullptr;
};

std::shared_ptr<VoxelBuffer> make_block(const VoxelBuffer::Depth depth, const VoxelBuffer::ChannelId channel) {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(BLOCK_SIZE));
	voxels->set_channel_depth(channel, depth);
	return voxels;
}

} // namespace

// Compares all voxels with those of the terrain, for all kinds of blocks
void test_path_voxel_reader() {
	RandomPCG rng;
	rng.seed(270);
	PathVoxelReader reader;

	for (const bool streaming : { true, false }) {
		for (const VoxelBuffer::ChannelId channel : { VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::CHANNEL_COLOR }) {
			VoxelData data;
			// Cuts through blocks
			const Box3i bounds(Vector3i(-35, -32, -20), Vector3i(60, 48, 45));
			data.set_bounds(bounds);
			data.set_streaming_enabled(streaming);
			data.set_full_load_completed(!streaming);
			Ref<BlockGenerator> generator(memnew(BlockGenerator));
			data.set_generator(generator);

			bounds.downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
				const unsigned int kind = rng.rand(5);
				if (kind == 0) {
					return;
				}
				if (kind == 1) {
					ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(0)));
					return;
				}
				std::shared_ptr<VoxelBuffer> voxels =
						make_block(kind == 2 ? VoxelBuffer::DEPTH_8_BIT : VoxelBuffer::DEPTH_16_BIT, channel);
				const unsigned int max_value = kind == 2 ? 110 : 65536;
				if (kind == 4) {
					voxels->fill(rng.rand(110), channel);
				} else {
					Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i pos) {
						voxels->set_voxel(rng.rand(rng.rand(2) == 0 ? 110 : max_value), pos, channel);
					});
				}
				ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
			});

			reader.start(data, make_plain_path_voxels(channel));
			ZN_TEST_ASSERT(reader.get_other_index() == 100);
			ZN_TEST_ASSERT(reader.get_missing_index() == 101);

			const Box3i box = bounds.padded(20);
			StdVector<uint32_t> column;
			column.resize(box.size.y);
			unsigned int wrong_count = 0;
			for (int z = box.position.z; z < box.position.z + box.size.z; ++z) {
				for (int x = box.position.x; x < box.position.x + box.size.x; ++x) {
					reader.read_column(Vector3i(x, box.position.y, z), box.size.y, column.data());
					for (int i = 0; i < box.size.y; ++i) {
						const Vector3i pos(x, box.position.y + i, z);
						uint32_t expected = reader.get_missing_index();
						if (bounds.contains(pos) && (!streaming || data.has_block(data.voxel_to_block(pos), 0))) {
							expected = math::min<uint32_t>(data.get_voxel(pos, channel, VoxelSingleValue{ 0 }).i, 100);
						}
						wrong_count += column[i] == expected ? 0 : 1;
					}
				}
			}
			ZN_TEST_ASSERT(wrong_count == 0);
			ZN_TEST_ASSERT(reader.get_block_count() == Vector3iUtil::get_volume_u64(box.downscaled(BLOCK_SIZE).size));

			// Blocks don't change during a search, and are read again by the next one
			const Vector3i edited_pos(1, 2, 3);
			VoxelData edited_data;
			edited_data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
			edited_data.set_streaming_enabled(streaming);
			edited_data.set_full_load_completed(!streaming);
			ZN_TEST_ASSERT(edited_data.try_set_block(
					Vector3i(), VoxelDataBlock(make_block(VoxelBuffer::DEPTH_8_BIT, channel), 0)
			));
			reader.start(edited_data, make_plain_path_voxels(channel));
			ZN_TEST_ASSERT(reader.read_voxel(edited_pos) == 0);
			ZN_TEST_ASSERT(edited_data.try_set_voxel(5, edited_pos, channel));
			ZN_TEST_ASSERT(reader.read_voxel(edited_pos) == 0);
			ZN_TEST_ASSERT(reader.get_block_count() == 1);
			reader.start(edited_data, make_plain_path_voxels(channel));
			ZN_TEST_ASSERT(reader.read_voxel(edited_pos) == 5);
			reader.finish();
		}
	}

	// Nothing is loaded yet
	VoxelData data;
	data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	data.set_streaming_enabled(false);
	data.set_full_load_completed(false);
	reader.start(data, make_plain_path_voxels(VoxelBuffer::CHANNEL_TYPE));
	ZN_TEST_ASSERT(reader.read_voxel(Vector3i()) == reader.get_missing_index());
	reader.finish();
}

void test_path_voxel_reader_generator_edits() {
	struct L {
		// Edits the block that is being read, and one next to it
		static void edit(void *userdata) {
			VoxelData &data = *static_cast<VoxelData *>(userdata);
			ZN_TEST_ASSERT(data.try_set_voxel(99, Vector3i(15, 15, 15), VoxelBuffer::CHANNEL_TYPE));
			ZN_TEST_ASSERT(data.try_set_voxel(98, Vector3i(16, 1, 1), VoxelBuffer::CHANNEL_TYPE));
		}
		static void edit_once(VoxelData &data) {
			get_generator(data).on_block = nullptr;
			edit(&data);
		}
		// Would never end if a lock was held
		static void edit_once_from_other_thread(VoxelData &data) {
			get_generator(data).on_block = nullptr;
			Thread thread;
			thread.start(edit, &data);
			thread.wait_to_finish();
		}
		static BlockGenerator &get_generator(VoxelData &data) {
			return static_cast<BlockGenerator &>(**data.get_generator());
		}
	};

	for (const bool other_thread : { false, true }) {
		for (const bool streaming : { false, true }) {
			VoxelData data;
			data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
			data.set_streaming_enabled(streaming);
			data.set_full_load_completed(!streaming);
			Ref<BlockGenerator> generator(memnew(BlockGenerator));
			generator->data = &data;
			data.set_generator(generator);
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(0, 0, 0), VoxelDataBlock(0)));
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(1, 0, 0), VoxelDataBlock(0)));

			generator->on_block = other_thread ? L::edit_once_from_other_thread : L::edit_once;
			PathVoxelReader reader;
			reader.start(data, make_plain_path_voxels(VoxelBuffer::CHANNEL_TYPE));
			// The first block was generated, the second one is read after it was edited
			ZN_TEST_ASSERT(
					reader.read_voxel(Vector3i(3, 4, 5)) == math::min(get_generated_value(Vector3i(3, 4, 5)), 100u)
			);
			// Once for this block, and once for each edit
			ZN_TEST_ASSERT(generator->block_count == 3);
			ZN_TEST_ASSERT(reader.read_voxel(Vector3i(16, 1, 1)) == 98);
			ZN_TEST_ASSERT(
					reader.read_voxel(Vector3i(17, 1, 1)) == math::min(get_generated_value(Vector3i(17, 1, 1)), 100u)
			);
			ZN_TEST_ASSERT(generator->block_count == 3);

			// The next search sees all edits
			reader.start(data, make_plain_path_voxels(VoxelBuffer::CHANNEL_TYPE));
			ZN_TEST_ASSERT(reader.read_voxel(Vector3i(15, 15, 15)) == 99);
			ZN_TEST_ASSERT(generator->block_count == 3);
		}
	}
}

void test_path_voxel_reader_keeps_buffers() {
	VoxelData data;
	data.set_bounds(Box3i(Vector3i(-100000, -100000, -100000), Vector3i(200000, 200000, 200000)));
	data.set_streaming_enabled(false);
	data.set_full_load_completed(true);
	PathVoxelReader reader;

	const auto read_blocks = [&data, &reader](const Vector3i origin) {
		reader.start(data, make_plain_path_voxels(VoxelBuffer::CHANNEL_TYPE));
		Box3i(origin, Vector3i(8, 4, 8)).for_each_cell([&reader](const Vector3i bpos) {
			ZN_TEST_ASSERT(reader.read_voxel(bpos * BLOCK_SIZE) == 0);
		});
		ZN_TEST_ASSERT(reader.get_block_count() == 256);
	};
	read_blocks(Vector3i(-4, -2, -4));
	const size_t capacity = reader.get_capacity();
	ZN_TEST_ASSERT(capacity >= 256 * 4096 * sizeof(uint32_t));
	reader.finish();
	ZN_TEST_ASSERT(reader.get_capacity() == capacity);
	read_blocks(Vector3i(1000, 50, -3000));
	ZN_TEST_ASSERT(reader.get_capacity() == capacity);
}

} // namespace zylann::voxel::tests
