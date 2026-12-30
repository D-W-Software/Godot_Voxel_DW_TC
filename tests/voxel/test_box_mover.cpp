#include "test_box_mover.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_box_mover.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/print_string.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/memory/memory.h"
#include "../../util/profiling_clock.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include "old_box_mover.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <thread>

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
					voxels->set_voxel((high_bits << 32) | rng.rand(), pos.x, pos.y, pos.z, VoxelBuffer::CHANNEL_DATA5);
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

	const unsigned int channels[] = {
		VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::CHANNEL_SDF, VoxelBuffer::CHANNEL_COLOR, VoxelBuffer::CHANNEL_DATA5
	};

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
					const int max_size =
							i % 25 == 0 ? BLOCK_SIZE * (VoxelData::MAX_READ_BOX_SIZE_IN_BLOCKS - 1) + 1 : 8;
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
				SpatialLock3D &spatial_lock = ctx.data.get_spatial_lock(0);
				const BoxBounds3i locked_box(ctx.blocks_box);
				for (unsigned int i = 0; i < 400; ++i) {
					const uint32_t value = 1 + (i % 2);
					// Wait until a read holds the lock, then write as soon as possible, without sleeping. If reads
					// released the lock before their end, the write would get in between.
					while (spatial_lock.get_locked_boxes_count() == 0) {
						std::this_thread::yield();
					}
					while (!spatial_lock.try_lock_write(locked_box)) {
					}
					ctx.blocks_box.for_each_cell([&ctx, value, i](const Vector3i bpos) {
						std::shared_ptr<VoxelBuffer> voxels = ctx.data.try_get_block_voxels(bpos);
						voxels->fill(value, VoxelBuffer::CHANNEL_TYPE);
						if (i % 4 < 2) {
							// Also read blocks that are not uniform
							voxels->decompress_channel(VoxelBuffer::CHANNEL_TYPE);
						}
					});
					spatial_lock.unlock_write(locked_box);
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
		const bool loaded = context.data.get_voxels_in_box(voxels_box, VoxelBuffer::CHANNEL_TYPE, 5, to_span(values));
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

namespace {

enum ModelID { //
	MODEL_AIR = 0,
	MODEL_CUBE,
	MODEL_BOTTOM_HALF,
	MODEL_TOP_HALF,
	MODEL_STAIRS,
	MODEL_WITHOUT_BOXES,
	MODEL_OTHER_MASK,
	MODEL_COUNT
};

constexpr uint32_t OTHER_MASK = 2;

void add_box_model(VoxelBlockyLibrary &library, std::initializer_list<AABB> boxes, const uint32_t mask) {
	StdVector<AABB> aabbs;
	for (const AABB &aabb : boxes) {
		aabbs.push_back(aabb);
	}
	// Only boxes matter here
	Ref<VoxelBlockyModelEmpty> model;
	model.instantiate();
	model->set_collision_aabbs(to_span(aabbs));
	model->set_collision_mask(mask);
	library.add_model(model);
}

Ref<VoxelMesherBlocky> make_blocky_mesher(const bool solid_outside) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();

	const auto add_model = [&library](std::initializer_list<AABB> boxes, const uint32_t mask) {
		add_box_model(**library, boxes, mask);
	};

	const AABB cube(Vector3(0, 0, 0), Vector3(1, 1, 1));
	const AABB bottom_half(Vector3(0, 0, 0), Vector3(1, 0.5, 1));
	const AABB top_half(Vector3(0, 0.5, 0), Vector3(1, 0.5, 1));

	if (solid_outside) {
		add_model({ cube }, 1);
	} else {
		add_model({}, 1);
	}
	add_model({ cube }, 1);
	add_model({ bottom_half }, 1);
	add_model({ top_half }, 1);
	add_model({ bottom_half, AABB(Vector3(0.5, 0.5, 0), Vector3(0.5, 0.5, 1)) }, 1 | OTHER_MASK);
	add_model({}, 1 | OTHER_MASK);
	add_model({ cube }, OTHER_MASK);
	library->bake();

	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

// Scattered voxels above ground, with a few missing blocks
void add_random_world(VoxelData &data, RandomPCG &rng) {
	const unsigned int lod_count = data.get_lod_count();
	for (unsigned int lod_index = 0; lod_index < lod_count; ++lod_index) {
		data.get_bounds().downscaled(BLOCK_SIZE << lod_index).for_each_cell([&](const Vector3i bpos) {
			const unsigned int kind = rng.rand(12);
			if (kind == 0) {
				return;
			}
			if (kind == 1) {
				ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(lod_index)));
				return;
			}
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
			if (kind > 2) {
				const Vector3i origin = bpos * BLOCK_SIZE;
				Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i rpos) {
					const int y = (origin.y + rpos.y) * (1 << lod_index);
					if (y < 0 || rng.rand(8) == 0) {
						// The last value has no model
						const uint32_t v = y < -2 ? static_cast<uint32_t>(MODEL_CUBE) : 1 + rng.rand(MODEL_COUNT);
						voxels->set_voxel(v, rpos, VoxelBuffer::CHANNEL_TYPE);
						voxels->set_voxel(v, rpos, VoxelBuffer::CHANNEL_COLOR);
					}
				});
			}
			ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, lod_index)));
		});
	}
}

bool is_same(const Vector3 a, const Vector3 b) {
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		if (a[axis] != b[axis] && !(Math::is_nan(a[axis]) && Math::is_nan(b[axis]))) {
			return false;
		}
	}
	return true;
}

constexpr double MARGIN = 0.001;

// Tells if two motions are the same, except for the margins `VoxelBoxMover` keeps in more cases than the old code.
// `rounding` is added to the tolerance.
bool is_same_within_margin(const Vector3 a, const Vector3 b, const Basis &to_local, const double rounding) {
	if (is_same(a, b)) {
		return true;
	}
	const Vector3 diff = to_local.xform(a - b);
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		// Not true with NaN
		if (!(Math::abs(diff[axis]) <= MARGIN + rounding)) {
			return false;
		}
	}
	return true;
}

// Gets the collision boxes of a voxel, in the space of the terrain
void get_collision_boxes(
		const VoxelData &data,
		const VoxelMesher &mesher,
		const Vector3i voxel_pos,
		const uint32_t collision_mask,
		StdVector<AABB> &out_boxes
) {
	out_boxes.clear();
	const VoxelMesherBlocky *mesher_blocky = Object::cast_to<VoxelMesherBlocky>(&mesher);
	if (mesher_blocky == nullptr) {
		if (get_voxel_bits(data, voxel_pos, VoxelBuffer::CHANNEL_COLOR, 0) != 0) {
			out_boxes.push_back(AABB(voxel_pos, Vector3(1, 1, 1)));
		}
		return;
	}
	const Ref<VoxelBlockyLibraryBase> library = mesher_blocky->get_library();
	const blocky::BakedLibrary &baked_library = library->get_baked_data();
	const uint32_t value = get_voxel_bits(data, voxel_pos, VoxelBuffer::CHANNEL_TYPE, 0);
	if (!baked_library.has_model(value) || (baked_library.models[value].box_collision_mask & collision_mask) == 0) {
		return;
	}
	for (const AABB &aabb : baked_library.models[value].box_collision_aabbs) {
		out_boxes.push_back(AABB(aabb.position + voxel_pos, aabb.size));
	}
}

struct MoveInfoStats {
	unsigned int ground_count = 0;
	unsigned int no_ground_count = 0;
	// More than one collision box carries the moved box
	unsigned int shared_ground_count = 0;
	// Rounding decides about the ground
	unsigned int undecided_count = 0;
	unsigned int blocked_count = 0;
};

// Checks what `VoxelBoxMover::move_box` tells about a move, with a search through single voxels below the moved box.
void check_move_info(
		const BoxMoveInfo &info,
		const VoxelData &data,
		const VoxelMesher &mesher,
		const uint32_t collision_mask,
		const Transform3D &to_world,
		const Vector3 pos,
		const Vector3 asked_motion_world,
		const AABB aabb,
		MoveInfoStats &stats
) {
	static constexpr double ROUNDING = 0.00001;

	const Basis to_local = to_world.basis.inverse();
	const Vector3 asked_motion = to_local.xform(asked_motion_world);
	const Vector3 motion = to_local.xform(info.motion);

	// Blocked sides
	ZN_TEST_ASSERT(info.blocked_sides < 64);
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const bool negative_blocked = (info.blocked_sides & (1 << (axis * 2))) != 0;
		const bool positive_blocked = (info.blocked_sides & (2 << (axis * 2))) != 0;
		const double asked_distance = Math::abs(asked_motion[axis]);
		const double distance = asked_motion[axis] < 0 ? -motion[axis] : motion[axis];
		if (asked_distance == 0) {
			ZN_TEST_ASSERT(!negative_blocked && !positive_blocked);
			continue;
		}
		ZN_TEST_ASSERT(!(asked_motion[axis] < 0 ? positive_blocked : negative_blocked));
		if (negative_blocked || positive_blocked) {
			ZN_TEST_ASSERT(distance <= asked_distance + ROUNDING);
			++stats.blocked_count;
		} else if (asked_distance > ROUNDING * asked_motion.length()) {
			ZN_TEST_ASSERT(distance >= asked_distance - ROUNDING);
		}
	}

	if (!info.on_ground) {
		ZN_TEST_ASSERT(info.ground_voxel == Vector3i() && info.ground_position == Vector3());
	}

	// Rising boxes are on no ground
	if (asked_motion.y > ROUNDING * asked_motion.length()) {
		if (motion.y > 2 * ROUNDING) {
			ZN_TEST_ASSERT(!info.on_ground);
			++stats.no_ground_count;
			return;
		}
		if (motion.y > 0) {
			++stats.undecided_count;
			return;
		}
	}

	// Moved box in the space of the terrain
	const AABB local_aabb = Transform3D(to_local, Vector3()).xform(aabb);
	Vector3d box_min;
	Vector3d box_max;
	for (unsigned int i = 0; i < Vector3iUtil::AXIS_COUNT; ++i) {
		double p = 0.0;
		for (unsigned int j = 0; j < Vector3iUtil::AXIS_COUNT; ++j) {
			p += static_cast<double>(to_local.rows[i][j]) *
					(static_cast<double>(pos[j]) + static_cast<double>(info.motion[j]) -
					 static_cast<double>(to_world.origin[j]));
		}
		box_min[i] = p + static_cast<double>(local_aabb.position[i]);
		box_max[i] = box_min[i] + static_cast<double>(local_aabb.size[i]);
	}
	const double middle_x = (box_min.x + box_max.x) * 0.5;
	const double middle_z = (box_min.z + box_max.z) * 0.5;

	struct Carrier {
		Vector3i voxel;
		Vector3d nearest_position;
		double distance;
	};
	StdVector<Carrier> carriers;
	StdVector<AABB> boxes;
	bool undecided = false;

	const Vector3i min_pos(
			static_cast<int>(Math::floor(box_min.x)) - 1,
			static_cast<int>(Math::floor(box_min.y)) - 1,
			static_cast<int>(Math::floor(box_min.z)) - 1
	);
	const Vector3i max_pos(
			static_cast<int>(Math::ceil(box_max.x)) + 1,
			static_cast<int>(Math::floor(box_min.y)) + 1,
			static_cast<int>(Math::ceil(box_max.z)) + 1
	);
	Box3i::from_min_max(min_pos, max_pos).for_each_cell([&](const Vector3i voxel_pos) {
		get_collision_boxes(data, mesher, voxel_pos, collision_mask, boxes);
		for (const AABB &box : boxes) {
			const Vector3d other_min(box.position.x, box.position.y, box.position.z);
			const Vector3d other_max = other_min + Vector3d(box.size.x, box.size.y, box.size.z);
			// How far the condition is from not being true
			const double gap = box_min.y - other_max.y;
			double reserve = math::min(gap, 2 * MARGIN - gap);
			reserve = math::min(reserve, math::min(box_max.x - other_min.x, other_max.x - box_min.x));
			reserve = math::min(reserve, math::min(box_max.z - other_min.z, other_max.z - box_min.z));
			if (Math::abs(reserve) < 2 * ROUNDING) {
				undecided = true;
			}
			if (reserve <= 0) {
				continue;
			}
			Carrier carrier;
			carrier.voxel = voxel_pos;
			carrier.nearest_position = Vector3d(
					math::clamp(middle_x, other_min.x, other_max.x),
					other_max.y,
					math::clamp(middle_z, other_min.z, other_max.z)
			);
			const double dx = carrier.nearest_position.x - middle_x;
			const double dz = carrier.nearest_position.z - middle_z;
			carrier.distance = Math::sqrt(dx * dx + dz * dz);
			carriers.push_back(carrier);
		}
	});

	if (undecided) {
		++stats.undecided_count;
		return;
	}
	ZN_TEST_ASSERT(info.on_ground == (carriers.size() > 0));
	if (carriers.size() == 0) {
		++stats.no_ground_count;
		return;
	}

	double min_distance = std::numeric_limits<double>::max();
	for (const Carrier &carrier : carriers) {
		min_distance = math::min(min_distance, carrier.distance);
	}
	const Carrier *expected = nullptr;
	for (const Carrier &carrier : carriers) {
		if (carrier.distance > min_distance + 3 * ROUNDING) {
			continue;
		}
		if (carrier.distance > min_distance + 0.3 * ROUNDING) {
			// Neither the same distance nor clearly farther
			++stats.undecided_count;
			return;
		}
		if (expected == nullptr || carrier.voxel.z < expected->voxel.z ||
			(carrier.voxel.z == expected->voxel.z &&
			 (carrier.voxel.x < expected->voxel.x ||
			  (carrier.voxel.x == expected->voxel.x && carrier.voxel.y < expected->voxel.y)))) {
			expected = &carrier;
		}
	}
	ZN_TEST_ASSERT(info.ground_voxel == expected->voxel);
	const Vector3 expected_position = to_world.xform(to_vec3(expected->nearest_position));
	ZN_TEST_ASSERT(info.ground_position.distance_to(expected_position) < 0.0001);

	++stats.ground_count;
	stats.shared_ground_count += carriers.size() > 1 ? 1 : 0;
}

struct MoverSettings {
	uint32_t collision_mask = 0xffffffff;
	bool step_climbing = false;
	double rounding = 0.00001;
};

// Moves a box with the current code and the old code, which must give the same results within the margin, unless one of
// them climbed.
// Returns true if something was in the way.
bool compare_motion(
		const VoxelData &data,
		const VoxelMesher &mesher,
		const Transform3D &to_world,
		const Vector3 pos,
		const Vector3 motion,
		const AABB aabb,
		const MoverSettings settings,
		MoveInfoStats *info_stats = nullptr
) {
	OldBoxMover old_mover;
	old_mover.collision_mask = settings.collision_mask;
	old_mover.step_climbing_enabled = settings.step_climbing;

	Ref<VoxelBoxMover> mover;
	mover.instantiate();
	mover->set_collision_mask(settings.collision_mask);
	mover->set_step_climbing_enabled(settings.step_climbing);
	mover->set_max_step_height(old_mover.max_step_height);

	const Vector3 expected = old_mover.get_motion(pos, motion, aabb, data, to_world, mesher);
	const Vector3 result = mover->get_motion(pos, motion, aabb, data, to_world, mesher);
	ZN_TEST_ASSERT(settings.step_climbing || (!mover->has_stepped_up() && !old_mover.has_stepped_up));
	if (!mover->has_stepped_up() && !old_mover.has_stepped_up) {
		ZN_TEST_ASSERT(is_same_within_margin(result, expected, to_world.basis.inverse(), settings.rounding));
	}

	// Buffers are large enough after the first call
	const size_t capacity = VoxelBoxMover::testing_get_buffers_capacity();
	const Vector3 result2 = mover->get_motion(pos, motion, aabb, data, to_world, mesher);
	ZN_TEST_ASSERT(is_same(result2, result));
	ZN_TEST_ASSERT(VoxelBoxMover::testing_get_buffers_capacity() == capacity);

	// Telling what was touched does not change the motion
	const bool stepped_up = mover->has_stepped_up();
	const BoxMoveInfo info = mover->move_box(pos, motion, aabb, data, to_world, mesher);
	ZN_TEST_ASSERT(is_same(info.motion, result));
	ZN_TEST_ASSERT(info.stepped_up == stepped_up && mover->has_stepped_up() == stepped_up);
	if (info_stats != nullptr) {
		check_move_info(info, data, mesher, settings.collision_mask, to_world, pos, motion, aabb, *info_stats);
	}

	const AABB world_box(aabb.position + pos, aabb.size);
	ZN_TEST_ASSERT(
			mover->intersects(world_box, data, to_world, mesher) ==
			old_mover.intersects(world_box, data, to_world, mesher)
	);

	return !result.is_equal_approx(motion);
}

