#include "test_voxel_area_reader.h"
#include "../../constants/voxel_constants.h"
#include "../../generators/voxel_generator.h"
#include "../../storage/voxel_area_reader.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>
#include <thread>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr unsigned int CHANNEL = VoxelBuffer::CHANNEL_TYPE;

int rand_range(RandomPCG &rng, const int min_value, const int max_value) {
	return min_value + static_cast<int>(rng.rand(max_value - min_value + 1));
}

Vector3i rand_vector3i(RandomPCG &rng, const Vector3i min_value, const Vector3i max_value) {
	const int x = rand_range(rng, min_value.x, max_value.x);
	const int y = rand_range(rng, min_value.y, max_value.y);
	const int z = rand_range(rng, min_value.z, max_value.z);
	return Vector3i(x, y, z);
}

std::shared_ptr<VoxelBuffer> make_block_voxels(const VoxelBuffer::Depth depth, const uint64_t value) {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(BLOCK_SIZE));
	voxels->set_channel_depth(CHANNEL, depth);
	voxels->fill(value, CHANNEL);
	return voxels;
}

void add_block(VoxelData &data, const Vector3i bpos, std::shared_ptr<VoxelBuffer> voxels) {
	ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
}

void add_block_without_voxels(VoxelData &data, const Vector3i bpos) {
	ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(0)));
}

struct TopVoxel {
	int32_t height = TOP_VOXEL_NOT_FOUND;
	int32_t id = -1;

	bool operator==(const TopVoxel &other) const {
		return height == other.height && id == other.id;
	}
};

struct TopVoxels {
	StdVector<int32_t> values;
	Vector3i size;
	uint64_t read_voxel_count = 0;

	TopVoxel get(const int dx, const int dz) const {
		const size_t i = 2 * (dx + static_cast<size_t>(dz) * size.x);
		TopVoxel v;
		v.height = values[i];
		v.id = values[i + 1];
		return v;
	}

	bool are_all(const int32_t height, const int32_t id) const {
		for (size_t i = 0; i < values.size(); i += 2) {
			if (values[i] != height || values[i + 1] != id) {
				return false;
			}
		}
		return true;
	}
};

TopVoxels find(VoxelData &data, const Vector3i position, const Vector3i size, const StdVector<int32_t> &ids) {
	VoxelIdSet id_set;
	ZN_TEST_ASSERT(id_set.add(to_span(ids)));
	TopVoxels result;
	result.size = size;
	// A value that is never a result
	result.values.resize(2 * static_cast<size_t>(size.x) * size.z, -123456789);
	find_top_voxels(data, position, size, CHANNEL, id_set, to_span(result.values), &result.read_voxel_count);
	return result;
}

bool has_loaded_voxels(VoxelData &data, const Vector3i pos) {
	const Vector3i bpos = data.voxel_to_block(pos);
	SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i::from_position(bpos));
	return data.try_get_block_voxels(bpos) != nullptr;
}

// The simplest implementation, to compare with
TopVoxel find_in_column(
		VoxelData &data,
		const int x,
		const int z,
		const int min_y,
		const int max_y,
		const StdVector<int32_t> &ids
) {
	TopVoxel result;
	const Box3i bounds = data.get_bounds();
	for (int y = max_y; y >= min_y && ids.size() > 0; --y) {
		const Vector3i pos(x, y, z);
		if (bounds.contains(pos) && !has_loaded_voxels(data, pos)) {
			result.height = TOP_VOXEL_NOT_LOADED;
			return result;
		}
		VoxelSingleValue defval;
		defval.i = 0;
		const int64_t value = static_cast<int64_t>(data.get_voxel(pos, CHANNEL, defval).i);
		for (const int32_t id : ids) {
			if (value == id) {
				result.height = y;
				result.id = id;
				return result;
			}
		}
	}
	return result;
}

class CountingGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		++call_count;
		input.voxel_buffer.fill(1, CHANNEL);
		return Result();
	}

	VoxelSingleValue generate_single(Vector3i pos, unsigned int channel) override {
		++call_count;
		VoxelSingleValue v;
		v.i = 1;
		return v;
	}

	bool get_surface_heights(Vector2i origin, Vector2i size, unsigned int step, Span<int32_t> out_heights) override {
		++call_count;
		return false;
	}

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}

	std::atomic_uint32_t call_count = { 0 };
};

} // namespace

