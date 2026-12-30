#include "test_box_mover.h"
#include "../../generators/voxel_generator.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>
#include <cstring>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;

int rand_range(RandomPCG &rng, const int min_value, const int max_value) {
	return min_value + static_cast<int>(rng.rand(max_value - min_value + 1));
}

Vector3i rand_vector3i(RandomPCG &rng, const int min_value, const int max_value) {
	const int x = rand_range(rng, min_value, max_value);
	const int y = rand_range(rng, min_value, max_value);
	const int z = rand_range(rng, min_value, max_value);
	return Vector3i(x, y, z);
}

std::shared_ptr<VoxelBuffer> make_block_voxels() {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(BLOCK_SIZE));
	return voxels;
}

// Makes values that depend on the position. Can call a function the first time it is used.
class PositionGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		if (on_first_use != nullptr) {
			// Set to null first, because the function can cause the generator to be used
			void (*f)(void *) = on_first_use;
			on_first_use = nullptr;
			f(userdata);
		}
		const Vector3i origin = input.origin_in_voxels;
		Box3i(Vector3i(), input.voxel_buffer.get_size()).for_each_cell_zxy([&input, origin](const Vector3i rpos) {
			const Vector3i pos = origin + rpos * (1 << input.lod);
			const uint32_t v = get_value(pos);
			input.voxel_buffer.set_voxel(v, rpos, VoxelBuffer::CHANNEL_TYPE);
			input.voxel_buffer.set_voxel(v, rpos, VoxelBuffer::CHANNEL_COLOR);
			input.voxel_buffer.set_voxel_f(0.01f * v, rpos, VoxelBuffer::CHANNEL_SDF);
		});
		return Result();
	}

	int get_used_channels_mask() const override {
		return (1 << VoxelBuffer::CHANNEL_TYPE) | (1 << VoxelBuffer::CHANNEL_COLOR) | (1 << VoxelBuffer::CHANNEL_SDF);
	}

	static uint32_t get_value(const Vector3i pos) {
		return static_cast<uint32_t>(pos.x * 7 + pos.y * 31 + pos.z * 57) % 101;
	}

	void (*on_first_use)(void *) = nullptr;
	void *userdata = nullptr;
};

uint32_t get_voxel_bits(const VoxelData &data, const Vector3i pos, const unsigned int channel, const uint32_t defval) {
	VoxelSingleValue defval_sv;
	defval_sv.i = defval;
	const VoxelSingleValue v = data.get_voxel(pos, channel, defval_sv);
	if (channel == VoxelBuffer::CHANNEL_SDF) {
		uint32_t bits;
		memcpy(&bits, &v.f, sizeof(bits));
		return bits;
	}
	return static_cast<uint32_t>(v.i);
}

void check_voxels_in_box(const VoxelData &data, const Box3i box, const unsigned int channel, const uint32_t defval) {
	StdVector<uint32_t> values;
	values.resize(Vector3iUtil::get_volume_u64(box.size), 123456789);
	const bool loaded = data.get_voxels_in_box(box, channel, defval, to_span(values));

	const Box3i bounds = data.get_bounds();
	bool expected_loaded = data.is_streaming_enabled() || data.is_full_load_completed();
	unsigned int i = 0;
	bool matching = true;
	box.for_each_cell_zxy([&](const Vector3i pos) {
		matching = matching && values[i] == get_voxel_bits(data, pos, channel, defval);
		if (data.is_streaming_enabled() && bounds.contains(pos) && !data.has_block(data.voxel_to_block(pos), 0)) {
			expected_loaded = false;
		}
		++i;
	});
	ZN_TEST_ASSERT(matching);
	ZN_TEST_ASSERT(loaded == expected_loaded);
}