AABB make_centered_aabb(const Vector3 size) {
	return AABB(-size * 0.5, size);
}

} // namespace

void test_box_mover_same_results() {
	// Not aligned to blocks
	const Box3i bounds = Box3i::from_min_max(Vector3i(-40, -20, -38), Vector3i(41, 25, 40));

	Ref<VoxelMesherCubes> mesher_cubes;
	mesher_cubes.instantiate();
	const Ref<VoxelMesher> meshers[] = { make_blocky_mesher(false), make_blocky_mesher(true), mesher_cubes };

	const Transform3D transforms[] = {
		Transform3D(),
		Transform3D(Basis(), Vector3(10.25, -20, 30.7)),
		Transform3D(Basis::from_scale(Vector3(0.5, 0.5, 0.5)), Vector3(10, -20, 30)),
		Transform3D(Basis::from_scale(Vector3(2, 1, 3)), Vector3()),
		Transform3D(Basis(Vector3(0, 1, 0), math::PI<real_t> * 0.5), Vector3(-3, 4, 5)),
		Transform3D(Basis(Vector3(1, 0, 0), math::PI<real_t> * 0.5), Vector3(-3, 4, 5)),
	};

	const AABB aabbs[] = {
		make_centered_aabb(Vector3(0.6, 1.8, 0.6)),
		make_centered_aabb(Vector3(3, 3, 3)),
		make_centered_aabb(Vector3(0.25, 0.25, 0.25)),
	};

	const uint32_t masks[] = { 0xffffffff, 1, OTHER_MASK, 0 };

	RandomPCG rng;
	rng.seed(131183);

	unsigned int blocked_count = 0;
	unsigned int free_count = 0;
	MoveInfoStats info_stats;

	for (const bool streaming : { true, false }) {
		for (const unsigned int lod_count : { 1, 3 }) {
			VoxelData data;
			data.set_lod_count(lod_count);
			data.set_bounds(bounds);
			data.set_streaming_enabled(streaming);
			data.set_full_load_completed(!streaming);
			if (lod_count > 1) {
				data.set_generator(Ref<PositionGenerator>(memnew(PositionGenerator)));
			}
			add_random_world(data, rng);

			for (const Ref<VoxelMesher> &mesher : meshers) {
				for (const Transform3D &to_world : transforms) {
					const bool is_exact =
							to_world.basis == Basis() || to_world.basis.get_scale() == Vector3(0.5, 0.5, 0.5);
					for (unsigned int i = 0; i < 120; ++i) {
						Vector3 pos = to_vec3(rand_vector3i(rng, -50 * 16, 50 * 16)) / 16.0;
						// Mostly around the ground
						if (i % 4 != 0) {
							pos.y = rand_range(rng, -16, 80) / 16.0;
						}
						// Some boxes are aligned to voxels, and most are not. In rotated terrains, rounding decides if
						// aligned boxes touch or overlap, and the old code rounds differently.
						if (i % 3 != 0 || !is_exact) {
							pos += Vector3(rng.randf(), rng.randf(), rng.randf());
						}

						const float speed = i % 10 == 0 ? 8.f : 0.4f;
						Vector3 motion =
								Vector3(rng.randf() - 0.5f, rng.randf() - 0.5f, rng.randf() - 0.5f) * 2.f * speed;
						if (i % 5 == 0) {
							motion[rng.rand(3)] = 0;
						}

						MoverSettings settings;
						settings.collision_mask = masks[i % 2 == 0 ? 0 : rng.rand(4)];
						settings.step_climbing = rng.rand(2) == 0;

						if (compare_motion(
									data,
									**mesher,
									to_world,
									to_world.xform(pos),
									to_world.basis.xform(motion),
									aabbs[rng.rand(3)],
									settings,
									&info_stats
							)) {
							++blocked_count;
						} else {
							++free_count;
						}
					}
				}

				// Long moves, from one side of the bounds to the other
				MoverSettings settings;
				settings.step_climbing = true;
				compare_motion(
						data, **mesher, Transform3D(), Vector3(-100, 5, 1), Vector3(200, 0, 0), aabbs[0], settings
				);
				compare_motion(
						data, **mesher, Transform3D(), Vector3(2, 150, 1), Vector3(0, -200, 0), aabbs[0], settings
				);
				compare_motion(
						data, **mesher, Transform3D(), Vector3(-100, 5, 100), Vector3(200, -4, -200), aabbs[0], settings
				);
			}
		}
	}

	// Make sure the test covers both
	ZN_TEST_ASSERT(blocked_count > 500);
	ZN_TEST_ASSERT(free_count > 500);
	print_line(
			format("Moves in transformed terrains: {} on ground, {} of them on several boxes, {} not, {} undecided",
				   info_stats.ground_count,
				   info_stats.shared_ground_count,
				   info_stats.no_ground_count,
				   info_stats.undecided_count)
	);
	ZN_TEST_ASSERT(info_stats.ground_count > 300);
	ZN_TEST_ASSERT(info_stats.shared_ground_count > 150);
	ZN_TEST_ASSERT(info_stats.no_ground_count > 500);
	ZN_TEST_ASSERT(info_stats.undecided_count < 500);
}

void test_box_mover_huge_areas() {
	const real_t inf = std::numeric_limits<real_t>::infinity();
	const real_t nan = std::numeric_limits<real_t>::quiet_NaN();

	const Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(false);
	const Ref<VoxelMesherBlocky> mesher_solid_outside = make_blocky_mesher(true);
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));

	RandomPCG rng;
	rng.seed(131183);

	{
		VoxelData data;
		data.set_bounds(Box3i::from_min_max(Vector3i(-32, -32, -32), Vector3i(32, 32, 32)));
		add_random_world(data, rng);

		// Can't be searched
		for (const real_t v : { inf, -inf, nan, real_t(1e12), real_t(-1e12) }) {
			for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
				Vector3 vec(0.1, 0.2, 0.3);
				vec[axis] = v;
				compare_motion(data, **mesher, Transform3D(), Vector3(), vec, aabb, MoverSettings());
				compare_motion(data, **mesher, Transform3D(), vec, Vector3(0, -1, 0), aabb, MoverSettings());
				compare_motion(
						data,
						**mesher,
						Transform3D(),
						Vector3(),
						Vector3(0, -1, 0),
						AABB(vec, aabb.size),
						MoverSettings()
				);
			}
		}
	}

	// Long moves in large bounds are read in several parts, sometimes with less than a layer or a row at once
	{
		VoxelData data;
		data.set_bounds(Box3i::from_min_max(Vector3i(-400000, -32, -32), Vector3i(400000, 1000, 32)));
		Box3i(-2, -2, -2, 4, 4, 4).for_each_cell([&](const Vector3i bpos) {
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
			Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i rpos) {
				if (rng.rand(200) == 0) {
					voxels->set_voxel(MODEL_CUBE, rpos, VoxelBuffer::CHANNEL_TYPE);
				}
			});
			ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
		});

		const AABB small_aabb = make_centered_aabb(Vector3(0.6, 0.6, 0.6));
		// The old code is less precise far from the origin
		MoverSettings far_settings;
		far_settings.rounding = 0.05;
		for (const Ref<VoxelMesherBlocky> &m : { mesher, mesher_solid_outside }) {
			// Several layers
			compare_motion(
					data, **m, Transform3D(), Vector3(-50, -20, -20), Vector3(100, 70, 60), small_aabb, far_settings
			);
			// Several rows of a layer
			compare_motion(
					data, **m, Transform3D(), Vector3(-300, 0.5, 0.5), Vector3(600, 500, 0), small_aabb, far_settings
			);
			// Part of a row
			compare_motion(
					data,
					**m,
					Transform3D(),
					Vector3(-140000, 0.5, 0.5),
					Vector3(300000, 0, 0),
					small_aabb,
					far_settings
			);
		}
	}

	// Nothing is searched outside of the bounds, so this does not take long
	{
		VoxelData data;
		data.set_bounds(Box3i::from_min_max(Vector3i(-16, -16, -16), Vector3i(16, 16, 16)));
		data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&data](const Vector3i bpos) {
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
			voxels->fill(bpos.y < 0 ? MODEL_CUBE : MODEL_AIR, VoxelBuffer::CHANNEL_TYPE);
			ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
		});
		Ref<VoxelBoxMover> mover;
		mover.instantiate();
		const Vector3 motion =
				mover->get_motion(Vector3(0.5, 5, 0.5), Vector3(0, -1.0e9, 0), aabb, data, Transform3D(), **mesher);
		ZN_TEST_ASSERT(Math::abs(motion.y - (-5.0 + 0.9 + 0.001)) < 0.0001);
		const AABB huge_box(Vector3(-1.0e9, 0.5, -1.0e9), Vector3(2.0e9, 1.0, 2.0e9));
		ZN_TEST_ASSERT(mover->intersects(huge_box, data, Transform3D(), **mesher) == false);
	}
}

void test_box_mover_keeps_buffers() {
	// Runs in a new thread, where buffers are empty at first
	struct Context {
		VoxelData data;
		Ref<VoxelMesherBlocky> mesher;

		static void run(void *userdata) {
			const Context &ctx = *static_cast<Context *>(userdata);
			const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
			const Vector3 motion(0.1, -0.5, 0.1);
			Ref<VoxelBoxMover> mover;
			mover.instantiate();

			const auto move = [&](const Vector3 pos) {
				return mover->get_motion(pos, motion, aabb, ctx.data, Transform3D(), **ctx.mesher);
			};

			ZN_TEST_ASSERT(VoxelBoxMover::testing_get_buffers_capacity() == 0);

			// In the air, only voxels need memory
			ZN_TEST_ASSERT(is_same(move(Vector3(8.5, 8.0, 8.5)), motion));
			const size_t voxels_capacity = VoxelBoxMover::testing_get_buffers_capacity();
			ZN_TEST_ASSERT(voxels_capacity > 0);

			// On the ground, boxes need memory too. It must be kept for the next calls.
			ZN_TEST_ASSERT(!is_same(move(Vector3(8.5, 1.0, 8.5)), motion));
			const size_t capacity = VoxelBoxMover::testing_get_buffers_capacity();
			ZN_TEST_ASSERT(capacity > voxels_capacity);

			ZN_TEST_ASSERT(is_same(move(Vector3(8.5, 8.0, 8.5)), motion));
			ZN_TEST_ASSERT(!is_same(move(Vector3(8.5, 1.0, 8.5)), motion));
			ZN_TEST_ASSERT(VoxelBoxMover::testing_get_buffers_capacity() == capacity);

			// Voxels of boxes need memory too, but only once
			const auto move_and_report = [&](const Vector3 pos) {
				return mover->move_box(pos, motion, aabb, ctx.data, Transform3D(), **ctx.mesher);
			};
			ZN_TEST_ASSERT(move_and_report(Vector3(8.5, 1.0, 8.5)).on_ground);
			const size_t capacity_with_voxels = VoxelBoxMover::testing_get_buffers_capacity();
			ZN_TEST_ASSERT(capacity_with_voxels > capacity);
			for (unsigned int i = 0; i < 10000; ++i) {
				const bool in_air = i % 3 == 0;
				ZN_TEST_ASSERT(move_and_report(Vector3(8.5, in_air ? 8.0 : 1.0, 8.5)).on_ground == !in_air);
				ZN_TEST_ASSERT(VoxelBoxMover::testing_get_buffers_capacity() == capacity_with_voxels);
			}
		}
	};

	Context context;
	context.mesher = make_blocky_mesher(false);
	context.data.set_bounds(Box3i(0, -16, 0, 16, 32, 16));
	for (const int y : { -1, 0 }) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
		voxels->fill(y < 0 ? MODEL_CUBE : MODEL_AIR, VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(context.data.try_set_block(Vector3i(0, y, 0), VoxelDataBlock(voxels, 0)));
	}

	Thread thread;
	thread.start(Context::run, &context);
	thread.wait_to_finish();
}

void test_box_mover_nested_in_generator() {
	// A generator that runs while a box is moved can move a box too, even though both use buffers of the same thread
	struct Context {
		VoxelData data;
		// Another terrain, solid where the first one is not. If the nested call left its boxes in the buffers of the
		// first call, they would be in the way.
		VoxelData solid_data;
		Ref<VoxelMesherBlocky> mesher;
		AABB aabb;

		static void move_box(void *userdata) {
			Context &context = *static_cast<Context *>(userdata);
			Ref<VoxelBoxMover> mover;
			mover.instantiate();
			const Vector3 motion = mover->get_motion(
					Vector3(0.5, 3.5, 0.5),
					Vector3(5, -12, 5),
					context.aabb,
					context.solid_data,
					Transform3D(),
					**context.mesher
			);
			ZN_TEST_ASSERT(motion.is_finite());
		}
	};

	Context context;
	context.mesher = make_blocky_mesher(false);
	context.aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	context.data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	context.data.set_streaming_enabled(false);
	context.data.set_full_load_completed(true);

	context.solid_data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	context.solid_data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&context](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
		voxels->fill(MODEL_CUBE, VoxelBuffer::CHANNEL_TYPE);
		ZN_TEST_ASSERT(context.solid_data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});

	Ref<PositionGenerator> generator(memnew(PositionGenerator));
	generator->userdata = &context;
	context.data.set_generator(generator);

	const Vector3 pos(0.5, 3.5, 0.5);
	const Vector3 motion(3, -10, 2);

	OldBoxMover old_mover;
	const Vector3 expected =
			old_mover.get_motion(pos, motion, context.aabb, context.data, Transform3D(), **context.mesher);
	// Something can still move, so boxes of the nested call would make a difference
	ZN_TEST_ASSERT(expected.length() > 0.1);

	generator->on_first_use = Context::move_box;
	Ref<VoxelBoxMover> mover;
	mover.instantiate();
	const Vector3 result = mover->get_motion(pos, motion, context.aabb, context.data, Transform3D(), **context.mesher);
	ZN_TEST_ASSERT(generator->on_first_use == nullptr);
	ZN_TEST_ASSERT(is_same_within_margin(result, expected, Basis(), 0.00001));
}