void test_top_voxels_random() {
	RandomPCG rng;
	rng.seed(278);

	unsigned int found_count = 0;
	unsigned int not_found_count = 0;
	unsigned int not_loaded_count = 0;
	unsigned int found_outside_count = 0;
	unsigned int many_ids_count = 0;

	for (unsigned int world_index = 0; world_index < 40; ++world_index) {
		VoxelData data;
		// Not aligned with blocks in half of the worlds. Around the origin, so there are negative positions.
		Box3i bounds(Vector3i(-32, -48, -32), Vector3i(64, 96, 64));
		if (world_index % 2 == 1) {
			bounds = Box3i(Vector3i(-29, -43, -27), Vector3i(55, 86, 59));
		}
		data.set_bounds(bounds);

		// Few missing blocks in some worlds, many in others
		const int missing_percentage = rand_range(rng, 0, 2) * 12;
		// Values that are searched are rare, common, or somewhere between
		const int matching_permille = world_index % 3 == 0 ? 1 : (world_index % 3 == 1 ? 30 : 400);

		bounds.downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
			if (rand_range(rng, 0, 99) < missing_percentage) {
				if (rng.rand(2) == 0) {
					add_block_without_voxels(data, bpos);
				}
				return;
			}
			const VoxelBuffer::Depth depth = rng.rand(2) == 0 ? VoxelBuffer::DEPTH_8_BIT : VoxelBuffer::DEPTH_16_BIT;
			// 16 bit values that only differ from the others in their higher byte
			const uint64_t high_byte = depth == VoxelBuffer::DEPTH_16_BIT && rng.rand(2) == 0 ? 0x100 : 0;
			const auto rand_value = [&]() -> uint64_t {
				if (rand_range(rng, 0, 999) < matching_permille) {
					return rand_range(rng, 1, 4) + high_byte;
				}
				return rand_range(rng, 5, 7);
			};
			std::shared_ptr<VoxelBuffer> voxels =
					make_block_voxels(depth, rng.rand(2) == 0 ? rand_value() : uint64_t(rand_range(rng, 5, 7)));
			if (rng.rand(3) != 0) {
				uint64_t value = rand_value();
				Box3i(Vector3i(), voxels->get_size()).for_each_cell_zxy([&](const Vector3i rpos) {
					// Runs of the same value
					if (rng.rand(3) == 0) {
						value = rand_value();
					}
					voxels->set_voxel(value, rpos, CHANNEL);
				});
			}
			add_block(data, bpos, voxels);
		});

		for (unsigned int search_index = 0; search_index < 12; ++search_index) {
			StdVector<int32_t> ids;
			// In any order, with duplicates, and sometimes none
			for (unsigned int i = rng.rand(5); i > 0; --i) {
				ids.push_back(rand_range(rng, 1, 4) + (rng.rand(3) == 0 ? 0x100 : 0));
			}
			if (rng.rand(4) == 0) {
				ids.push_back(0);
			}
			if (rng.rand(4) == 0) {
				ids.push_back(65535);
			}
			if (rng.rand(3) == 0) {
				// Many IDs are searched in another way than few
				for (int32_t id = 20; id < 40; ++id) {
					ids.push_back(id);
				}
				++many_ids_count;
			}
			// Small sizes, so areas often start and end inside of blocks. Can be partly or fully outside.
			const Vector3i position = rand_vector3i(rng, Vector3i(-45, -70, -45), Vector3i(40, 55, 40));
			const Vector3i size = rand_vector3i(rng, Vector3i(1, 1, 1), Vector3i(24, 110, 24));

			const TopVoxels result = find(data, position, size, ids);
			for (int dz = 0; dz < size.z; ++dz) {
				for (int dx = 0; dx < size.x; ++dx) {
					const int x = position.x + dx;
					const int z = position.z + dz;
					const TopVoxel v = result.get(dx, dz);
					ZN_TEST_ASSERT(v == find_in_column(data, x, z, position.y, position.y + size.y - 1, ids));
					if (v.height == TOP_VOXEL_NOT_LOADED) {
						++not_loaded_count;
					} else if (v.height == TOP_VOXEL_NOT_FOUND) {
						++not_found_count;
					} else if (bounds.contains(Vector3i(x, v.height, z))) {
						++found_count;
					} else {
						++found_outside_count;
					}
				}
			}
		}
	}

	// All kinds of results were compared
	ZN_TEST_ASSERT(found_count > 1000);
	ZN_TEST_ASSERT(not_found_count > 1000);
	ZN_TEST_ASSERT(not_loaded_count > 1000);
	ZN_TEST_ASSERT(found_outside_count > 1000);
	ZN_TEST_ASSERT(many_ids_count > 100);
}