// Fills the bounds with blocks of all kinds: missing, without voxels, uniform or not, with various depths
void add_random_blocks(VoxelData &data, RandomPCG &rng) {
	const unsigned int lod_count = data.get_lod_count();
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		data.get_bounds().downscaled(BLOCK_SIZE << lod_index).for_each_cell([&](const Vector3i bpos) {
			const unsigned int kind = rng.rand(10);
			if (kind < 3) {
				return;
			}
			if (kind < 5) {
				ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(lod_index)));
				return;
			}
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
			voxels->set_channel_depth(
					VoxelBuffer::CHANNEL_TYPE, rng.rand(2) == 0 ? VoxelBuffer::DEPTH_8_BIT : VoxelBuffer::DEPTH_16_BIT
			);
			voxels->set_channel_depth(VoxelBuffer::CHANNEL_COLOR, VoxelBuffer::DEPTH_32_BIT);
			voxels->set_channel_depth(VoxelBuffer::CHANNEL_DATA5, VoxelBuffer::DEPTH_64_BIT);
			if (kind < 7) {
				voxels->fill(rng.rand(256), VoxelBuffer::CHANNEL_TYPE);
				voxels->fill(rng.rand(), VoxelBuffer::CHANNEL_COLOR);
				voxels->fill(rng.rand(), VoxelBuffer::CHANNEL_DATA5);
				voxels->fill_f(rng.randf(), VoxelBuffer::CHANNEL_SDF);
			} else {
				const unsigned int max_type =
						voxels->get_channel_depth(VoxelBuffer::CHANNEL_TYPE) == VoxelBuffer::DEPTH_8_BIT ? 256 : 65536;
				Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i pos) {
					voxels->set_voxel(rng.rand(max_type), pos.x, pos.y, pos.z, VoxelBuffer::CHANNEL_TYPE);
					voxels->set_voxel(rng.rand(), pos.x, pos.y, pos.z, VoxelBuffer::CHANNEL_COLOR);
					const uint64_t high_bits = rng.rand();
					voxels->set_voxel(
							(high_bits << 32) | rng.rand(), pos.x, pos.y, pos.z, VoxelBuffer::CHANNEL_DATA5
					);
					voxels->set_voxel_f(rng.randf(), pos, VoxelBuffer::CHANNEL_SDF);
				});
			}
			ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, lod_index)));
		});
	}
}

} // namespace

void test_voxel_data_get_voxels_in_box() {
	// Not aligned to blocks, and partly negative
	const Box3i bounds = Box3i::from_min_max(Vector3i(-40, -35, -50), Vector3i(50, 35, 45));

	const unsigned int channels[] = { VoxelBuffer::CHANNEL_TYPE,
									  VoxelBuffer::CHANNEL_SDF,
									  VoxelBuffer::CHANNEL_COLOR,
									  VoxelBuffer::CHANNEL_DATA5 };

	enum LoadMode { LOAD_STREAMING, LOAD_FULL, LOAD_FULL_NOT_COMPLETED };

	RandomPCG rng;
	rng.seed(131183);

	for (const LoadMode load_mode : { LOAD_STREAMING, LOAD_FULL, LOAD_FULL_NOT_COMPLETED }) {
		for (const unsigned int lod_count : { 1, 3 }) {
			for (const bool with_generator : { false, true }) {
				VoxelData data;
				data.set_lod_count(lod_count);
				data.set_bounds(bounds);
				data.set_streaming_enabled(load_mode == LOAD_STREAMING);
				data.set_full_load_completed(load_mode == LOAD_FULL);
				if (with_generator) {
					data.set_generator(Ref<PositionGenerator>(memnew(PositionGenerator)));
				}
				add_random_blocks(data, rng);

				for (unsigned int i = 0; i < 150; ++i) {
					// Some boxes touch as many blocks as possible
					const int max_size = i % 25 == 0 ? BLOCK_SIZE * (VoxelData::MAX_READ_BOX_SIZE_IN_BLOCKS - 1) + 1 : 8;
					const Box3i box(rand_vector3i(rng, -70, 60), rand_vector3i(rng, 1, max_size));
					check_voxels_in_box(data, box, channels[rng.rand(4)], rng.rand(3));
				}

				// Exactly the largest number of blocks
				check_voxels_in_box(
						data, Box3i(Vector3iUtil::create(-32), Vector3iUtil::create(64)), VoxelBuffer::CHANNEL_TYPE, 0
				);
				// Outside, touching the bounds, and empty
				check_voxels_in_box(data, Box3i(50, 0, 0, 3, 3, 3), VoxelBuffer::CHANNEL_TYPE, 7);
				check_voxels_in_box(data, Box3i(1000, 1000, 1000, 2, 2, 2), VoxelBuffer::CHANNEL_TYPE, 7);
				check_voxels_in_box(data, Box3i(0, 0, 0, 3, 0, 3), VoxelBuffer::CHANNEL_TYPE, 7);
			}
		}
	}

	// Only the part within the bounds counts in the maximum size
	{
		VoxelData data;
		data.set_bounds(Box3i(-8, -8, -8, 16, 16, 16));
		add_random_blocks(data, rng);
		check_voxels_in_box(data, Box3i(-50, -50, -50, 100, 100, 100), VoxelBuffer::CHANNEL_TYPE, 3);
	}
}