namespace {

// Models for steps of any height. The value of a voxel tells its box:
// - 0: air
// - 1 to 100: from the bottom of the voxel up to that many hundredths
// - 101 to 199: from that many hundredths (minus 100) up to the top of the voxel
constexpr unsigned int HUNDREDTHS = 100;

AABB get_step_box(const unsigned int value) {
	if (value <= HUNDREDTHS) {
		return AABB(Vector3(), Vector3(1, value / 100.0, 1));
	}
	const real_t bottom = (value - HUNDREDTHS) / 100.0;
	return AABB(Vector3(0, bottom, 0), Vector3(1, 1 - bottom, 1));
}

Ref<VoxelMesherBlocky> make_step_mesher() {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	add_box_model(**library, {}, 1);
	for (unsigned int value = 1; value < 2 * HUNDREDTHS; ++value) {
		add_box_model(**library, { get_step_box(value) }, 1);
	}
	library->bake();

	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

// Makes a loaded world with the values of `get_value(pos)`
template <typename F>
void make_step_world(VoxelData &data, const Box3i block_box, F get_value) {
	data.set_bounds(Box3i(block_box.position * BLOCK_SIZE, block_box.size * BLOCK_SIZE));
	block_box.for_each_cell([&](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
		Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i rpos) {
			voxels->set_voxel(get_value(bpos * BLOCK_SIZE + rpos), rpos, VoxelBuffer::CHANNEL_TYPE);
		});
		ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});
}

// Gets the value of a voxel in a column filled up to a height in hundredths
int get_column_value(const int height, const int y) {
	return math::clamp(height - y * static_cast<int>(HUNDREDTHS), 0, static_cast<int>(HUNDREDTHS));
}

// Stores a position with 32 bits, like scenes do unless the engine is built with double precision
Vector3 round_to_32_bits(const Vector3 v) {
	return Vector3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
}

// A box in a world of steps
struct StepWalker {
	const VoxelData *data = nullptr;
	const VoxelMesher *mesher = nullptr;
	Ref<VoxelBoxMover> mover;
	Transform3D to_world;
	AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	Vector3 pos;
	double fall_speed = 0.0;
	bool store_32_bits = true;

	StepWalker(const VoxelData &p_data, const VoxelMesher &p_mesher) : data(&p_data), mesher(&p_mesher) {
		mover.instantiate();
		mover->set_step_climbing_enabled(true);
	}

	Vector3 get_motion(const Vector3 motion) const {
		return mover->get_motion(pos, motion, aabb, *data, to_world, *mesher);
	}

	void apply(const Vector3 motion) {
		pos += motion;
		if (store_32_bits) {
			pos = round_to_32_bits(pos);
		}
	}

	// Moves during one frame, with gravity
	void walk(const Vector3 velocity, const double delta) {
		static constexpr double GRAVITY = 20.0;
		fall_speed += GRAVITY * delta;
		const Vector3 wanted(velocity.x * delta, -fall_speed * delta, velocity.z * delta);
		const Vector3 motion = get_motion(wanted);
		if (motion.y > wanted.y) {
			fall_speed = 0.0;
		}
		apply(motion);
	}

	// Box in the space of the terrain, without any rounding if the terrain is only moved
	void get_exact_box(Vector3d &out_min, Vector3d &out_max) const {
		const Transform3D to_local = to_world.affine_inverse();
		const AABB local_aabb = Transform3D(to_local.basis, Vector3()).xform(aabb);
		for (unsigned int i = 0; i < Vector3iUtil::AXIS_COUNT; ++i) {
			double p = 0.0;
			for (unsigned int j = 0; j < Vector3iUtil::AXIS_COUNT; ++j) {
				p += static_cast<double>(to_local.basis.rows[i][j]) *
						(static_cast<double>(pos[j]) - static_cast<double>(to_world.origin[j]));
			}
			out_min[i] = p + static_cast<double>(local_aabb.position[i]);
			out_max[i] = out_min[i] + static_cast<double>(local_aabb.size[i]);
		}
	}

	// Calls `action(obstacle_min, obstacle_max)` for all collision boxes in voxels touched by an area
	template <typename F>
	void for_each_obstacle(const Vector3d area_min, const Vector3d area_max, F action) const {
		Vector3i min_pos;
		Vector3i max_pos;
		for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
			min_pos[axis] = static_cast<int>(Math::floor(area_min[axis]));
			max_pos[axis] = static_cast<int>(Math::ceil(area_max[axis]));
		}
		Box3i::from_min_max(min_pos, max_pos).for_each_cell([&](const Vector3i voxel_pos) {
			const uint32_t value = get_voxel_bits(*data, voxel_pos, VoxelBuffer::CHANNEL_TYPE, 0);
			if (value == 0) {
				return;
			}
			const AABB box = get_step_box(value);
			Vector3d obstacle_min;
			Vector3d obstacle_max;
			for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
				obstacle_min[axis] = static_cast<double>(voxel_pos[axis]) + static_cast<double>(box.position[axis]);
				obstacle_max[axis] = obstacle_min[axis] + static_cast<double>(box.size[axis]);
			}
			action(obstacle_min, obstacle_max);
		});
	}

	// Gets how deep the box is in a collision box, or 0 if it is in none
	double get_depth_inside() const {
		Vector3d box_min;
		Vector3d box_max;
		get_exact_box(box_min, box_max);
		double max_depth = 0.0;
		for_each_obstacle(box_min, box_max, [&](const Vector3d obstacle_min, const Vector3d obstacle_max) {
			double depth = std::numeric_limits<double>::max();
			for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
				depth = math::min(
						depth, math::min(obstacle_max[axis] - box_min[axis], box_max[axis] - obstacle_min[axis])
				);
			}
			max_depth = math::max(max_depth, depth);
		});
		return max_depth;
	}

	// Gets the free space below the box, up to one voxel
	double get_space_below() const {
		Vector3d box_min;
		Vector3d box_max;
		get_exact_box(box_min, box_max);
		double space = 1.0;
		Vector3d area_min = box_min;
		area_min.y -= 1.0;
		for_each_obstacle(area_min, box_max, [&](const Vector3d obstacle_min, const Vector3d obstacle_max) {
			if (obstacle_max.y <= box_min.y && obstacle_min.x < box_max.x && obstacle_max.x > box_min.x &&
				obstacle_min.z < box_max.z && obstacle_max.z > box_min.z) {
				space = math::min(space, box_min.y - obstacle_max.y);
			}
		});
		return space;
	}
};

constexpr double STEP_SPEEDS[] = { 0.1, 0.3, 1.0, 3.0, 10.0 };
constexpr int STEP_CALL_RATES[] = { 30, 60, 144, 240 };

} // namespace

void test_box_mover_steps_at_any_speed() {
	// Up four steps, each one voxel deep, then on flat ground
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();
	// It takes a whole number of calls with all speeds and rates
	const double distance = 5.0;

	struct Course {
		Vector3i direction;
		// Speed along the steps, relative to the speed towards them
		double side;
		Transform3D to_world;
	};
	const Course courses[] = {
		{ Vector3i(1, 0, 0), 0.0, Transform3D() },
		{ Vector3i(0, 0, -1), 0.6, Transform3D() },
		{ Vector3i(-1, 0, 0), 0.0, Transform3D(Basis(Vector3(0, 1, 0), math::PI<real_t> * 0.5), Vector3(-3, 4, 5)) },
	};

	for (const int step_height : { 10, 25, 50 }) {
		for (const Course &course : courses) {
			const auto get_progress = [&course](const Vector3i pos) {
				const int p = pos.x * course.direction.x + pos.z * course.direction.z;
				// Voxels are at the other side of their position in negative directions
				return course.direction.x + course.direction.z > 0 ? p : p - 1;
			};
			VoxelData data;
			make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [&](const Vector3i pos) {
				return get_column_value(step_height * math::clamp(get_progress(pos) + 1, 0, 4), pos.y);
			});

			Vector3 min_end;
			Vector3 max_end;
			bool first = true;

			for (const double speed : STEP_SPEEDS) {
				for (const int rate : STEP_CALL_RATES) {
					StepWalker walker(data, **mesher);
					walker.to_world = course.to_world;
					const Vector3 direction = to_vec3(course.direction);
					const Vector3 side(direction.z, 0, direction.x);
					// The front of the box starts half a voxel before the first step
					const Vector3 start = direction * -0.8 + Vector3(0, 0.9 + MARGIN, 0);
					walker.pos = round_to_32_bits(course.to_world.xform(start));

					const Vector3 velocity = course.to_world.basis.xform((direction + side * course.side) * speed);
					const int call_count = static_cast<int>(Math::round(distance / speed * rate));
					int climb_count = 0;
					for (int i = 0; i < call_count; ++i) {
						walker.walk(velocity, 1.0 / rate);
						climb_count += walker.mover->has_stepped_up() ? 1 : 0;
						ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
					}
					ZN_TEST_ASSERT(climb_count == 4);

					const Vector3 end = course.to_world.affine_inverse().xform(walker.pos);
					Vector3 expected = start + (direction + side * course.side) * distance;
					expected.y += step_height * 4 / 100.0;
					ZN_TEST_ASSERT(end.distance_to(expected) < 0.01);

					min_end = first ? end : Vector3(math::min(min_end, end));
					max_end = first ? end : Vector3(math::max(max_end, end));
					first = false;
				}
			}
			ZN_TEST_ASSERT((max_end - min_end).length() < 0.01);
		}
	}
}

void test_box_mover_too_high_steps() {
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();

	for (const int height : { 51, 100, 151 }) {
		VoxelData data;
		make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [height](const Vector3i pos) {
			return get_column_value(pos.x >= 0 ? height : 0, pos.y);
		});
		for (const double speed : STEP_SPEEDS) {
			for (const int rate : STEP_CALL_RATES) {
				for (const bool falling_option : { false, true }) {
					StepWalker walker(data, **mesher);
					walker.mover->set_falling_step_climbing_enabled(falling_option);
					walker.pos = round_to_32_bits(Vector3(-0.35, 0.9 + MARGIN, 0.2));
					// Far enough to reach the step
					const int call_count = static_cast<int>(Math::ceil(0.1 / speed * rate)) + 200;
					for (int i = 0; i < call_count; ++i) {
						walker.walk(Vector3(speed, 0, speed * 0.1), 1.0 / rate);
						ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
						ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
					}
					ZN_TEST_ASSERT(walker.pos.y < 0.91);
					ZN_TEST_ASSERT(Math::abs(walker.pos.x - (-0.3 - MARGIN)) < 0.0001);
				}
			}
		}
	}

	// The limit is a setting
	VoxelData data;
	make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		return get_column_value(pos.x >= 0 ? 50 : 0, pos.y);
	});
	const real_t inf = std::numeric_limits<real_t>::infinity();
	const real_t nan = std::numeric_limits<real_t>::quiet_NaN();
	StepWalker walker(data, **mesher);
	walker.pos = Vector3(-0.35, 0.9 + MARGIN, 0.2);
	const Vector3 motion(0.2, -0.01, 0);
	for (const real_t max_height : { real_t(0), real_t(-0.5), real_t(-10), -inf, nan, real_t(0.0005), real_t(0.49) }) {
		walker.mover->set_max_step_height(max_height);
		const Vector3 result = walker.get_motion(motion);
		ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
		ZN_TEST_ASSERT(result.distance_to(Vector3(0.05 - MARGIN, 0, 0)) < 0.0001);
	}
	for (const real_t max_height : { real_t(0.5), real_t(3), real_t(1.0e10), inf }) {
		walker.mover->set_max_step_height(max_height);
		const Vector3 result = walker.get_motion(motion);
		ZN_TEST_ASSERT(walker.mover->has_stepped_up());
		ZN_TEST_ASSERT(result.distance_to(Vector3(0.2, 0.5, 0)) < 0.0001);
	}
}

void test_box_mover_steps_under_overhangs() {
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();
	static constexpr int STEP_HEIGHT = 25;

	enum Place { OVER_START, OVER_STEP, OVER_BOTH, PLACE_COUNT };

	// On the step, the top of the box is at 2.05
	for (const int ceiling : { 204, 206, 230, 254 }) {
		for (int place = 0; place < PLACE_COUNT; ++place) {
			VoxelData data;
			make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [ceiling, place](const Vector3i pos) {
				const bool on_step = pos.x >= 0;
				if (pos.y == 2 && (place == OVER_BOTH || on_step == (place == OVER_STEP))) {
					return static_cast<int>(HUNDREDTHS) + ceiling - 200;
				}
				return get_column_value(on_step ? STEP_HEIGHT : 0, pos.y);
			});
			const bool fits = ceiling > 205;

			for (const double speed : STEP_SPEEDS) {
				for (const int rate : STEP_CALL_RATES) {
					StepWalker walker(data, **mesher);
					walker.pos = round_to_32_bits(Vector3(-0.35, 0.9 + MARGIN, 0.2));
					const int call_count = static_cast<int>(Math::ceil(0.7 / speed * rate));
					int climb_count = 0;
					for (int i = 0; i < call_count; ++i) {
						walker.walk(Vector3(speed, 0, 0), 1.0 / rate);
						climb_count += walker.mover->has_stepped_up() ? 1 : 0;
						ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
					}
					ZN_TEST_ASSERT(climb_count == (fits ? 1 : 0));
					ZN_TEST_ASSERT((walker.pos.x > 0.3) == fits);
					ZN_TEST_ASSERT(Math::abs(walker.pos.y - (fits ? 1.151 : 0.901)) < 0.001);
				}
			}
		}
	}

	// If there is no room for a higher step, a lower one before it is climbed
	VoxelData data;
	make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		if (pos.y == 2) {
			return static_cast<int>(HUNDREDTHS) + 10;
		}
		return get_column_value(pos.x > 0 ? 50 : (pos.x == 0 ? 25 : 0), pos.y);
	});
	StepWalker walker(data, **mesher);
	walker.pos = Vector3(-0.35, 0.9 + MARGIN, 0.2);
	const Vector3 result = walker.get_motion(Vector3(2, -0.01, 0));
	ZN_TEST_ASSERT(walker.mover->has_stepped_up());
	ZN_TEST_ASSERT(result.distance_to(Vector3(1.05 - MARGIN, 0.25, 0)) < 0.0001);
}