void test_top_voxels_block_borders() {
	// A match in one block, with a missing block above, between and below
	for (const bool uniform : { false, true }) {
		for (const bool without_voxels : { false, true }) {
			for (int missing_by = -2; missing_by < 2; ++missing_by) {
				VoxelData data;
				data.set_bounds(Box3i(-16, -32, -16, 32, 64, 32));
				const Vector3i matching_bpos(-1, -1, -1);
				for (int by = -2; by < 2; ++by) {
					const Vector3i bpos(-1, by, -1);
					if (by == missing_by) {
						if (without_voxels) {
							add_block_without_voxels(data, bpos);
						}
						continue;
					}
					std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(VoxelBuffer::DEPTH_16_BIT, 7);
					if (bpos == matching_bpos) {
						if (uniform) {
							voxels->fill(300, CHANNEL);
						} else {
							voxels->set_voxel(300, Vector3i(0, 0, 0), CHANNEL);
							voxels->set_voxel(300, Vector3i(15, 15, 15), CHANNEL);
						}
					}
					add_block(data, bpos, voxels);
				}

				const TopVoxels result = find(data, Vector3i(-16, -32, -16), Vector3i(16, 64, 16), { 300 });
				if (missing_by >= -1) {
					ZN_TEST_ASSERT(result.are_all(TOP_VOXEL_NOT_LOADED, -1));
				} else if (uniform) {
					ZN_TEST_ASSERT(result.are_all(-1, 300));
				} else {
					// A missing block below only matters for columns without a match
					for (int dz = 0; dz < 16; ++dz) {
						for (int dx = 0; dx < 16; ++dx) {
							TopVoxel expected;
							expected.height = TOP_VOXEL_NOT_LOADED;
							if ((dx == 0 && dz == 0) || (dx == 15 && dz == 15)) {
								expected.height = dx == 0 ? -16 : -1;
								expected.id = 300;
							}
							ZN_TEST_ASSERT(result.get(dx, dz) == expected);
						}
					}
				}

				// Missing blocks above and below of the area don't matter
				const TopVoxels layer = find(data, Vector3i(-16, -16, -16), Vector3i(16, 16, 16), { 300 });
				ZN_TEST_ASSERT((layer.get(0, 0).height == TOP_VOXEL_NOT_LOADED) == (missing_by == -1));
				ZN_TEST_ASSERT((layer.get(0, 1).height == TOP_VOXEL_NOT_LOADED) == (missing_by == -1));
			}
		}
	}
}