namespace {

struct WriterContext {
	VoxelData data;
	Box3i blocks_box;
	std::atomic_bool done = { false };
};

} // namespace

void test_voxel_data_get_voxels_in_box_consistency() {
	WriterContext context;
	context.blocks_box = Box3i(Vector3iUtil::create(-2), Vector3iUtil::create(VoxelData::MAX_READ_BOX_SIZE_IN_BLOCKS));
	const Box3i voxels_box(context.blocks_box.position * BLOCK_SIZE, context.blocks_box.size * BLOCK_SIZE);
	context.data.set_bounds(voxels_box);
	context.blocks_box.for_each_cell([&context](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
		voxels->fill(1, VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(context.data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});

	Thread thread;
	thread.start(
			[](void *userdata) {
				WriterContext &ctx = *static_cast<WriterContext *>(userdata);
				for (unsigned int i = 0; i < 400; ++i) {
					const uint32_t value = 1 + (i % 2);
					SpatialLock3D::Write swlock(ctx.data.get_spatial_lock(0), BoxBounds3i(ctx.blocks_box));
					ctx.blocks_box.for_each_cell([&ctx, value, i](const Vector3i bpos) {
						std::shared_ptr<VoxelBuffer> voxels = ctx.data.try_get_block_voxels(bpos);
						voxels->fill(value, VoxelBuffer::CHANNEL_TYPE);
						if (i % 4 < 2) {
							// Also read blocks that are not uniform
							voxels->decompress_channel(VoxelBuffer::CHANNEL_TYPE);
						}
					});
				}
				ctx.done = true;
			},
			&context
	);

	RandomPCG rng;
	rng.seed(131183);
	StdVector<uint32_t> values;

	bool last_read = false;
	while (!last_read) {
		// Read at least once
		last_read = context.done;
		Box3i box = voxels_box;
		if (rng.rand(4) != 0) {
			box = Box3i(rand_vector3i(rng, -32, 20), rand_vector3i(rng, 1, 30)).clipped(voxels_box);
		}
		values.clear();
		values.resize(Vector3iUtil::get_volume_u64(box.size), 0);
		ZN_TEST_ASSERT(context.data.get_voxels_in_box(box, VoxelBuffer::CHANNEL_TYPE, 0, to_span(values)));
		ZN_TEST_ASSERT(values[0] == 1 || values[0] == 2);
		bool same = true;
		for (const uint32_t value : values) {
			same = same && value == values[0];
		}
		ZN_TEST_ASSERT(same);
	}

	thread.wait_to_finish();
}

void test_voxel_data_get_voxels_in_box_unloading() {
	// Blocks are removed and added again during reads
	WriterContext context;
	context.blocks_box = Box3i(-1, -1, -1, 2, 2, 2);
	const Box3i voxels_box(context.blocks_box.position * BLOCK_SIZE, context.blocks_box.size * BLOCK_SIZE);
	context.data.set_bounds(voxels_box);

	Thread thread;
	thread.start(
			[](void *userdata) {
				WriterContext &ctx = *static_cast<WriterContext *>(userdata);
				for (unsigned int i = 0; i < 1000; ++i) {
					ctx.blocks_box.for_each_cell([&ctx, i](const Vector3i bpos) {
						std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
						voxels->fill(1, VoxelBuffer::CHANNEL_TYPE);
						if (i % 2 == 0) {
							voxels->decompress_channel(VoxelBuffer::CHANNEL_TYPE);
						}
						ctx.data.try_set_block(bpos, VoxelDataBlock(voxels, 0));
					});
					ctx.data.unload_blocks(ctx.blocks_box, 0, nullptr);
				}
				ctx.done = true;
			},
			&context
	);

	StdVector<uint32_t> values;
	values.resize(Vector3iUtil::get_volume_u64(voxels_box.size));

	bool last_read = false;
	while (!last_read) {
		last_read = context.done;
		const bool loaded =
				context.data.get_voxels_in_box(voxels_box, VoxelBuffer::CHANNEL_TYPE, 5, to_span(values));
		bool any_missing = false;
		bool expected_values = true;
		for (const uint32_t value : values) {
			any_missing = any_missing || value == 5;
			expected_values = expected_values && (value == 1 || value == 5);
		}
		ZN_TEST_ASSERT(expected_values);
		ZN_TEST_ASSERT(loaded == !any_missing);
	}

	thread.wait_to_finish();
}

void test_voxel_data_get_voxels_in_box_generator_edits() {
	struct L {
		// Edits the block that is being read and one next to it
		static void edit(void *userdata) {
			VoxelData &data = *static_cast<VoxelData *>(userdata);
			ZN_TEST_ASSERT(data.try_set_voxel(200, Vector3i(15, 15, 15), VoxelBuffer::CHANNEL_TYPE));
			ZN_TEST_ASSERT(data.try_set_voxel(201, Vector3i(16, 1, 1), VoxelBuffer::CHANNEL_TYPE));
		}

		static void edit_from_other_thread(void *userdata) {
			Thread thread;
			thread.start(edit, userdata);
			thread.wait_to_finish();
		}
	};

	for (const bool other_thread : { false, true }) {
		for (const bool streaming : { false, true }) {
			VoxelData data;
			data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
			data.set_streaming_enabled(streaming);
			data.set_full_load_completed(!streaming);

			Ref<PositionGenerator> generator(memnew(PositionGenerator));
			generator->on_first_use = other_thread ? L::edit_from_other_thread : L::edit;
			generator->userdata = &data;
			data.set_generator(generator);

			// Loaded, but without voxels
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(0, 0, 0), VoxelDataBlock(0)));
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(1, 0, 0), VoxelDataBlock(0)));

			const Box3i box(0, 0, 0, 20, 16, 16);
			StdVector<uint32_t> values;
			values.resize(Vector3iUtil::get_volume_u64(box.size));
			ZN_TEST_ASSERT(data.get_voxels_in_box(box, VoxelBuffer::CHANNEL_TYPE, 0, to_span(values)));
			ZN_TEST_ASSERT(generator->on_first_use == nullptr);

			unsigned int i = 0;
			bool matching = true;
			box.for_each_cell_zxy([&values, &i, &matching](const Vector3i pos) {
				// The edit was done before these voxels were obtained
				uint32_t expected = PositionGenerator::get_value(pos);
				if (pos == Vector3i(15, 15, 15)) {
					expected = 200;
				} else if (pos == Vector3i(16, 1, 1)) {
					expected = 201;
				}
				matching = matching && values[i] == expected;
				++i;
			});
			ZN_TEST_ASSERT(matching);

			check_voxels_in_box(data, box, VoxelBuffer::CHANNEL_TYPE, 0);
		}
	}
}

} // namespace zylann::voxel::tests