void test_box_mover_step_directions() {
	// A step on one side and a wall on another
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();
	VoxelData data;
	make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		return get_column_value(pos.z >= 4 ? 300 : (pos.x >= 0 ? 50 : 0), pos.y);
	});
	StepWalker walker(data, **mesher);
	const Vector3 beside_step = Vector3(-0.3 - MARGIN, 0.9 + MARGIN, 0.2);

	const auto climbs = [&walker](const Vector3 pos, const Vector3 motion) {
		walker.pos = pos;
		const Vector3 result = walker.get_motion(motion);
		// Never goes farther than allowed, whatever the motion is
		const double length = Vector2(motion.x, motion.z).length();
		ZN_TEST_ASSERT(Vector2(result.x, result.z).length() < length + 0.0016);
		return walker.mover->has_stepped_up();
	};

	// The rule is about the direction, not the speed
	for (const double length : { 0.0001, 0.001, 0.01, 0.1, 1.0 }) {
		ZN_TEST_ASSERT(climbs(beside_step, Vector3(1, 0, 0) * length));
		ZN_TEST_ASSERT(climbs(beside_step, Vector3(1, 0, -1) * length));
		ZN_TEST_ASSERT(climbs(beside_step, Vector3(0.055, 0, -1) * length));
		ZN_TEST_ASSERT(!climbs(beside_step, Vector3(0.045, 0, -1) * length));
		ZN_TEST_ASSERT(!climbs(beside_step, Vector3(0, 0, -1) * length));
		ZN_TEST_ASSERT(!climbs(beside_step, Vector3(-1, 0, 0) * length));
		// In the corner, when only the wall is in the way
		const Vector3 corner(-1, 0.9 + MARGIN, 3.7 - MARGIN);
		ZN_TEST_ASSERT(!climbs(corner, Vector3(0.1, 0, 1) * length));

		// Must be walking: no vertical motion, or down with ground below
		ZN_TEST_ASSERT(climbs(beside_step, Vector3(1, -1, 0) * length));
		ZN_TEST_ASSERT(!climbs(beside_step, Vector3(1, 0.01, 0) * length));
		ZN_TEST_ASSERT(climbs(beside_step + Vector3(0, 0.1, 0), Vector3(1, 0, 0) * length));
		ZN_TEST_ASSERT(!climbs(beside_step + Vector3(0, 0.1, 0), Vector3(1, -0.01, 0) * length));
		ZN_TEST_ASSERT(climbs(beside_step + Vector3(0, 0.9 * MARGIN, 0), Vector3(1, -0.01, 0) * length));
		ZN_TEST_ASSERT(!climbs(beside_step + Vector3(0, 1.1 * MARGIN, 0), Vector3(1, -0.01, 0) * length));
	}

	// No motion gives no motion
	walker.pos = beside_step;
	ZN_TEST_ASSERT(is_same(walker.get_motion(Vector3()), Vector3()));
	ZN_TEST_ASSERT(!walker.mover->has_stepped_up());

	// Too small to have a direction
	for (const Vector3 motion :
		 { Vector3(1.0e-25, 0, 0), Vector3(1.0e-25, 0, 1.0e-25), Vector3(1.0e-25, -1.0e-25, 0) }) {
		ZN_TEST_ASSERT(walker.get_motion(motion).length() < 0.00001);
		ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
	}

	// In a tilted terrain, rounding gives a motion straight down a tiny horizontal part. That is not walking.
	StepWalker tilted_walker(data, **mesher);
	RandomPCG rng;
	rng.seed(131183);
	for (unsigned int i = 0; i < 1000; ++i) {
		const Vector3 axis = Vector3(rng.randf() - 0.5, rng.randf() - 0.5, rng.randf() - 0.5).normalized();
		tilted_walker.to_world = Transform3D(Basis(axis, rng.randf() * 2.0 * math::PI<double>), Vector3());
		// Box of the same size on all sides, so it is about the same in the terrain
		tilted_walker.aabb = make_centered_aabb(Vector3(0.1, 0.1, 0.1));
		const Vector3 half_size = tilted_walker.to_world.affine_inverse().xform(tilted_walker.aabb).size * 0.5;
		const Vector3 local_pos(-half_size.x - MARGIN, half_size.y + MARGIN, 0.2);
		for (const bool falling_option : { false, true }) {
			tilted_walker.mover->set_falling_step_climbing_enabled(falling_option);
			tilted_walker.pos = tilted_walker.to_world.xform(local_pos + Vector3(0, falling_option ? 0.6 : 0.0, 0));
			const Vector3 result = tilted_walker.get_motion(tilted_walker.to_world.basis.xform(Vector3(0, -0.3, 0)));
			ZN_TEST_ASSERT(!tilted_walker.mover->has_stepped_up());
			const Vector3 local_result = tilted_walker.to_world.basis.inverse().xform(result);
			ZN_TEST_ASSERT(local_result.distance_to(Vector3(0, falling_option ? -0.3 : 0.0, 0)) < 0.0001);
		}
	}

	// A box that starts inside of something can still leave, and go up if it is in the ground
	walker.pos = Vector3(-3, 0.7, 0.2);
	for (const Vector3 motion : { Vector3(0.1, 0, 0), Vector3(0, 0.1, 0.1), Vector3(-0.1, -0.1, 0) }) {
		ZN_TEST_ASSERT(walker.get_motion(motion).distance_to(motion) < 0.0001);
		ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
	}
}

void test_box_mover_keeps_margin() {
	// Goes over something narrow and comes down right behind it, or beside it
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	add_box_model(**library, {}, 1);
	add_box_model(**library, { AABB(Vector3(0, 0, 0), Vector3(1, 1, 1)) }, 1);
	add_box_model(**library, { AABB(Vector3(0, 0, 0), Vector3(0.125, 0.25, 1)) }, 1);
	add_box_model(**library, { AABB(Vector3(0, 0, 0), Vector3(1, 0.25, 0.5)) }, 1);
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);

	const double half_width = 0.3;
	const Vector3 aabb_size(half_width * 2.0, 1.8, half_width * 2.0);
	const Vector3 start(-half_width - 0.1, 0.9 + MARGIN, 0.2);

	for (const bool beside : { false, true }) {
		VoxelData data;
		make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [beside](const Vector3i pos) {
			if (pos.y < 0) {
				return 1;
			}
			return pos.y == 0 && pos.x == 0 && (!beside || pos.z == 0) ? (beside ? 3 : 2) : 0;
		});
		// Distance to what it went over. Less than nothing means the box still stands on it.
		for (const double gap : { -0.01, 0.000002, 0.0001, 0.0005, 0.0009, 0.0011, 0.01 }) {
			StepWalker walker(data, **mesher);
			walker.aabb = make_centered_aabb(aabb_size);
			walker.pos = start;
			const Vector3 end = beside ? Vector3(0.3, start.y, 0.5 + half_width + gap)
									   : Vector3(0.125 + half_width + gap, start.y, start.z);
			const Vector3 result = walker.get_motion(Vector3(end.x - start.x, -0.01, end.z - start.z));
			ZN_TEST_ASSERT(walker.mover->has_stepped_up());
			const Vector3 result_end = start + result;
			if (gap < 0) {
				ZN_TEST_ASSERT(Math::abs(result.y - 0.25) < 0.00001);
				ZN_TEST_ASSERT(Vector2(result_end.x - end.x, result_end.z - end.z).length() < 0.00001);
			} else {
				ZN_TEST_ASSERT(Math::abs(result.y) < 0.00001);
				const double result_gap =
						(beside ? result_end.z - 0.5 : result_end.x - 0.125) - static_cast<double>(half_width);
				ZN_TEST_ASSERT(Math::abs(result_gap - math::max(gap, MARGIN)) < 0.00001);
			}
		}
	}

	// Axes are moved one after the other, so something can get beside the box, or below it, only after moving along the
	// axis on which the margin is needed
	VoxelData corner_data;
	make_step_world(corner_data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		return pos.x >= 0 && pos.z >= 0 && pos.y < 1 ? 1 : 0;
	});
	for (const double gap : { 0.000002, 0.0001, 0.0005, 0.0009, 0.0011, 0.01 }) {
		const double expected_gap = math::max(gap, MARGIN);
		StepWalker walker(corner_data, **mesher);
		walker.aabb = make_centered_aabb(aabb_size);

		// Passes beside the corner
		walker.pos = Vector3(-half_width - 0.2, 1.5, -half_width - 0.2);
		Vector3 result = walker.get_motion(Vector3(0.2 - gap, 0, 0.4));
		ZN_TEST_ASSERT(result.distance_to(Vector3(0.2 - expected_gap, 0, 0.4)) < 0.00001);

		// Passes over it
		walker.pos = Vector3(-half_width - 0.2, 1.0 + 0.9 + 0.1, 0.5);
		result = walker.get_motion(Vector3(0.4, gap - 0.1, 0));
		ZN_TEST_ASSERT(result.distance_to(Vector3(0.4, expected_gap - 0.1, 0)) < 0.00001);
	}
}

void test_box_mover_does_not_enter_walls() {
	// Walks into a step that can't be climbed, at 10 per second with 60 calls. Sometimes a motion ends closer than the
	// margin to the step, where rounding can put the box into it.
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();
	// The place matters too. At this one, the old code entered the step often.
	static constexpr int STEP_X = 9;
	VoxelData data;
	make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		return get_column_value(pos.x >= STEP_X ? 50 : 0, pos.y);
	});

	const Vector3 velocity(10, 0, 0);
	const double delta = 1.0 / 60.0;

	RandomPCG rng;
	rng.seed(131183);

	unsigned int old_enter_count = 0;
	unsigned int old_pass_count = 0;

	for (unsigned int i = 0; i < 3000; ++i) {
		// Ends close to the step after a few calls
		StepWalker walker(data, **mesher);
		walker.mover->set_step_climbing_enabled(false);
		// Rounding depends on the size
		const double half_width = 0.25 + 0.1 * rng.randf();
		walker.aabb = make_centered_aabb(Vector3(half_width * 2.0, 1.8, half_width * 2.0));
		const double end = STEP_X - half_width - (i % 2 == 0 ? 0.000001 : MARGIN) * rng.randf();
		walker.pos = round_to_32_bits(Vector3(end - velocity.x * delta * 3, 0.9 + MARGIN, 0.2));

		StepWalker old_walker = walker;
		bool old_entered = false;
		for (unsigned int j = 0; j < 8; ++j) {
			walker.walk(velocity, delta);
			ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);

			OldBoxMover old_mover;
			old_walker.apply(old_mover.get_motion(
					old_walker.pos,
					Vector3(velocity.x * delta, -0.005, 0),
					old_walker.aabb,
					data,
					Transform3D(),
					**mesher
			));
			old_entered = old_entered || old_walker.get_depth_inside() > 0.0;
		}
		ZN_TEST_ASSERT(Math::abs(walker.pos.x - (STEP_X - half_width - MARGIN)) < 0.00001);
		old_enter_count += old_entered ? 1 : 0;
		old_pass_count += old_walker.pos.x > STEP_X ? 1 : 0;
	}

	// Make sure the test covers that case
	print_line(format(
			"The old code entered the step {} times, and went on through it {} times", old_enter_count, old_pass_count
	));
	ZN_TEST_ASSERT(sizeof(real_t) == 8 || (old_enter_count > 100 && old_pass_count > 100));
}

namespace {

// Rooms, steps, ledges and ceilings of many heights
int get_random_world_value(const Vector3i pos, RandomPCG &rng) {
	static constexpr int GROUND_VALUES[] = { 10, 25, 40, 50, 50, 51, 100 };
	static constexpr int VALUES[] = { 10, 25, 50, 51, 75, 100, 100, 110, 130, 150, 175 };
	if (pos.y < 0) {
		return HUNDREDTHS;
	}
	if (pos.y == 0) {
		return rng.rand(3) == 0 ? GROUND_VALUES[rng.rand(7)] : 0;
	}
	return rng.rand(pos.y < 3 ? 14 : 20) == 0 ? VALUES[rng.rand(11)] : 0;
}

// Boxes walk, jump, fall and fly in random worlds
void test_random_worlds(const bool falling_option) {
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();
	const Vector3 sizes[] = {
		Vector3(0.6, 1.8, 0.6), Vector3(0.25, 0.25, 0.25), Vector3(1.5, 0.9, 1.5), Vector3(1, 1, 1), Vector3(3, 3, 3)
	};
	const double max_step_height = 0.5;

	unsigned int climb_count = 0;
	unsigned int falling_climb_count = 0;
	unsigned int compared_blocked_count = 0;
	unsigned int compared_falling_count = 0;
	MoveInfoStats info_stats;

	for (const uint64_t world_seed : { 1, 2, 3, 4, 5, 6 }) {
		RandomPCG rng;
		rng.seed(world_seed);
		VoxelData data;
		make_step_world(data, Box3i(-2, -1, -2, 4, 2, 4), [&rng](const Vector3i pos) {
			return get_random_world_value(pos, rng);
		});

		for (unsigned int box_index = 0; box_index < 60; ++box_index) {
			StepWalker walker(data, **mesher);
			walker.mover->set_falling_step_climbing_enabled(falling_option);
			walker.mover->set_max_step_height(max_step_height);
			walker.aabb = make_centered_aabb(sizes[rng.rand(5)]);

			const int rate = STEP_CALL_RATES[rng.rand(4)];
			const double delta = 1.0 / rate;
			Vector3 velocity;
			double vertical_speed = 0.0;
			bool flying = false;
			bool placed = false;

			for (unsigned int call_index = 0; call_index < 400; ++call_index) {
				if (!placed || Math::abs(walker.pos.x) > 28 || Math::abs(walker.pos.z) > 28) {
					do {
						// Some boxes touch voxels
						walker.pos = to_vec3(rand_vector3i(rng, -24 * 8, 24 * 8)) / 8.0;
						if (rng.rand(2) == 0) {
							walker.pos += Vector3(rng.randf(), rng.randf(), rng.randf());
						}
						walker.pos.y = walker.aabb.size.y * 0.5 + Math::abs(walker.pos.y) * 0.25;
						walker.pos = round_to_32_bits(walker.pos);
					} while (walker.get_depth_inside() > 0.0);
					placed = true;
				}
				if (rng.rand(30) == 0 || velocity == Vector3()) {
					const double speed = STEP_SPEEDS[rng.rand(5)];
					const double angle = rng.rand(3) == 0 ? rng.rand(4) * math::PI<double> * 0.5
														  : rng.randf() * 2.0 * math::PI<double>;
					velocity = Vector3(Math::cos(angle) * speed, 0, Math::sin(angle) * speed);
				}
				if (rng.rand(60) == 0) {
					flying = !flying;
				}
				const double space_below = walker.get_space_below();
				if (flying) {
					vertical_speed = rng.rand(3) == 0 ? rng.randf() - 0.5 : 0.0;
				} else if (space_below < 2 * MARGIN && rng.rand(20) == 0) {
					vertical_speed = 8.0 * rng.randf();
				} else {
					vertical_speed -= 20.0 * delta;
				}

				const Vector3 wanted = Vector3(velocity.x, vertical_speed, velocity.z) * delta;
				const Vector3 motion = walker.get_motion(wanted);
				const bool climbed = walker.mover->has_stepped_up();

				// The same with a report of what was touched
				const BoxMoveInfo info =
						walker.mover->move_box(walker.pos, wanted, walker.aabb, data, Transform3D(), **mesher);
				ZN_TEST_ASSERT(is_same(info.motion, motion));
				ZN_TEST_ASSERT(info.stepped_up == climbed && walker.mover->has_stepped_up() == climbed);
				ZN_TEST_ASSERT(info.area_loaded);
				check_move_info(
						info, data, **mesher, 0xffffffff, Transform3D(), walker.pos, wanted, walker.aabb, info_stats
				);
				if (!climbed) {
					ZN_TEST_ASSERT(info.climbed_height == 0);
				} else if (motion.y > 0) {
					ZN_TEST_ASSERT(Math::abs(info.climbed_height - motion.y) < 0.00001);
				} else {
					ZN_TEST_ASSERT(info.climbed_height >= 0);
					ZN_TEST_ASSERT(info.climbed_height <= max_step_height + MARGIN + 0.00002);
				}

				// Not moved farther than asked
				ZN_TEST_ASSERT(
						Vector2(motion.x, motion.z).length() <= Vector2(wanted.x, wanted.z).length() + 0.002 + 0.00001
				);
				ZN_TEST_ASSERT(motion.y >= math::min<double>(wanted.y, 0.0) - MARGIN - 0.00001);
				if (climbed) {
					ZN_TEST_ASSERT(motion.y <= max_step_height + MARGIN + 0.00002);
				} else {
					ZN_TEST_ASSERT(motion.y <= math::max<double>(wanted.y, 0.0) + MARGIN + 0.00001);
				}

				// `2 * MARGIN` is where ground begins, don't depend on rounding there
				const bool falling = wanted.y < 0 && space_below > 2 * MARGIN + 0.00001;
				if (falling) {
					ZN_TEST_ASSERT(motion.y <= 0);
					ZN_TEST_ASSERT(falling_option || !climbed);
				}

				OldBoxMover old_mover;
				old_mover.step_climbing_enabled = true;
				old_mover.max_step_height = max_step_height;
				const Vector3 old_motion =
						old_mover.get_motion(walker.pos, wanted, walker.aabb, data, Transform3D(), **mesher);
				if (!climbed && !old_mover.has_stepped_up) {
					ZN_TEST_ASSERT(is_same_within_margin(motion, old_motion, Basis(), 0.00001));
					compared_blocked_count += motion.is_equal_approx(wanted) ? 0 : 1;
					compared_falling_count += falling ? 1 : 0;
				}
				climb_count += climbed ? 1 : 0;
				falling_climb_count += climbed && falling ? 1 : 0;

				walker.apply(motion);
				ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
				if (motion.y > wanted.y || motion.y < wanted.y - 0.0001) {
					vertical_speed = 0.0;
				}
			}
		}
	}

	print_line(
			format("Random worlds: {} climbs, {} of them while falling, compared {} blocked and {} falling moves",
				   climb_count,
				   falling_climb_count,
				   compared_blocked_count,
				   compared_falling_count)
	);
	// Make sure the test covers all of this
	ZN_TEST_ASSERT(climb_count > 300);
	ZN_TEST_ASSERT(compared_blocked_count > 5000);
	ZN_TEST_ASSERT(compared_falling_count > 5000);
	ZN_TEST_ASSERT(falling_option ? falling_climb_count > 10 : falling_climb_count == 0);

	print_line(
			format("Reports: {} on ground, {} of them on several boxes, {} not, {} undecided, {} sides blocked",
				   info_stats.ground_count,
				   info_stats.shared_ground_count,
				   info_stats.no_ground_count,
				   info_stats.undecided_count,
				   info_stats.blocked_count)
	);
	ZN_TEST_ASSERT(info_stats.ground_count > 5000);
	ZN_TEST_ASSERT(info_stats.shared_ground_count > 1000);
	ZN_TEST_ASSERT(info_stats.no_ground_count > 5000);
	ZN_TEST_ASSERT(info_stats.undecided_count < 2000);
	ZN_TEST_ASSERT(info_stats.blocked_count > 5000);
}

} // namespace