void test_top_voxels_read_count() {
	VoxelData data;
	data.set_bounds(Box3i(0, 0, 0, 32, 64, 32));
	data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
		add_block(data, bpos, make_block_voxels(VoxelBuffer::DEPTH_8_BIT, bpos.y == 1 ? 1 : 0));
	});
	const Vector3i size(32, 64, 32);

	// Nothing is read in uniform blocks, with and without a match
	TopVoxels result = find(data, Vector3i(), size, { 1 });
	ZN_TEST_ASSERT(result.are_all(31, 1));
	ZN_TEST_ASSERT(result.read_voxel_count == 0);
	result = find(data, Vector3i(), size, { 2 });
	ZN_TEST_ASSERT(result.are_all(TOP_VOXEL_NOT_FOUND, -1));
	ZN_TEST_ASSERT(result.read_voxel_count == 0);

	// One block that isn't uniform, above the match
	const Vector3i mixed_block_origin(16, 48, 0);
	ZN_TEST_ASSERT(data.try_set_voxel(2, mixed_block_origin + Vector3i(3, 5, 4), CHANNEL));
	result = find(data, Vector3i(), size, { 1 });
	ZN_TEST_ASSERT(result.are_all(31, 1));
	ZN_TEST_ASSERT(result.read_voxel_count == 16 * 16 * 16);

	// Columns are read down to their match
	result = find(data, Vector3i(), size, { 1, 2 });
	ZN_TEST_ASSERT(result.get(16 + 3, 4).height == 48 + 5);
	ZN_TEST_ASSERT(result.read_voxel_count == 16 * 16 * 16 - 5);

	// Only the part that is in the area is read
	result = find(data, Vector3i(14, 50, 2), Vector3i(4, 3, 3), { 1 });
	ZN_TEST_ASSERT(result.read_voxel_count == 2 * 3 * 3);

	// Blocks below are not read if all columns have a result
	ZN_TEST_ASSERT(data.try_set_voxel(2, Vector3i(16, 0, 0), CHANNEL));
	result = find(data, Vector3i(), size, { 1 });
	ZN_TEST_ASSERT(result.read_voxel_count == 16 * 16 * 16);

	// Columns that have a result are not searched further
	ZN_TEST_ASSERT(data.try_set_voxel(3, Vector3i(16, 16, 0), CHANNEL));
	ZN_TEST_ASSERT(data.try_set_voxel(3, Vector3i(16, 31, 0), CHANNEL));
	result = find(data, Vector3i(), Vector3i(32, 32, 32), { 3 });
	ZN_TEST_ASSERT(result.get(16, 0).height == 31);
	ZN_TEST_ASSERT(result.read_voxel_count == 16 * 16 * 16 - 15 + 16 * 16 * 16 - 16);
}

void test_top_voxels_no_generator_call() {
	for (const bool streaming : { true, false }) {
		Ref<CountingGenerator> generator(memnew(CountingGenerator));
		VoxelData data;
		data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
		data.set_streaming_enabled(streaming);
		data.set_full_load_completed(!streaming);
		data.set_generator(generator);
		// One column of blocks is missing, the next is there without voxels, and in the others only the lower half is
		data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
			if (bpos.x == -1 || (bpos.x >= 0 && bpos.y < 0)) {
				add_block_without_voxels(data, bpos);
			} else if (bpos.x >= 0) {
				add_block(data, bpos, make_block_voxels(VoxelBuffer::DEPTH_16_BIT, 2));
			}
		});
		for (const int32_t id : { 0, 1, 5 }) {
			const TopVoxels result = find(data, Vector3i(-32, -32, -32), Vector3i(64, 64, 64), { id });
			ZN_TEST_ASSERT(result.are_all(TOP_VOXEL_NOT_LOADED, -1));
		}
		ZN_TEST_ASSERT(generator->call_count == 0);

		// The generator is used by single reads, so it was set up properly
		VoxelSingleValue defval;
		defval.i = 0;
		ZN_TEST_ASSERT(data.get_voxel(Vector3i(-1, 0, 0), CHANNEL, defval).i == 1);
		ZN_TEST_ASSERT(generator->call_count > 0);
	}
}

void test_top_voxels_huge_boxes() {
	// Going through the height of these boxes voxel by voxel, or block by block, would take very long
	const int max_extent = constants::MAX_VOLUME_EXTENT & ~(BLOCK_SIZE - 1);
	const Box3i huge_bounds(
			Vector3i(-max_extent, -max_extent, -max_extent), Vector3i(2 * max_extent, 2 * max_extent, 2 * max_extent)
	);
	const int32_t int_min = std::numeric_limits<int32_t>::min();
	const int32_t int_max = std::numeric_limits<int32_t>::max();
	const Vector3i columns(100, 0, 100);

	{
		// The largest bounds
		VoxelData data;
		data.set_bounds(huge_bounds);
		add_block(data, Vector3i(), make_block_voxels(VoxelBuffer::DEPTH_16_BIT, 1));
		const Vector3i position(-50, huge_bounds.position.y, -50);
		const Vector3i size = columns + Vector3i(0, huge_bounds.size.y, 0);
		ZN_TEST_ASSERT(find(data, position, size, { 1 }).are_all(TOP_VOXEL_NOT_LOADED, -1));

		// Also at the top and bottom of the bounds
		const int top_by = max_extent / BLOCK_SIZE - 1;
		for (int bz = -4; bz < 4; ++bz) {
			for (int bx = -4; bx < 4; ++bx) {
				add_block(data, Vector3i(bx, top_by, bz), make_block_voxels(VoxelBuffer::DEPTH_16_BIT, 1));
			}
		}
		ZN_TEST_ASSERT(find(data, position, size, { 1 }).are_all(max_extent - 1, 1));
		ZN_TEST_ASSERT(find(data, position, size, { 2 }).are_all(TOP_VOXEL_NOT_LOADED, -1));
	}
	{
		// Small bounds in a box as high as possible
		VoxelData data;
		data.set_bounds(Box3i(-64, -16, -64, 128, 32, 128));
		data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
			add_block(data, bpos, make_block_voxels(VoxelBuffer::DEPTH_16_BIT, bpos.y < 0 ? 1 : 2));
		});
		const Vector3i low_position(-50, int_min, -50);
		const Vector3i high_position(-50, 0, -50);
		const Vector3i size = columns + Vector3i(0, int_max, 0);
		// From the lowest coordinate to one below the bounds' voxels at Y=-1
		ZN_TEST_ASSERT(find(data, low_position, size, { 1 }).are_all(-2, 1));
		ZN_TEST_ASSERT(find(data, low_position, size, { 2 }).are_all(TOP_VOXEL_NOT_FOUND, -1));
		ZN_TEST_ASSERT(find(data, low_position, size, { 0 }).are_all(-17, 0));
		ZN_TEST_ASSERT(find(data, high_position, size, { 2 }).are_all(15, 2));
		ZN_TEST_ASSERT(find(data, high_position, size, { 1 }).are_all(TOP_VOXEL_NOT_FOUND, -1));
		ZN_TEST_ASSERT(find(data, high_position, size, { 0, 2 }).are_all(int_max - 1, 0));

		// Fully outside, on each side
		for (const Vector3i position : { Vector3i(1000, int_min, 0), Vector3i(0, int_min, -1000) }) {
			ZN_TEST_ASSERT(find(data, position, size, { 1, 2 }).are_all(TOP_VOXEL_NOT_FOUND, -1));
			ZN_TEST_ASSERT(find(data, position, size, { 0 }).are_all(-2, 0));
		}
	}
	{
		// Wide areas, partly outside
		VoxelData data;
		data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
		const TopVoxels result = find(data, Vector3i(int_max - 1048576, 0, 0), Vector3i(1048576, 1, 1), { 0 });
		ZN_TEST_ASSERT(result.are_all(0, 0));
	}
}

void test_top_voxels_deep_channels() {
	// IDs have up to 16 bits, but blocks can have deeper channels than the format. Higher bits are not ignored.
	for (const VoxelBuffer::Depth depth : { VoxelBuffer::DEPTH_32_BIT, VoxelBuffer::DEPTH_64_BIT }) {
		VoxelData data;
		data.set_bounds(Box3i(0, 0, 0, 16, 32, 16));
		add_block(data, Vector3i(0, 1, 0), make_block_voxels(depth, 0x10001));
		add_block(data, Vector3i(0, 0, 0), make_block_voxels(depth, 0));
		ZN_TEST_ASSERT(find(data, Vector3i(), Vector3i(16, 32, 16), { 1 }).are_all(TOP_VOXEL_NOT_FOUND, -1));
		ZN_TEST_ASSERT(data.try_set_voxel(0x20001, Vector3i(0, 9, 0), CHANNEL));
		ZN_TEST_ASSERT(data.try_set_voxel(65535, Vector3i(0, 5, 0), CHANNEL));
		const TopVoxels result = find(data, Vector3i(), Vector3i(16, 32, 16), { 1, 65535 });
		ZN_TEST_ASSERT(result.get(0, 0).height == 5 && result.get(0, 0).id == 65535);
		ZN_TEST_ASSERT(result.get(1, 0).height == TOP_VOXEL_NOT_FOUND);
	}
}

namespace {

struct WriterContext {
	VoxelData data;
	std::atomic_bool done = { false };
};

} // namespace