void test_box_mover_random_worlds() {
	test_random_worlds(false);
}

void test_box_mover_random_worlds_falling_option() {
	test_random_worlds(true);
}

void test_box_mover_falling_onto_edges() {
	// A ledge next to a pit
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();
	VoxelData data;
	make_step_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		return get_column_value(pos.x >= 0 ? 200 : -500, pos.y);
	});
	const double ledge_top = 2.0;
	const double half_height = 0.9;

	StepWalker walker(data, **mesher);

	RandomPCG rng;
	rng.seed(131183);

	unsigned int land_count = 0;

	for (unsigned int i = 0; i < 5000; ++i) {
		const double speed = STEP_SPEEDS[i % 5];
		const double delta = 1.0 / STEP_CALL_RATES[(i / 5) % 4];
		const double fall = delta * rng.randf() * 20.0 + 0.0001;
		// From 0.5 falls above to 1.5 falls below
		double start = ledge_top + fall * (1.5 - 2.0 * rng.randf());
		if (i % 10 == 0) {
			// Touches the height of the ledge, or almost
			start = ledge_top + (i % 20 == 0 ? 0.0 : MARGIN * rng.randf());
		}
		walker.pos = round_to_32_bits(Vector3(-0.3 - MARGIN, start + half_height, 0.2));
		const double start_bottom = static_cast<double>(walker.pos.y) + static_cast<double>(walker.aabb.position.y);
		const double end_bottom = start_bottom - fall;
		const Vector3 motion(speed * delta, -fall, 0);

		walker.mover->set_falling_step_climbing_enabled(false);
		const Vector3 motion_without_option = walker.get_motion(motion);
		ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
		OldBoxMover old_mover;
		const Vector3 old_motion = old_mover.get_motion(walker.pos, motion, walker.aabb, data, Transform3D(), **mesher);
		ZN_TEST_ASSERT(is_same_within_margin(motion_without_option, old_motion, Basis(), 0.00001));

		walker.mover->set_falling_step_climbing_enabled(true);
		const Vector3 result = walker.get_motion(motion);
		ZN_TEST_ASSERT(result.y <= 0);

		// Leave out cases that depend on rounding
		const double rounding = 0.000001;
		const bool exact_start = start_bottom == ledge_top;
		if (Math::abs(end_bottom - ledge_top) > rounding && Math::abs(end_bottom + 0.5 - ledge_top) > 0.0001 &&
			(exact_start || Math::abs(start_bottom - ledge_top) > rounding)) {
			const bool lands = start_bottom >= ledge_top && end_bottom < ledge_top && end_bottom + 0.5 > ledge_top;
			ZN_TEST_ASSERT(walker.mover->has_stepped_up() == lands);
			if (lands) {
				++land_count;
				const double height = start_bottom + result.y - ledge_top;
				ZN_TEST_ASSERT(height >= 0 && height <= MARGIN + rounding);
				ZN_TEST_ASSERT(result.x >= motion.x - rounding && result.x > MARGIN * 1.4);
				ZN_TEST_ASSERT(result.x <= math::max<double>(motion.x, MARGIN * 1.5) + rounding);
			} else {
				ZN_TEST_ASSERT(is_same(result, motion_without_option));
			}
		}

		// It stays on the ledge
		const bool landed = walker.mover->has_stepped_up();
		walker.apply(result);
		ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
		if (landed) {
			walker.apply(walker.get_motion(Vector3(0, -0.1, 0)));
			ZN_TEST_ASSERT(Math::abs(walker.pos.y - half_height - ledge_top - MARGIN) < 0.00001);
		}
	}
	ZN_TEST_ASSERT(land_count > 1000);

	// Never gets on the ledge from below, however long it pushes against it
	for (const int rate : STEP_CALL_RATES) {
		walker.fall_speed = 0;
		walker.pos = Vector3(-0.3 - MARGIN, ledge_top + half_height - 0.01, 0.2);
		while (walker.pos.y > 0) {
			walker.walk(Vector3(3, 0, 0), 1.0 / rate);
			ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
		}
	}

	// Lands on the ground, then steps back onto the edge it passed
	VoxelData ground_data;
	make_step_world(ground_data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		return get_column_value(pos.x >= 0 ? 40 : 0, pos.y);
	});
	StepWalker ground_walker(ground_data, **mesher);
	ground_walker.pos = Vector3(-0.35, 0.45 + half_height, 0.2);
	const Vector3 motion(0.2, -2, 0);
	ZN_TEST_ASSERT(ground_walker.get_motion(motion).distance_to(Vector3(0.05 - MARGIN, -0.45 + MARGIN, 0)) < 0.0001);
	ground_walker.mover->set_falling_step_climbing_enabled(true);
	ZN_TEST_ASSERT(ground_walker.get_motion(motion).distance_to(Vector3(0.2, -0.05 + MARGIN, 0)) < 0.0001);
	ZN_TEST_ASSERT(ground_walker.mover->has_stepped_up());
	// Not if the edge is higher than where the fall began
	ground_walker.pos.y = 0.39 + half_height;
	ZN_TEST_ASSERT(ground_walker.get_motion(motion).x < 0.05);
	ZN_TEST_ASSERT(!ground_walker.mover->has_stepped_up());
}

void test_box_mover_far_from_origin() {
	const Ref<VoxelMesherBlocky> mesher = make_step_mesher();

	struct Place {
		// Voxel at the center of the world
		Vector3i center;
		Vector3 terrain_position;
	};
	const Place places[] = {
		{ Vector3i(), Vector3() },
		{ Vector3i(10000, 0, 0), Vector3() },
		{ Vector3i(-10000, 10000, 10000), Vector3() },
		{ Vector3i(16383, 16383, -16384), Vector3() },
		{ Vector3i(100000, 0, -100000), Vector3() },
		{ Vector3i(0, 100000, 0), Vector3() },
		{ Vector3i(-100000, -100000, 100000), Vector3() },
		// Moved terrains
		{ Vector3i(), Vector3(10000.3, 9000.7, -10000.1) },
		{ Vector3i(10000, -10000, 10000), Vector3(-9990.3, 9995.6, -5000.1) },
		{ Vector3i(5000, 5000, -5000), Vector3(5000.3, 4999.7, -4999.1) },
	};

	for (const Place &place : places) {
		// Ground, a wall on one side, and a step then a wall on the other side
		const Vector3i center_block = math::floordiv(place.center, BLOCK_SIZE);
		const Vector3i center = center_block * BLOCK_SIZE;
		VoxelData data;
		make_step_world(data, Box3i(center_block - Vector3i(1, 1, 1), Vector3i(2, 2, 2)), [&](const Vector3i pos) {
			const Vector3i p = pos - center;
			const int height = p.x >= 5 || p.x < -5 || p.z >= 5 || p.z < -5 ? 300 : (p.x >= 0 ? 50 : 0);
			return get_column_value(height, p.y);
		});

		StepWalker walker(data, **mesher);
		walker.store_32_bits = false;
		walker.to_world.origin = place.terrain_position;
		const Vector3 origin = to_vec3(center) + place.terrain_position;
		const Vector3 start = origin + Vector3(-2.5, 0.95, 0.2);
		walker.pos = start;
		ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);

		// Distance between two positions
		const double precision =
				0.0000001 * math::max(Math::abs(origin.x), math::max(Math::abs(origin.y), Math::abs(origin.z)));
		const double tolerance = 0.0001 + MARGIN + 3 * precision;

		// Rest
		const double delta = 1.0 / 60.0;
		for (unsigned int i = 0; i < 1000; ++i) {
			walker.walk(Vector3(), delta);
			ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
			ZN_TEST_ASSERT(i < 20 || Math::abs(walker.pos.y - origin.y - 0.9) < tolerance);
		}
		ZN_TEST_ASSERT(walker.pos.x == start.x && walker.pos.z == start.z);

		// Touch walls
		for (const Vector3 direction : { Vector3(-1, 0, 0), Vector3(0, 0, 1), Vector3(0, 0, -1), Vector3(-1, 0, 1) }) {
			for (unsigned int i = 0; i < 120; ++i) {
				walker.walk(direction * 10, delta);
				ZN_TEST_ASSERT(!walker.mover->has_stepped_up());
				ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
			}
			for (const unsigned int axis : { Vector3::AXIS_X, Vector3::AXIS_Z }) {
				if (direction[axis] != 0) {
					ZN_TEST_ASSERT(Math::abs(walker.pos[axis] - origin[axis] - direction[axis] * 4.7) < tolerance);
				}
			}
		}

		// Climb the step, up to the other wall
		unsigned int climb_count = 0;
		for (unsigned int i = 0; i < 120; ++i) {
			walker.walk(Vector3(10, 0, 0), delta);
			climb_count += walker.mover->has_stepped_up() ? 1 : 0;
			ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
		}
		ZN_TEST_ASSERT(climb_count == 1);
		ZN_TEST_ASSERT(Math::abs(walker.pos.x - origin.x - 4.7) < tolerance);
		ZN_TEST_ASSERT(Math::abs(walker.pos.y - origin.y - 1.4) < tolerance);
	}

	// Rounding depends on the size and the start, so try many against a wall
	RandomPCG rng;
	rng.seed(131183);
	for (const int wall_x : { 12000, 16000, 20000, 100000 }) {
		VoxelData data;
		make_step_world(data, Box3i(math::floordiv(wall_x, BLOCK_SIZE) - 1, -1, -1, 2, 2, 2), [&](const Vector3i pos) {
			return get_column_value(pos.x >= wall_x ? 200 : 0, pos.y);
		});
		for (unsigned int i = 0; i < 1000; ++i) {
			StepWalker walker(data, **mesher);
			const double half_width = 0.25 + 0.2 * rng.randf();
			walker.aabb = make_centered_aabb(Vector3(half_width * 2.0, 1.8, half_width * 2.0));
			if (i % 2 == 0) {
				// In a moved terrain, voxels are not at positions that can be represented
				walker.to_world.origin.x = rng.randf();
			}
			const double wall_position = wall_x + static_cast<double>(walker.to_world.origin.x);
			walker.pos = round_to_32_bits(Vector3(wall_position - 0.7 - 0.2 * rng.randf(), 0.9 + MARGIN, 0.2));
			for (unsigned int j = 0; j < 8; ++j) {
				walker.walk(Vector3(5, 0, 0), 1.0 / 60.0);
				ZN_TEST_ASSERT(walker.get_depth_inside() == 0.0);
			}
			ZN_TEST_ASSERT(Math::abs(walker.pos.x + half_width - wall_position) < MARGIN + 0.0000002 * wall_x);
		}
	}
}

namespace {

struct TestTerrain {
	Ref<VoxelMesher> mesher;
	Transform3D to_world;
};

// Terrains in which the same moves must have the same results
void get_test_terrains(StdVector<TestTerrain> &out_terrains) {
	Ref<VoxelMesherCubes> mesher_cubes;
	mesher_cubes.instantiate();
	const Ref<VoxelMesher> meshers[] = { make_blocky_mesher(false), mesher_cubes };

	const Basis turned(Vector3(0, 1, 0), math::PI<real_t> * 0.5);
	const Transform3D transforms[] = {
		Transform3D(),
		Transform3D(Basis(), Vector3(10.25, -20.3, 30.7)),
		Transform3D(Basis::from_scale(Vector3(2, 2, 2)), Vector3(1.1, 2.2, 3.3)),
		Transform3D(turned, Vector3(-3, 4, 5)),
		Transform3D(turned.scaled(Vector3(2, 2, 2)), Vector3(-3.3, 4.1, 5.7)),
		// The ground of this one is a wall in the world
		Transform3D(Basis(Vector3(1, 0, 0), math::PI<real_t> * 0.5), Vector3(-3, 4, 5)),
	};
	for (const Ref<VoxelMesher> &mesher : meshers) {
		for (const Transform3D &to_world : transforms) {
			out_terrains.push_back({ mesher, to_world });
		}
	}
}

// Makes a loaded world with the same values for both meshers
template <typename F>
void make_model_world(VoxelData &data, const Box3i block_box, F get_value) {
	data.set_bounds(Box3i(block_box.position * BLOCK_SIZE, block_box.size * BLOCK_SIZE));
	block_box.for_each_cell([&](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
		Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i rpos) {
			const uint32_t value = get_value(bpos * BLOCK_SIZE + rpos);
			voxels->set_voxel(value, rpos, VoxelBuffer::CHANNEL_TYPE);
			voxels->set_voxel(value, rpos, VoxelBuffer::CHANNEL_COLOR);
		});
		ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});
}

// Moves a box given in the space of the terrain. Checks everything that is known about any move.
BoxMoveInfo move_local_box(
		VoxelBoxMover &mover,
		const VoxelData &data,
		const TestTerrain &terrain,
		const Vector3 pos,
		const Vector3 motion,
		const Vector3 size
) {
	const Transform3D &to_world = terrain.to_world;
	const AABB aabb = Transform3D(to_world.basis, Vector3()).xform(make_centered_aabb(size));
	const Vector3 pos_world = to_world.xform(pos);
	const Vector3 motion_world = to_world.basis.xform(motion);

	const BoxMoveInfo info = mover.move_box(pos_world, motion_world, aabb, data, to_world, **terrain.mesher);
	const bool stepped_up = mover.has_stepped_up();
	ZN_TEST_ASSERT(info.stepped_up == stepped_up);
	ZN_TEST_ASSERT(
			is_same(info.motion, mover.get_motion(pos_world, motion_world, aabb, data, to_world, **terrain.mesher))
	);
	ZN_TEST_ASSERT(mover.has_stepped_up() == stepped_up);

	MoveInfoStats stats;
	check_move_info(
			info, data, **terrain.mesher, mover.get_collision_mask(), to_world, pos_world, motion_world, aabb, stats
	);
	return info;
}

bool is_near(const Vector3 a, const Vector3 b) {
	return a.distance_to(b) < 0.0001;
}

} // namespace

void test_box_mover_reports_ground() {
	VoxelData data;
	make_model_world(data, Box3i(-1, -1, -1, 3, 2, 3), [](const Vector3i pos) -> int {
		if (pos.y != 0 || pos.z < 0 || pos.z > 1) {
			return MODEL_AIR;
		}
		switch (pos.x) {
			// Next to each other, with the same height
			case 14:
			case 15:
				return MODEL_CUBE;
			// Touching at an edge
			case 17:
				return pos.z == 1 ? MODEL_CUBE : MODEL_AIR;
			case 18:
				return pos.z == 0 ? MODEL_CUBE : MODEL_AIR;
			default:
				break;
		}
		if (pos.z == 1) {
			return MODEL_AIR;
		}
		switch (pos.x) {
			case 0:
			case 8:
			case 9:
			case 11:
				return MODEL_CUBE;
			case 2:
			case 12:
				return MODEL_BOTTOM_HALF;
			case 4:
				return MODEL_TOP_HALF;
			case 6:
				return MODEL_STAIRS;
			default:
				return MODEL_AIR;
		}
	});

	struct Case {
		// Where the middle of the box falls down
		Vector2 pos;
		Vector3i voxel;
		Vector3 ground_position;
		// Also with a mesher that makes every voxel a full block
		bool with_cubes;
	};

	const Case cases[] = {
		// Middle of a full block
		{ Vector2(0.5, 0.5), Vector3i(0, 0, 0), Vector3(0.5, 1, 0.5), true },
		{ Vector2(0.3, 0.6), Vector3i(0, 0, 0), Vector3(0.3, 1, 0.6), true },
		// Only a side or a corner is on the block
		{ Vector2(1.2, 0.5), Vector3i(0, 0, 0), Vector3(1, 1, 0.5), true },
		{ Vector2(1.25, 1.28), Vector3i(0, 0, 0), Vector3(1, 1, 1), true },
		{ Vector2(-0.25, -0.28), Vector3i(0, 0, 0), Vector3(0, 1, 0), true },
		// Bottom half, top half
		{ Vector2(2.5, 0.4), Vector3i(2, 0, 0), Vector3(2.5, 0.5, 0.4), false },
		{ Vector2(4.6, 0.4), Vector3i(4, 0, 0), Vector3(4.6, 1, 0.4), false },
		// Both parts of a model with two boxes. Only the end of the box is on the upper one in the second case.
		{ Vector2(6.8, 0.4), Vector3i(6, 0, 0), Vector3(6.8, 1, 0.4), false },
		{ Vector2(6.3, 0.4), Vector3i(6, 0, 0), Vector3(6.5, 1, 0.4), false },
		{ Vector2(6.1, 0.4), Vector3i(6, 0, 0), Vector3(6.1, 0.5, 0.4), false },
		// On two blocks, nearer to one of them
		{ Vector2(8.9, 0.5), Vector3i(8, 0, 0), Vector3(8.9, 1, 0.5), true },
		{ Vector2(9.1, 0.5), Vector3i(9, 0, 0), Vector3(9.1, 1, 0.5), true },
		// In the middle of two blocks
		{ Vector2(9, 0.5), Vector3i(8, 0, 0), Vector3(9, 1, 0.5), true },
		// The higher one of two blocks carries the box, even if its middle is over the lower one
		{ Vector2(12.2, 0.5), Vector3i(11, 0, 0), Vector3(12, 1, 0.5), false },
		{ Vector2(12.4, 0.5), Vector3i(12, 0, 0), Vector3(12.4, 0.5, 0.5), false },
		// In the middle of four blocks, then nearer to each of them
		{ Vector2(15, 1), Vector3i(14, 0, 0), Vector3(15, 1, 1), true },
		{ Vector2(14.9, 0.9), Vector3i(14, 0, 0), Vector3(14.9, 1, 0.9), true },
		{ Vector2(15.1, 0.9), Vector3i(15, 0, 0), Vector3(15.1, 1, 0.9), true },
		{ Vector2(14.9, 1.1), Vector3i(14, 0, 1), Vector3(14.9, 1, 1.1), true },
		{ Vector2(15.1, 1.1), Vector3i(15, 0, 1), Vector3(15.1, 1, 1.1), true },
		// Z comes before X
		{ Vector2(15.1, 1), Vector3i(15, 0, 0), Vector3(15.1, 1, 1), true },
		{ Vector2(15, 1.1), Vector3i(14, 0, 1), Vector3(15, 1, 1.1), true },
		{ Vector2(18, 1), Vector3i(18, 0, 0), Vector3(18, 1, 1), true },
	};

	StdVector<TestTerrain> terrains;
	get_test_terrains(terrains);
	Ref<VoxelBoxMover> mover;
	mover.instantiate();
	const Vector3 size(0.6, 1.8, 0.6);

	for (const TestTerrain &terrain : terrains) {
		const bool is_cubes = Object::cast_to<VoxelMesherCubes>(*terrain.mesher) != nullptr;
		for (const Case &c : cases) {
			if (is_cubes && !c.with_cubes) {
				continue;
			}
			const Vector3 ground_position = terrain.to_world.xform(c.ground_position);
			const double standing_y = c.ground_position.y + MARGIN + size.y * 0.5;

			const auto check = [&](const double y, const Vector3 motion) {
				const BoxMoveInfo info =
						move_local_box(**mover, data, terrain, Vector3(c.pos.x, y, c.pos.y), motion, size);
				ZN_TEST_ASSERT(info.on_ground);
				ZN_TEST_ASSERT(info.area_loaded);
				ZN_TEST_ASSERT(info.ground_voxel == c.voxel);
				ZN_TEST_ASSERT(is_near(info.ground_position, ground_position));
				ZN_TEST_ASSERT(info.climbed_height == 0);
			};
			// Lands, stands with gravity, stands without a motion, and stands closer or farther than the margin
			check(standing_y + 1.0, Vector3(0, -3, 0));
			check(standing_y, Vector3(0, -0.01, 0));
			check(standing_y, Vector3());
			check(standing_y - MARGIN * 0.5, Vector3(0, -0.01, 0));
			check(standing_y + MARGIN * 0.8, Vector3());

			// Not close enough
			const BoxMoveInfo info = move_local_box(
					**mover, data, terrain, Vector3(c.pos.x, standing_y + MARGIN * 1.2, c.pos.y), Vector3(), size
			);
			ZN_TEST_ASSERT(!info.on_ground);
		}

		// Next to a block, but not on it
		const BoxMoveInfo info = move_local_box(
				**mover, data, terrain, Vector3(1.3 + MARGIN, 1.0 + MARGIN + 0.9, 0.5), Vector3(0, -0.01, 0), size
		);
		ZN_TEST_ASSERT(!info.on_ground && info.blocked_sides == 0);
	}

	// Far away, positions are less precise and the margin is larger
	const Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(false);
	const AABB aabb = make_centered_aabb(size);
	const Transform3D far_transform(Basis(), Vector3(100000, 100000, -100000));
	for (const Case &c : cases) {
		const Vector3 start = far_transform.xform(Vector3(c.pos.x, 3, c.pos.y));
		if (static_cast<double>(start.x) - 100000 != static_cast<double>(c.pos.x) && c.pos.x > 8) {
			// Rounding can put it nearer to another block
			continue;
		}
		const Vector3 fall(0, -3, 0);
		const BoxMoveInfo info = mover->move_box(start, fall, aabb, data, far_transform, **mesher);
		ZN_TEST_ASSERT(info.on_ground && info.ground_voxel == c.voxel);
		ZN_TEST_ASSERT(info.ground_position.distance_to(far_transform.xform(c.ground_position)) < 0.02);
		// Also from where it is after the move, with a rounded position
		const Vector3 landed_pos = round_to_32_bits(start + info.motion);
		const BoxMoveInfo info2 = mover->move_box(landed_pos, Vector3(0, -0.1, 0), aabb, data, far_transform, **mesher);
		ZN_TEST_ASSERT(info2.on_ground && info2.ground_voxel == c.voxel);
	}
}

void test_box_mover_reports_sides() {
	typedef VoxelBoxMoveResult Result;

	// A room with a low passage, and a step to climb
	VoxelData data;
	make_model_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) -> int {
		const bool in_room = pos.y >= 0 && pos.y < 5 && pos.x >= -4 && pos.x < 4 && pos.z >= -4 && pos.z < 4;
		const bool is_step = pos.z == -4 && pos.y == 0 && pos.x >= 1;
		const bool is_passage_ceiling = pos.z == 3 && pos.y == 2 && pos.x >= -2 && pos.x < 0;
		return !in_room || is_step || is_passage_ceiling ? MODEL_CUBE : MODEL_AIR;
	});

	StdVector<TestTerrain> terrains;
	get_test_terrains(terrains);
	const Vector3 size(0.6, 1.8, 0.6);
	const double ground_y = 0.9 + MARGIN;
	const Vector3 gravity(0, -0.1, 0);

	for (const TestTerrain &terrain : terrains) {
		const double scale = terrain.to_world.basis.get_scale().y;
		Ref<VoxelBoxMover> mover;
		mover.instantiate();
		mover->set_max_step_height(1.0);

		const auto check = [&](const Vector3 pos,
							   const Vector3 motion,
							   const Vector3 expected_motion,
							   const uint8_t expected_sides,
							   const bool expected_on_ground,
							   const double expected_climbed_height) {
			const BoxMoveInfo info = move_local_box(**mover, data, terrain, pos, motion, size);
			ZN_TEST_ASSERT(is_near(info.motion, terrain.to_world.basis.xform(expected_motion)));
			ZN_TEST_ASSERT(info.blocked_sides == expected_sides);
			ZN_TEST_ASSERT(info.on_ground == expected_on_ground);
			ZN_TEST_ASSERT(Math::abs(info.climbed_height - expected_climbed_height * scale) < 0.0001);
			ZN_TEST_ASSERT(info.stepped_up == (expected_climbed_height > 0));
			ZN_TEST_ASSERT(info.area_loaded);
		};

		const Vector3 on_ground(0.5, ground_y, 0.5);
		const Vector3 in_air(0.5, 2.5, 0.5);
		// How far the box can go to the walls
		const double to_positive = 4 - 0.5 - 0.3 - MARGIN;
		const double to_negative = 4 + 0.5 - 0.3 - MARGIN;

		// Climbing only makes a difference at the step
		for (const bool climbing : { false, true }) {
			mover->set_step_climbing_enabled(climbing);

			// Nothing in the way
			check(in_air, Vector3(0.1, -0.2, 0.3), Vector3(0.1, -0.2, 0.3), 0, false, 0);
			check(in_air, Vector3(), Vector3(), 0, false, 0);
			// Walks, with and without gravity
			check(on_ground, Vector3(0.1, 0, 0.3), Vector3(0.1, 0, 0.3), 0, true, 0);
			check(on_ground, Vector3(0.1, 0, 0.3) + gravity, Vector3(0.1, 0, 0.3), Result::SIDE_NEGATIVE_Y, true, 0);

			// Each wall
			check(on_ground, Vector3(5, 0, 0), Vector3(to_positive, 0, 0), Result::SIDE_POSITIVE_X, true, 0);
			check(on_ground, Vector3(-5, 0, 0), Vector3(-to_negative, 0, 0), Result::SIDE_NEGATIVE_X, true, 0);
			check(in_air, Vector3(0, 0, 5), Vector3(0, 0, to_positive), Result::SIDE_POSITIVE_Z, false, 0);
			check(in_air, Vector3(0, 0, -5), Vector3(0, 0, -to_negative), Result::SIDE_NEGATIVE_Z, false, 0);

			// A corner
			check(in_air,
				  Vector3(-5, 0, 5),
				  Vector3(-to_negative, 0, to_positive),
				  Result::SIDE_NEGATIVE_X | Result::SIDE_POSITIVE_Z,
				  false,
				  0);
			check(on_ground,
				  Vector3(-5, -0.1, 0.2),
				  Vector3(-to_negative, 0, 0.2),
				  Result::SIDE_NEGATIVE_X | Result::SIDE_NEGATIVE_Y,
				  true,
				  0);

			// Lands
			check(in_air, Vector3(0, -3, 0), Vector3(0, -2.5 + ground_y, 0), Result::SIDE_NEGATIVE_Y, true, 0);

			// Jumps, also slowly, so it is still close to the ground
			check(on_ground, Vector3(0.1, 0.2, 0), Vector3(0.1, 0.2, 0), 0, false, 0);
			check(on_ground, Vector3(0.1, MARGIN * 0.5, 0), Vector3(0.1, MARGIN * 0.5, 0), 0, false, 0);

			// Hits the ceiling
			const double to_ceiling = 5 - 2.5 - 0.9 - MARGIN;
			check(in_air, Vector3(0, 3, 0), Vector3(0, to_ceiling, 0), Result::SIDE_POSITIVE_Y, false, 0);

			// Slides along a wall, pushing against it, and then only falling beside it
			const Vector3 at_wall = in_air + Vector3(to_positive, 0, 0);
			check(at_wall, Vector3(0.1, -0.2, 0.3), Vector3(0, -0.2, 0.3), Result::SIDE_POSITIVE_X, false, 0);
			check(at_wall, Vector3(0, -0.2, 0), Vector3(0, -0.2, 0), 0, false, 0);
			check(at_wall, Vector3(-0.1, -0.2, 0), Vector3(-0.1, -0.2, 0), 0, false, 0);

			// Exactly along a wall in world space. In turned terrains, rounding makes it push against the wall a tiny
			// bit.
			for (const Vector3 along_wall : { Vector3(0, 0, 0.3), Vector3(0, 0, -0.3) }) {
				const Transform3D &to_world = terrain.to_world;
				const BoxMoveInfo info = mover->move_box(
						to_world.xform(at_wall + Vector3(MARGIN * 0.1, 0, 0)),
						to_world.basis.xform(along_wall).snapped(Vector3(0.1, 0.1, 0.1)),
						Transform3D(to_world.basis, Vector3()).xform(make_centered_aabb(size)),
						data,
						to_world,
						**terrain.mesher
				);
				ZN_TEST_ASSERT(info.blocked_sides == 0);
			}
		}

		// Climbs. The step was not in the way then.
		const Vector3 at_step(1 - 0.3 - MARGIN, ground_y, -3.5);
		const Vector3 at_step_motion = Vector3(0.5, 0, 0) + gravity;
		check(at_step, at_step_motion, Vector3(0.5, 1, 0), Result::SIDE_NEGATIVE_Y, true, 1);
		check(at_step, Vector3(0.5, 0, 0), Vector3(0.5, 1, 0), 0, true, 1);
		// The wall behind it was
		check(at_step, Vector3(5, 0, 0), Vector3(3, 1, 0), Result::SIDE_POSITIVE_X, true, 1);
		// Along another wall
		check(at_step + Vector3(0, 0, -0.2 + MARGIN),
			  Vector3(0.5, 0, -0.5),
			  Vector3(0.5, 1, 0),
			  Result::SIDE_NEGATIVE_Z,
			  true,
			  1);

		mover->set_step_climbing_enabled(false);
		check(at_step, at_step_motion, Vector3(), Result::SIDE_POSITIVE_X | Result::SIDE_NEGATIVE_Y, true, 0);

		// Steps onto the edge while falling. The height is that above where the fall would have ended.
		mover->set_step_climbing_enabled(true);
		mover->set_falling_step_climbing_enabled(true);
		check(at_step + Vector3(0, 1.1, 0),
			  Vector3(0.5, -0.4, 0),
			  Vector3(0.5, -0.1, 0),
			  Result::SIDE_NEGATIVE_Y,
			  true,
			  0.3);

		// Jumps in a passage that is hardly higher than the box: it can't leave the ground
		const Vector3 tall_size(0.6, 2 - 2 * MARGIN, 0.6);
		const BoxMoveInfo passage_info =
				move_local_box(**mover, data, terrain, Vector3(-1, 1, 3.5), Vector3(0.1, 0.2, 0), tall_size);
		ZN_TEST_ASSERT(passage_info.blocked_sides == Result::SIDE_POSITIVE_Y);
		ZN_TEST_ASSERT(passage_info.on_ground);

		// Almost touches the ceiling of the passage, so it goes down up to the margin, which brings it close enough to
		// the ground
		mover->set_step_climbing_enabled(false);
		const Vector3 lower_size(0.6, 2 - 2.8 * MARGIN, 0.6);
		const BoxMoveInfo lowered_info = move_local_box(
				**mover,
				data,
				terrain,
				Vector3(-1, 2 - 0.1 * MARGIN - lower_size.y * 0.5, 3.5),
				Vector3(0, 0.2, 0),
				lower_size
		);
		ZN_TEST_ASSERT(Math::abs(lowered_info.motion.length() - 0.9 * MARGIN * scale) < 0.00001);
		ZN_TEST_ASSERT(lowered_info.on_ground);
	}
}