void test_top_voxels_during_edits() {
	WriterContext context;
	context.data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	context.data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&context](const Vector3i bpos) {
		add_block(context.data, bpos, make_block_voxels(VoxelBuffer::DEPTH_16_BIT, 1));
	});

	Thread thread;
	thread.start(
			[](void *userdata) {
				WriterContext &ctx = *static_cast<WriterContext *>(userdata);
				SpatialLock3D &spatial_lock = ctx.data.get_spatial_lock(0);
				for (unsigned int i = 0; i < 2000; ++i) {
					// All of a block gets another value at once
					const Vector3i bpos(-static_cast<int>(i & 1), 0, -static_cast<int>((i >> 1) & 1));
					const BoxBounds3i locked_box = BoxBounds3i::from_position(bpos);
					// Wait until a search holds a lock, then write as soon as possible. If the search didn't hold it
					// while it reads, the write would get in between.
					while (spatial_lock.get_locked_boxes_count() == 0) {
						std::this_thread::yield();
					}
					while (!spatial_lock.try_lock_write(locked_box)) {
					}
					{
						std::shared_ptr<VoxelBuffer> voxels = ctx.data.try_get_block_voxels(bpos);
						voxels->fill(1 + ((i >> 2) % 3), CHANNEL);
						if ((i >> 2) % 5 != 0) {
							voxels->decompress_channel(CHANNEL);
						}
					}
					spatial_lock.unlock_write(locked_box);
				}
				ctx.done = true;
			},
			&context
	);

	bool last_read = false;
	while (!last_read) {
		// Read at least once after the last edit
		last_read = context.done;
		const TopVoxels result = find(context.data, Vector3i(-16, -16, -16), Vector3i(32, 32, 32), { 1, 2, 3 });
		for (int dz = 0; dz < 32; ++dz) {
			for (int dx = 0; dx < 32; ++dx) {
				const TopVoxel v = result.get(dx, dz);
				ZN_TEST_ASSERT(v.height == 15 && v.id >= 1 && v.id <= 3);
				// Each block is seen before or after an edit, never in between
				ZN_TEST_ASSERT(v == result.get(dx & ~15, dz & ~15));
			}
		}
	}
	thread.wait_to_finish();
}

void test_top_voxels_during_loading() {
	WriterContext context;
	context.data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));

	Thread thread;
	thread.start(
			[](void *userdata) {
				WriterContext &ctx = *static_cast<WriterContext *>(userdata);
				const Box3i blocks_box(-1, -1, -1, 2, 2, 2);
				for (unsigned int i = 0; i < 1000; ++i) {
					blocks_box.for_each_cell([&ctx, i](const Vector3i bpos) {
						std::shared_ptr<VoxelBuffer> voxels =
								make_block_voxels(VoxelBuffer::DEPTH_8_BIT, bpos.y == 0 ? 0 : 1);
						if (i % 2 == 0) {
							voxels->decompress_channel(CHANNEL);
						}
						add_block(ctx.data, bpos, voxels);
					});
					ctx.data.try_set_voxel(2, Vector3i(3, 4, 5), CHANNEL);
					ctx.data.unload_blocks(blocks_box, 0, nullptr);
				}
				ctx.done = true;
			},
			&context
	);

	bool last_read = false;
	while (!last_read) {
		last_read = context.done;
		const TopVoxels result = find(context.data, Vector3i(-16, -16, -16), Vector3i(32, 32, 32), { 1, 2 });
		for (int dz = 0; dz < 32; ++dz) {
			for (int dx = 0; dx < 32; ++dx) {
				const TopVoxel v = result.get(dx, dz);
				const bool edited = dx == 16 + 3 && dz == 16 + 5 && v.height == 4 && v.id == 2;
				ZN_TEST_ASSERT(
						(v.height == TOP_VOXEL_NOT_LOADED && v.id == -1) || (v.height == -1 && v.id == 1) || edited
				);
			}
		}
	}
	thread.wait_to_finish();
	ZN_TEST_ASSERT(find(context.data, Vector3i(), Vector3i(16, 16, 16), { 1 }).are_all(TOP_VOXEL_NOT_LOADED, -1));
}

} // namespace zylann::voxel::tests