void test_box_mover_reports_loaded_area() {
	const real_t inf = std::numeric_limits<real_t>::infinity();
	const real_t nan = std::numeric_limits<real_t>::quiet_NaN();

	StdVector<TestTerrain> terrains;
	get_test_terrains(terrains);
	// In this one, air is solid
	const Ref<VoxelMesher> solid_mesher = make_blocky_mesher(true);
	terrains.push_back({ solid_mesher, Transform3D() });
	const Vector3 size(0.6, 1.8, 0.6);

	for (const TestTerrain &terrain : terrains) {
		Ref<VoxelBoxMover> mover;
		mover.instantiate();

		const auto is_loaded = [&](const VoxelData &data, const Vector3 pos, const Vector3 motion) {
			return move_local_box(**mover, data, terrain, pos, motion, size).area_loaded;
		};

		// The block at the origin, and those beside it towards negative coordinates, are loaded and empty
		VoxelData data;
		data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
		Box3i(-1, 0, -1, 2, 1, 2).for_each_cell([&data](const Vector3i bpos) {
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
			ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
		});

		for (const bool climbing : { false, true }) {
			mover->set_step_climbing_enabled(climbing);
			ZN_TEST_ASSERT(is_loaded(data, Vector3(8, 8, 8), Vector3(0.1, -0.1, 0.1)));
			// Across blocks that are loaded
			ZN_TEST_ASSERT(is_loaded(data, Vector3(1, 8, 1), Vector3(-5, 0, -5)));
			// Above, and stopped by nothing: what is not loaded counts as air
			ZN_TEST_ASSERT(is_loaded(data, Vector3(8, 1, 8), Vector3(0, -0.05, 0)));
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(8, 1, 8), Vector3(0, -0.2, 0)));
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(8, 0.9 + MARGIN, 8), Vector3(0.1, 0, 0)));
			const BoxMoveInfo info = move_local_box(**mover, data, terrain, Vector3(8, 1, 8), Vector3(0, -3, 0), size);
			ZN_TEST_ASSERT(!info.area_loaded);
			ZN_TEST_ASSERT(terrain.mesher == solid_mesher || (!info.on_ground && info.blocked_sides == 0));
			// Beside
			ZN_TEST_ASSERT(is_loaded(data, Vector3(15.5, 8, 8), Vector3(0.1, 0, 0)));
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(15.5, 8, 8), Vector3(0.3, 0, 0)));
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(8, 8, -15.5), Vector3(0, 0, -0.3)));
			// Inside
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(24, 8, 8), Vector3()));

			// Outside of the bounds, there is nothing to load
			ZN_TEST_ASSERT(is_loaded(data, Vector3(40, 8, 8), Vector3(0.1, -0.1, 0.1)));
			ZN_TEST_ASSERT(is_loaded(data, Vector3(8, -100, 8), Vector3(0, -10, 0)));
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(40, 8, 8), Vector3(-10, 0, 0)));
			// Voxels are read in several parts, and only the first one touches a block that is not loaded
			ZN_TEST_ASSERT(!is_loaded(data, Vector3(8, 8, -60), Vector3(0, 0, 68)));

			// Far too large to search. That is only fine if all of it is outside of the bounds.
			for (const real_t v : { inf, -inf, nan, real_t(1e12) }) {
				for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
					Vector3 vec(0.1, 0.2, 0.3);
					vec[axis] = v;
					const AABB aabb = make_centered_aabb(size);
					const Transform3D &to_world = terrain.to_world;
					const BoxMoveInfo far_infos[] = {
						// Entirely far away
						mover->move_box(vec, Vector3(0, -1, 0), aabb, data, to_world, **terrain.mesher),
						mover->move_box(Vector3(), vec, AABB(vec, size), data, to_world, **terrain.mesher),
						// From the terrain to far away
						mover->move_box(Vector3(), vec, aabb, data, to_world, **terrain.mesher),
						mover->move_box(Vector3(), Vector3(), AABB(Vector3(), vec), data, to_world, **terrain.mesher),
					};
					for (unsigned int i = 0; i < 4; ++i) {
						const BoxMoveInfo &far_info = far_infos[i];
						ZN_TEST_ASSERT(far_info.area_loaded == (Math::is_finite(v) && i < 2));
						ZN_TEST_ASSERT(!far_info.on_ground);
						ZN_TEST_ASSERT(far_info.blocked_sides == 0 && far_info.climbed_height == 0);
						ZN_TEST_ASSERT(far_info.ground_position == Vector3() && far_info.ground_voxel == Vector3i());
					}
				}
			}
		}

		// Without streaming, all is loaded at once
		data.set_streaming_enabled(false);
		data.set_full_load_completed(false);
		ZN_TEST_ASSERT(!is_loaded(data, Vector3(8, 8, 8), Vector3(0.1, -0.1, 0.1)));
		ZN_TEST_ASSERT(is_loaded(data, Vector3(40, 8, 8), Vector3(0.1, -0.1, 0.1)));
		ZN_TEST_ASSERT(!is_loaded(data, Vector3(33, 8, 8), Vector3(-2, 0, 0)));
		data.set_full_load_completed(true);
		ZN_TEST_ASSERT(is_loaded(data, Vector3(8, 8, 8), Vector3(0.1, -0.1, 0.1)));
		ZN_TEST_ASSERT(is_loaded(data, Vector3(24, 8, 8), Vector3(0.1, -0.1, 0.1)));
	}
}

namespace {

struct BoxBatchInput {
	PackedVector3Array positions;
	PackedVector3Array motions;
	// Two per box
	PackedVector3Array boxes;

	void add(const Vector3 pos, const Vector3 motion, const AABB aabb) {
		positions.push_back(pos);
		motions.push_back(motion);
		boxes.push_back(aabb.position);
		boxes.push_back(aabb.size);
	}

	int64_t size() const {
		return positions.size();
	}
};

// How many boxes had each flag
struct BatchStats {
	unsigned int flag_counts[32] = {};
	unsigned int box_count = 0;

	unsigned int get(const VoxelBoxMoveBatch::Flags flag) const {
		unsigned int i = 0;
		while ((1 << i) != static_cast<int>(flag)) {
			++i;
		}
		return flag_counts[i];
	}
};

void check_batch_size(const VoxelBoxMoveBatch &batch, const int64_t box_count) {
	const VoxelBoxMoveBatch::Arrays &arrays = batch.arrays;
	ZN_TEST_ASSERT(arrays.motions.size() == box_count);
	ZN_TEST_ASSERT(arrays.flags.size() == box_count);
	ZN_TEST_ASSERT(arrays.climbed_heights.size() == box_count);
	ZN_TEST_ASSERT(arrays.ground_voxels.size() == box_count * 3);
	ZN_TEST_ASSERT(arrays.ground_positions.size() == box_count);
}

// Every value must be exactly that of `move_box` for each box alone. If `same_box` is true, all boxes have the size of
// the first one. `mover` must have done the call that filled the batch.
void check_batch(
		VoxelBoxMover &mover,
		const VoxelBoxMoveBatch &batch,
		const BoxBatchInput &input,
		const bool same_box,
		const VoxelData &data,
		const Transform3D &to_world,
		const VoxelMesher &mesher,
		BatchStats *stats = nullptr
) {
	check_batch_size(batch, input.size());
	const VoxelBoxMoveBatch::Arrays &arrays = batch.arrays;

	const bool batch_stepped_up = mover.has_stepped_up();
	bool any_stepped_up = false;

	for (int64_t i = 0; i < input.size(); ++i) {
		const int64_t box_index = same_box ? 0 : i;
		const AABB aabb(input.boxes[box_index * 2], input.boxes[box_index * 2 + 1]);
		const BoxMoveInfo info = mover.move_box(input.positions[i], input.motions[i], aabb, data, to_world, mesher);
		any_stepped_up = any_stepped_up || info.stepped_up;

		const int32_t flags = arrays.flags[i];
		const auto has_flag = [flags](const VoxelBoxMoveBatch::Flags flag) { //
			return (flags & flag) != 0;
		};
		ZN_TEST_ASSERT(is_same(arrays.motions[i], info.motion));
		ZN_TEST_ASSERT(has_flag(VoxelBoxMoveBatch::FLAG_ON_GROUND) == info.on_ground);
		ZN_TEST_ASSERT(has_flag(VoxelBoxMoveBatch::FLAG_CLIMBED) == info.stepped_up);
		ZN_TEST_ASSERT(has_flag(VoxelBoxMoveBatch::FLAG_AREA_LOADED) == info.area_loaded);
		const bool on_ceiling = (info.blocked_sides & VoxelBoxMoveResult::SIDE_POSITIVE_Y) != 0;
		ZN_TEST_ASSERT(has_flag(VoxelBoxMoveBatch::FLAG_ON_CEILING) == on_ceiling);
		// The sides are the lowest 6 bits, and there are no flags other than these
		ZN_TEST_ASSERT((flags & 63) == info.blocked_sides);
		ZN_TEST_ASSERT(flags >= 0 && flags < 1024);
		ZN_TEST_ASSERT(arrays.climbed_heights[i] == static_cast<float>(info.climbed_height));
		const Vector3i ground_voxel(
				arrays.ground_voxels[i * 3], arrays.ground_voxels[i * 3 + 1], arrays.ground_voxels[i * 3 + 2]
		);
		ZN_TEST_ASSERT(ground_voxel == info.ground_voxel);
		ZN_TEST_ASSERT(is_same(arrays.ground_positions[i], info.ground_position));

		if (stats != nullptr) {
			++stats->box_count;
			for (unsigned int bit = 0; bit < 32; ++bit) {
				stats->flag_counts[bit] += (static_cast<uint32_t>(flags) >> bit) & 1;
			}
		}
	}
	ZN_TEST_ASSERT(batch_stepped_up == any_stepped_up);
}

// Flat ground with a wall and a step, in the space of the terrain
void make_batch_test_world(VoxelData &data) {
	make_model_world(data, Box3i(-1, -1, -1, 2, 2, 2), [](const Vector3i pos) {
		const bool solid = pos.y < 0 || (pos.x == 5 && pos.y < 4) || (pos.x == -5 && pos.y == 0);
		return static_cast<uint32_t>(solid ? MODEL_CUBE : MODEL_AIR);
	});
}

// Boxes that are in the air, on the ground, at a wall or at a step
BoxBatchInput make_batch_input(const unsigned int count, const unsigned int first = 0) {
	const Vector3 positions[] = {
		Vector3(0, 8, 0), Vector3(1, 0.901, 2), Vector3(4.6, 0.901, 0), Vector3(-3.6, 0.901, 1)
	};
	const Vector3 motions[] = {
		Vector3(0.1, -0.2, 0), Vector3(0, -0.2, 0.1), Vector3(0.3, -0.2, 0), Vector3(-0.3, -0.2, 0)
	};
	BoxBatchInput input;
	for (unsigned int i = first; i < first + count; ++i) {
		const Vector3 size(0.6f - 0.001f * (i % 100), 1.8, 0.6);
		input.add(positions[i % 4] + Vector3(0, 0, 0.01f * (i % 200)), motions[i % 4], make_centered_aabb(size));
	}
	return input;
}

struct BatchPointers {
	const Vector3 *motions;
	const int32_t *flags;
	const float *climbed_heights;
	const int32_t *ground_voxels;
	const Vector3 *ground_positions;

	explicit BatchPointers(const VoxelBoxMoveBatch &batch) :
			motions(batch.arrays.motions.ptr()),
			flags(batch.arrays.flags.ptr()),
			climbed_heights(batch.arrays.climbed_heights.ptr()),
			ground_voxels(batch.arrays.ground_voxels.ptr()),
			ground_positions(batch.arrays.ground_positions.ptr()) {}

	bool operator==(const BatchPointers &other) const {
		return motions == other.motions && flags == other.flags && climbed_heights == other.climbed_heights &&
				ground_voxels == other.ground_voxels && ground_positions == other.ground_positions;
	}
};

} // namespace

void test_box_mover_batch_same_results() {
	const Box3i bounds = Box3i::from_min_max(Vector3i(-40, -20, -38), Vector3i(41, 25, 40));
	static constexpr unsigned int BOX_COUNT = 200;

	Ref<VoxelMesherCubes> mesher_cubes;
	mesher_cubes.instantiate();
	const Ref<VoxelMesher> meshers[] = { make_blocky_mesher(false), mesher_cubes };

	const Basis turned(Vector3(0, 1, 0), math::PI<real_t> * 0.5);
	const Transform3D transforms[] = {
		Transform3D(),
		Transform3D(Basis(), Vector3(10.25, -20.3, 30.7)),
		Transform3D(turned.scaled(Vector3(2, 2, 2)), Vector3(-3.3, 4.1, 5.7)),
	};

	const real_t infinity = std::numeric_limits<real_t>::infinity();
	const real_t nan_value = std::numeric_limits<real_t>::quiet_NaN();
	const Vector3 bad_vectors[] = {
		Vector3(nan_value, 1, 1), Vector3(1, -infinity, 1), Vector3(1, 1, 1.0e30), Vector3(3.0e9, 1, 1)
	};

	RandomPCG rng;
	rng.seed(131183);

	VoxelData data;
	data.set_bounds(bounds);
	add_random_world(data, rng);

	Ref<VoxelBoxMoveBatch> batch;
	batch.instantiate();
	Ref<VoxelBoxMoveBatch> other_batch;
	other_batch.instantiate();
	BatchStats stats;

	for (const Ref<VoxelMesher> &mesher : meshers) {
		for (const Transform3D &to_world : transforms) {
			for (const bool climbing : { false, true }) {
				for (const bool falling_option : { false, true }) {
					Ref<VoxelBoxMover> mover;
					mover.instantiate();
					mover->set_step_climbing_enabled(climbing);
					mover->set_falling_step_climbing_enabled(falling_option);
					mover->set_max_step_height(1.0);

					// The first boxes are random, the last ones can't be moved
					BoxBatchInput input;
					for (unsigned int i = 0; i < BOX_COUNT; ++i) {
						const Vector3 pos(80 * rng.randf() - 40, 8 * rng.randf() - 1, 80 * rng.randf() - 40);
						Vector3 motion =
								(Vector3(rng.randf(), rng.randf(), rng.randf()) - Vector3(0.5, 0.7, 0.5)) * 1.5;
						const Vector3 size(0.2f + rng.randf() * 2, 0.2f + rng.randf() * 2, 0.2f + rng.randf() * 2);
						// Not always around the position
						const Vector3 offset = Vector3(rng.randf(), rng.randf(), rng.randf()) * -size;
						const AABB aabb = Transform3D(to_world.basis, Vector3()).xform(AABB(offset, size));
						Vector3 pos_world = to_world.xform(pos);
						if (i % 2 == 0) {
							// Walks on the ground
							const Vector3 fall = to_world.basis.xform(Vector3(0, -5, 0));
							pos_world += mover->get_motion(pos_world, fall, aabb, data, to_world, **mesher);
							motion.y = -0.1;
						}
						input.add(pos_world, to_world.basis.xform(motion), aabb);
					}
					mover->move_boxes(input.positions, input.motions, input.boxes, data, to_world, **mesher, **batch);
					check_batch(**mover, **batch, input, false, data, to_world, **mesher, &stats);

					// One size for all
					BoxBatchInput repeated = input;
					PackedVector3Array one_box;
					one_box.push_back(input.boxes[0]);
					one_box.push_back(input.boxes[1]);
					for (int64_t i = 0; i < repeated.boxes.size(); ++i) {
						repeated.boxes.set(i, one_box[i % 2]);
					}
					mover->move_boxes(input.positions, input.motions, one_box, data, to_world, **mesher, **batch);
					check_batch(**mover, **batch, input, true, data, to_world, **mesher);
					mover->move_boxes(
							repeated.positions,
							repeated.motions,
							repeated.boxes,
							data,
							to_world,
							**mesher,
							**other_batch
					);
					ZN_TEST_ASSERT(batch->arrays.motions == other_batch->arrays.motions);
					ZN_TEST_ASSERT(batch->arrays.flags == other_batch->arrays.flags);
					ZN_TEST_ASSERT(batch->arrays.climbed_heights == other_batch->arrays.climbed_heights);
					ZN_TEST_ASSERT(batch->arrays.ground_voxels == other_batch->arrays.ground_voxels);
					ZN_TEST_ASSERT(batch->arrays.ground_positions == other_batch->arrays.ground_positions);

					// Boxes with bad numbers don't matter to the others
					for (const Vector3 bad : bad_vectors) {
						const int64_t i = rng.rand(BOX_COUNT / 2) * 2;
						input.positions.set(i, bad);
						input.motions.set(i + 1, bad);
						input.boxes.set(rng.rand(BOX_COUNT * 2), bad);
					}
					mover->move_boxes(input.positions, input.motions, input.boxes, data, to_world, **mesher, **batch);
					check_batch(**mover, **batch, input, false, data, to_world, **mesher);
				}
			}
		}
	}

	// Make sure the test covers everything
	for (unsigned int bit = 0; bit < 10; ++bit) {
		const unsigned int count = stats.flag_counts[bit];
		ZN_TEST_ASSERT(count > 20 && count < stats.box_count - 20);
	}
}

void test_box_mover_batch_box_count() {
	VoxelData data;
	make_batch_test_world(data);
	const Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(false);
	Ref<VoxelBoxMover> mover;
	mover.instantiate();
	mover->set_step_climbing_enabled(true);
	mover->set_max_step_height(1.0);
	Ref<VoxelBoxMoveBatch> batch;
	batch.instantiate();
	check_batch_size(**batch, 0);

	const auto move = [&](const BoxBatchInput &input) {
		mover->move_boxes(input.positions, input.motions, input.boxes, data, Transform3D(), **mesher, **batch);
	};

	unsigned int first = 0;
	BatchStats stats;
	for (const unsigned int count : { 0, 1, 5, 200, 3, 4, 0, 0, 7, 1, 2 }) {
		// Other boxes each time, so nothing of the last call can be right by chance
		const BoxBatchInput input = make_batch_input(count, first);
		first += count + 1;
		move(input);
		check_batch(**mover, **batch, input, false, data, Transform3D(), **mesher, &stats);
	}
	ZN_TEST_ASSERT(stats.get(VoxelBoxMoveBatch::FLAG_ON_GROUND) > 50);
	ZN_TEST_ASSERT(stats.get(VoxelBoxMoveBatch::FLAG_CLIMBED) > 50);
	ZN_TEST_ASSERT(stats.get(VoxelBoxMoveBatch::FLAG_BLOCKED_POSITIVE_X) > 50);

	const BoxBatchInput input = make_batch_input(4);
	const BoxBatchInput no_input;

	// No boxes, but a size for all of them
	move(input);
	mover->move_boxes(
			no_input.positions, no_input.motions, make_batch_input(1).boxes, data, Transform3D(), **mesher, **batch
	);
	check_batch_size(**batch, 0);
	ZN_TEST_ASSERT(!mover->has_stepped_up());

	// Arrays that don't fit together
	const auto check_error = [&](const BoxBatchInput &bad_input) {
		// Works after each error
		move(input);
		check_batch(**mover, **batch, input, false, data, Transform3D(), **mesher);
		move(input);
		ZN_TEST_ASSERT(mover->has_stepped_up());

		move(bad_input);
		check_batch_size(**batch, 0);
		ZN_TEST_ASSERT(!mover->has_stepped_up());
	};
	for (const unsigned int count : { 0, 1, 3, 5, 8 }) {
		BoxBatchInput bad_input = input;
		bad_input.motions = make_batch_input(count).motions;
		check_error(bad_input);
		bad_input = input;
		bad_input.positions = make_batch_input(count).positions;
		check_error(bad_input);
	}
	for (const unsigned int count : { 0, 1, 3, 4, 6, 7, 9, 10, 16 }) {
		BoxBatchInput bad_input = input;
		bad_input.boxes.resize(count);
		check_error(bad_input);
	}
	{
		// No boxes, but sizes for some
		BoxBatchInput bad_input;
		bad_input.boxes = input.boxes;
		check_error(bad_input);
		bad_input.boxes.resize(1);
		check_error(bad_input);
	}
	move(input);
	check_batch(**mover, **batch, input, false, data, Transform3D(), **mesher);
}

void test_box_mover_batch_keeps_arrays() {
	VoxelData data;
	make_batch_test_world(data);
	const Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(false);
	Ref<VoxelBoxMover> mover;
	mover.instantiate();
	mover->set_step_climbing_enabled(true);
	mover->set_max_step_height(1.0);
	Ref<VoxelBoxMoveBatch> batch;
	batch.instantiate();

	const auto move = [&](const BoxBatchInput &input) {
		mover->move_boxes(input.positions, input.motions, input.boxes, data, Transform3D(), **mesher, **batch);
	};

	const BoxBatchInput input1 = make_batch_input(200);
	const BoxBatchInput input2 = make_batch_input(200, 1);

	// Nothing is allocated
	move(input1);
	const BatchPointers pointers(**batch);
	const size_t capacity = VoxelBoxMover::testing_get_buffers_capacity();
	for (unsigned int i = 0; i < 100; ++i) {
		move(i % 2 == 0 ? input2 : input1);
		ZN_TEST_ASSERT(BatchPointers(**batch) == pointers);
		ZN_TEST_ASSERT(VoxelBoxMover::testing_get_buffers_capacity() == capacity);
	}
	check_batch(**mover, **batch, input1, false, data, Transform3D(), **mesher);

	// Arrays that something else holds don't change
	{
		const VoxelBoxMoveBatch::Arrays held = batch->arrays;
		VoxelBoxMoveBatch::Arrays expected = held;
		// Makes copies
		expected.motions.ptrw();
		expected.flags.ptrw();
		expected.climbed_heights.ptrw();
		expected.ground_voxels.ptrw();
		expected.ground_positions.ptrw();

		move(input2);
		check_batch(**mover, **batch, input2, false, data, Transform3D(), **mesher);
		const BatchPointers new_pointers(**batch);
		ZN_TEST_ASSERT(new_pointers.motions != held.motions.ptr());
		ZN_TEST_ASSERT(new_pointers.flags != held.flags.ptr());
		ZN_TEST_ASSERT(new_pointers.climbed_heights != held.climbed_heights.ptr());
		ZN_TEST_ASSERT(new_pointers.ground_voxels != held.ground_voxels.ptr());
		ZN_TEST_ASSERT(new_pointers.ground_positions != held.ground_positions.ptr());
		ZN_TEST_ASSERT(held.motions == expected.motions);
		ZN_TEST_ASSERT(held.flags == expected.flags);
		ZN_TEST_ASSERT(held.climbed_heights == expected.climbed_heights);
		ZN_TEST_ASSERT(held.ground_voxels == expected.ground_voxels);
		ZN_TEST_ASSERT(held.ground_positions == expected.ground_positions);

		// It only copies once
		move(input1);
		ZN_TEST_ASSERT(BatchPointers(**batch) == new_pointers);
	}

	// Results of the batch can be the input of the next call
	const VoxelBoxMoveBatch::Arrays results = batch->arrays;
	const BoxBatchInput input3 = { input1.positions, batch->arrays.motions, input1.boxes };
	mover->move_boxes(input1.positions, batch->arrays.motions, input1.boxes, data, Transform3D(), **mesher, **batch);
	check_batch(**mover, **batch, input3, false, data, Transform3D(), **mesher);
	ZN_TEST_ASSERT(results.motions == input3.motions);
	const BoxBatchInput input4 = { batch->arrays.ground_positions, batch->arrays.motions, input1.boxes };
	mover->move_boxes(
			batch->arrays.ground_positions, batch->arrays.motions, input1.boxes, data, Transform3D(), **mesher, **batch
	);
	check_batch(**mover, **batch, input4, false, data, Transform3D(), **mesher);
}

void test_box_mover_batch_nested_in_generator() {
	// A generator that runs while boxes are moved can use the same mover and batch
	struct Context {
		VoxelData nested_data;
		Ref<VoxelMesherBlocky> mesher;
		Ref<VoxelBoxMover> mover;
		Ref<VoxelBoxMoveBatch> batch;
		BoxBatchInput nested_input;
		VoxelBoxMoveBatch::Arrays held;

		static void run(void *userdata) {
			Context &ctx = *static_cast<Context *>(userdata);
			// There are no incomplete results
			check_batch_size(**ctx.batch, 0);
			ctx.mover->move_boxes(
					ctx.nested_input.positions,
					ctx.nested_input.motions,
					ctx.nested_input.boxes,
					ctx.nested_data,
					Transform3D(),
					**ctx.mesher,
					**ctx.batch
			);
			ctx.check_nested();
			ctx.held = ctx.batch->arrays;
		}

		void check_nested() {
			check_batch(**mover, **batch, nested_input, false, nested_data, Transform3D(), **mesher);
		}
	};

	Context context;
	make_batch_test_world(context.nested_data);
	context.mesher = make_blocky_mesher(false);
	context.mover.instantiate();
	context.batch.instantiate();
	context.nested_input = make_batch_input(5);

	VoxelData data;
	data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	data.set_streaming_enabled(false);
	data.set_full_load_completed(true);
	Ref<PositionGenerator> generator(memnew(PositionGenerator));
	generator->userdata = &context;
	data.set_generator(generator);

	const BoxBatchInput input = make_batch_input(20);
	const auto move = [&]() {
		context.mover->move_boxes(
				input.positions, input.motions, input.boxes, data, Transform3D(), **context.mesher, **context.batch
		);
	};
	move();
	generator->on_first_use = Context::run;
	move();
	ZN_TEST_ASSERT(generator->on_first_use == nullptr);
	check_batch(**context.mover, **context.batch, input, false, data, Transform3D(), **context.mesher);

	// What the nested call got did not change
	ZN_TEST_ASSERT(context.held.motions.size() == 5);
	context.batch->arrays = context.held;
	context.mover->move_box(Vector3(), Vector3(), AABB(), context.nested_data, Transform3D(), **context.mesher);
	context.check_nested();
}

namespace {

// Counts how many moves are done per millisecond. Returns the median of several runs.
template <typename F>
double measure_moves_per_ms(const StdVector<Vector3> &positions, F move) {
	static constexpr unsigned int SAMPLES = 15;
	static constexpr uint64_t SAMPLE_TIME_US = 20'000;

	StdVector<double> samples;
	unsigned int position_index = 0;
	for (unsigned int i = 0; i < SAMPLES; ++i) {
		unsigned int count = 0;
		uint64_t elapsed = 0;
		ProfilingClock clock;
		while (elapsed < SAMPLE_TIME_US) {
			for (unsigned int j = 0; j < 64; ++j) {
				move(positions[position_index]);
				position_index = (position_index + 1) % positions.size();
			}
			count += 64;
			elapsed = clock.get_elapsed_microseconds();
		}
		samples.push_back(1000.0 * count / elapsed);
	}
	std::sort(samples.begin(), samples.end());
	return samples[samples.size() / 2];
}

} // namespace

void test_box_mover_bench() {
	// Hilly ground made of cubes and half blocks. Nothing else uses the terrain.
	VoxelData data;
	data.set_bounds(Box3i(-64, -32, -64, 128, 64, 128));
	const auto get_ground_height = [](const int x, const int z) {
		return static_cast<int>(Math::floor(4.0 * Math::sin(x * 0.11) + 4.0 * Math::sin(z * 0.07)));
	};
	data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
		const Vector3i origin = bpos * BLOCK_SIZE;
		Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i rpos) {
			const Vector3i pos = origin + rpos;
			const int height = get_ground_height(pos.x, pos.z);
			if (pos.y < height) {
				voxels->set_voxel(MODEL_CUBE, rpos, VoxelBuffer::CHANNEL_TYPE);
			} else if (pos.y == height && (pos.x + pos.z) % 7 == 0) {
				voxels->set_voxel(MODEL_BOTTOM_HALF, rpos, VoxelBuffer::CHANNEL_TYPE);
			}
		});
		voxels->compress_uniform_channels();
		ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});

	const Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(false);

	Ref<VoxelBoxMover> mover;
	mover.instantiate();
	mover->set_step_climbing_enabled(true);
	OldBoxMover old_mover;
	old_mover.step_climbing_enabled = true;

	const Vector3 motion(0.08, -0.1, 0.05);

	// The first one includes boxes that walk against something, some of which climb
	enum State { WALKING, WALKING_WITHOUT_STEPS, IN_THE_AIR, STATE_COUNT };
	const char *state_names[STATE_COUNT] = { "walking", "walking without steps", "in the air" };

	for (const Vector3 size : { Vector3(0.6, 1.8, 0.6), Vector3(3, 3, 3) }) {
		const AABB aabb = make_centered_aabb(size);

		for (int state = 0; state < STATE_COUNT; ++state) {
			RandomPCG rng;
			rng.seed(131183);
			StdVector<Vector3> positions;
			while (positions.size() < 1024) {
				Vector3 pos(100.f * (rng.randf() - 0.5f), 25, 100.f * (rng.randf() - 0.5f));
				if (state != IN_THE_AIR) {
					// Put it on the ground
					pos += old_mover.get_motion(pos, Vector3(0, -50, 0), aabb, data, Transform3D(), **mesher);
				}
				if (state == WALKING_WITHOUT_STEPS) {
					const Vector3 result = old_mover.get_motion(pos, motion, aabb, data, Transform3D(), **mesher);
					if (old_mover.has_stepped_up || result.x != motion.x || result.z != motion.z) {
						continue;
					}
				}
				positions.push_back(pos);
			}

			Vector3 sum;
			const double old_speed = measure_moves_per_ms(positions, [&](const Vector3 pos) {
				sum += old_mover.get_motion(pos, motion, aabb, data, Transform3D(), **mesher);
			});
			const double new_speed = measure_moves_per_ms(positions, [&](const Vector3 pos) {
				sum += mover->get_motion(pos, motion, aabb, data, Transform3D(), **mesher);
			});
			const double report_speed = measure_moves_per_ms(positions, [&](const Vector3 pos) {
				const BoxMoveInfo info = mover->move_box(pos, motion, aabb, data, Transform3D(), **mesher);
				sum += info.motion + info.ground_position;
			});
			// Uses the results, so the calls can't be optimized out
			ZN_TEST_ASSERT(sum.is_finite());

			print_line(
					format("Box {}, {}: old {} moves/ms, new {} moves/ms, with report {} moves/ms",
						   size.y == 3 ? "3 x 3 x 3" : "0.6 x 1.8 x 0.6",
						   state_names[state],
						   static_cast<int>(old_speed),
						   static_cast<int>(new_speed),
						   static_cast<int>(report_speed))
			);
		}
	}
}

} // namespace zylann::voxel::tests
