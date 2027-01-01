#include "test_path_steps.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_box_mover.h"
#include "../../terrain/pathfinding/path_steps.h"
#include "../../terrain/pathfinding/path_voxel_reader.h"
#include "../../terrain/pathfinding/path_voxels_cache.h"
#include "../../terrain/pathfinding/voxel_path_table.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <cmath>
#include <limits>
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
			std::shared_ptr<VoxelBuffer> edited_voxels = make_block(VoxelBuffer::DEPTH_8_BIT, channel);
			ZN_TEST_ASSERT(edited_data.try_set_block(Vector3i(), VoxelDataBlock(edited_voxels, 0)));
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
		static void shrink_bounds(VoxelData &data) {
			data.set_bounds(Box3i(-32, -32, -32, 40, 64, 64));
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

			// Bounds that get smaller while a block is read
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(0, 1, 0), VoxelDataBlock(0)));
			generator->on_block = L::shrink_bounds;
			ZN_TEST_ASSERT(
					reader.read_voxel(Vector3i(7, 16, 0)) == math::min(get_generated_value(Vector3i(7, 16, 0)), 100u)
			);
			ZN_TEST_ASSERT(reader.read_voxel(Vector3i(8, 16, 0)) == reader.get_missing_index());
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

namespace {

// In units of `PathVoxels`. The reference has its own definitions, it shares nothing with the tested code.
constexpr int UNIT = 4096;
constexpr int GROUND_OVERLAP = 42;
// With less than that, a moved box surely falls
constexpr int HANGING_OVERLAP = 40;
constexpr int SLIDE = 410;
// Shapes of models are multiples of that
constexpr int SHAPE_GRID = UNIT / 16;

struct TestBox {
	// In voxels
	float min[3];
	float max[3];
};

struct TestVoxel {
	VoxelPathTable::Kind kind = VoxelPathTable::KIND_AUTO;
	StdVector<TestBox> boxes;
	int group = 0;
	float cost = 1;
	float nearby_cost = 0;
};

enum TestVoxelID { //
	AIR,
	CUBE,
	BOTTOM_HALF,
	TOP_HALF,
	STAIRS_NX,
	STAIRS_PX,
	STAIRS_NZ,
	STAIRS_PZ,
	WALL_X,
	WALL_Z,
	LADDER,
	WATER,
	CLOSED,
	FORBIDDEN,
	CARPET,
	POST,
	SHELF,
	REFUSED_CUBE,
	REFUSED_PLANT,
	BUSH,
	FAST_HALF,
	LADDER_WITH_BOX,
	FORBIDDEN_CUBE,
	TEST_VOXEL_COUNT,
	// Not in random worlds
	SHELF_NX = TEST_VOXEL_COUNT,
	SHELF_PX,
	SHELF_NZ,
	SHELF_CORNER,
	SHELF_OFF_GRID,
	SHELF_LOW,
	LOW_ROOM,
	LOW_ROOM_SIDE,
	BLOCK_BEHIND_GAP,
	ALL_TEST_VOXEL_COUNT
};

constexpr int REFUSED_GROUP = 5;
constexpr int EXPENSIVE_GROUP = 6;

StdVector<TestVoxel> make_test_voxels() {
	StdVector<TestVoxel> v;
	v.resize(ALL_TEST_VOXEL_COUNT);
	const TestBox half{ { 0, 0, 0 }, { 1, 0.5, 1 } };
	v[CUBE].boxes = { { { 0, 0, 0 }, { 1, 1, 1 } } };
	v[BOTTOM_HALF].boxes = { half };
	v[TOP_HALF].boxes = { { { 0, 0.5, 0 }, { 1, 1, 1 } } };
	v[STAIRS_NX].boxes = { half, { { 0, 0.5, 0 }, { 0.5, 1, 1 } } };
	v[STAIRS_PX].boxes = { half, { { 0.5, 0.5, 0 }, { 1, 1, 1 } } };
	v[STAIRS_NZ].boxes = { half, { { 0, 0.5, 0 }, { 1, 1, 0.5 } } };
	v[STAIRS_PZ].boxes = { half, { { 0, 0.5, 0.5 }, { 1, 1, 1 } } };
	v[WALL_X].boxes = { { { 0, 0, 0.4375 }, { 1, 1, 0.5625 } } };
	v[WALL_Z].boxes = { { { 0.875, 0, 0 }, { 1, 1, 1 } } };
	v[LADDER].kind = VoxelPathTable::KIND_CLIMBABLE;
	v[LADDER].cost = 2.5;
	v[WATER].kind = VoxelPathTable::KIND_LIQUID;
	v[WATER].cost = 1.7f;
	// They have no collision boxes, so the box mover would fall through if the search relied on them
	v[CLOSED].kind = VoxelPathTable::KIND_CLOSED;
	v[FORBIDDEN].kind = VoxelPathTable::KIND_FORBIDDEN;
	v[FORBIDDEN].nearby_cost = 7.25;
	v[CARPET].boxes = { { { 0, 0, 0 }, { 1, 0.0625, 1 } } };
	v[CARPET].cost = 0.5;
	v[POST].boxes = { { { 0.375, 0, 0.375 }, { 0.625, 0.75, 0.625 } } };
	v[SHELF].boxes = { { { 0, 0.3125, 0.5 }, { 1, 0.4375, 1 } } };
	v[SHELF].cost = 3;
	v[SHELF].nearby_cost = 0.333f;
	v[REFUSED_CUBE].boxes = v[CUBE].boxes;
	v[REFUSED_CUBE].group = REFUSED_GROUP;
	v[REFUSED_PLANT].group = REFUSED_GROUP;
	v[BUSH].group = EXPENSIVE_GROUP;
	v[BUSH].cost = 0.3f;
	v[FAST_HALF].boxes = { half };
	v[FAST_HALF].cost = 0.15f;
	v[LADDER_WITH_BOX].kind = VoxelPathTable::KIND_CLIMBABLE;
	v[LADDER_WITH_BOX].boxes = { { { 0, 0, 0 }, { 0.125, 1, 1 } } };
	v[FORBIDDEN_CUBE].kind = VoxelPathTable::KIND_FORBIDDEN;
	v[FORBIDDEN_CUBE].boxes = v[CUBE].boxes;
	v[SHELF_NX].boxes = { { { 0, 0.3125, 0 }, { 0.5, 0.4375, 1 } } };
	v[SHELF_PX].boxes = { { { 0.5, 0.3125, 0 }, { 1, 0.4375, 1 } } };
	v[SHELF_NZ].boxes = { { { 0, 0.3125, 0 }, { 1, 0.4375, 0.5 } } };
	v[SHELF_CORNER].boxes = { { { 0.5, 0.3125, 0.5 }, { 1, 0.4375, 1 } } };
	// A bit larger than `SHELF`, but the same in whole units
	v[SHELF_OFF_GRID].boxes = { { { 0, 0.3125, 0.49988f }, { 1, 0.4375, 1 } } };
	v[SHELF_LOW].boxes = { { { 0, 0, 0.5 }, { 1, 0.5, 1 } } };
	v[LOW_ROOM].boxes = { half, { { 0, 0.875, 0 }, { 1, 0.9375, 0.875 } } };
	v[LOW_ROOM_SIDE].boxes = { half, { { 0, 0.875, 0 }, { 0.5, 0.9375, 0.875 } } };
	v[BLOCK_BEHIND_GAP].boxes = { { { 0, 0, 0 }, { 1, 1, 0.9375 } } };
	return v;
}

struct TestLibrary {
	StdVector<TestVoxel> voxels = make_test_voxels();
	Ref<VoxelMesherBlocky> mesher;
	std::shared_ptr<const PathVoxels> path_voxels;

	TestLibrary() {
		Ref<VoxelBlockyLibrary> library;
		library.instantiate();
		Ref<VoxelPathTable> table;
		table.instantiate();
		for (unsigned int id = 0; id < voxels.size(); ++id) {
			const TestVoxel &voxel = voxels[id];
			StdVector<AABB> aabbs;
			for (const TestBox &box : voxel.boxes) {
				const Vector3 min(box.min[0], box.min[1], box.min[2]);
				aabbs.push_back(AABB(min, Vector3(box.max[0], box.max[1], box.max[2]) - min));
			}
			Ref<VoxelBlockyModelEmpty> model;
			model.instantiate();
			model->set_collision_aabbs(to_span(aabbs));
			library->add_model(model);
			table->set_voxel_kind(id, voxel.kind);
			table->set_voxel_group(id, voxel.group);
			table->set_voxel_cost(id, voxel.cost);
			table->set_voxel_nearby_cost(id, voxel.nearby_cost);
		}
		library->bake();
		mesher.instantiate();
		mesher->set_library(library);
		PathVoxelsCache cache;
		path_voxels = cache.get(mesher.ptr(), table->get_shared_settings());
		ZN_TEST_ASSERT(path_voxels != nullptr);
	}
};

// Voxels around the origin, or around `offset` in the terrain. Everything in loaded blocks that is not set is air.
struct TestWorld {
	static constexpr int MISSING = -1;

	const TestLibrary &library;
	VoxelData data;
	// What is searched
	const Box3i box = Box3i(Vector3i(-7, -5, -7), Vector3i(14, 10, 14));
	// Multiple of the size of blocks
	const Vector3i offset;
	StdVector<int> ids;

	TestWorld(const TestLibrary &p_library, const Vector3i p_offset = Vector3i()) :
			library(p_library), offset(p_offset) {
		data.set_bounds(Box3i(offset - Vector3iUtil::create(32), Vector3iUtil::create(64)));
		data.set_streaming_enabled(true);
		ids.resize(Vector3iUtil::get_volume_u64(box.size), AIR);
	}

	void set_id(const Vector3i pos, const int id) {
		ids[Vector3iUtil::get_zxy_index(pos - box.position, box.size)] = id;
	}

	// Creates the blocks, except one that stays missing
	void load(const Vector3i missing_block, const VoxelBuffer::Depth depth) {
		data.get_bounds().downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
			if (bpos - data.voxel_to_block(offset) == missing_block) {
				return;
			}
			std::shared_ptr<VoxelBuffer> voxels = make_block(depth, VoxelBuffer::CHANNEL_TYPE);
			const Vector3i origin = bpos * BLOCK_SIZE - offset;
			Box3i(origin, Vector3iUtil::create(BLOCK_SIZE)).clipped(box).for_each_cell([&](const Vector3i pos) {
				voxels->set_voxel(
						ids[Vector3iUtil::get_zxy_index(pos - box.position, box.size)],
						pos - origin,
						VoxelBuffer::CHANNEL_TYPE
				);
			});
			ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
		});
		box.for_each_cell([&](const Vector3i pos) {
			if (data.voxel_to_block(pos) == missing_block || !data.get_bounds().contains(pos + offset)) {
				set_id(pos, MISSING);
			}
		});
	}

	int get_id(const Vector3i pos) const {
		if (box.contains(pos)) {
			return ids[Vector3iUtil::get_zxy_index(pos - box.position, box.size)];
		}
		return data.get_bounds().contains(pos + offset) && data.has_block(data.voxel_to_block(pos + offset), 0)
				? AIR
				: MISSING;
	}
};

struct ReferenceStep {
	Vector3i position;
	int height = 0;
	int holds = 0;
	int action = 0;
	bool passes_closed = false;
	uint32_t cost = 0;
};

// Slow and simple. Moves the agent in small parts, and looks at every box each time.
class Reference {
public:
	// A box in the world
	struct Box {
		int64_t min[3];
		int64_t max[3];
		bool solid = false;
		bool carries = false;
		// Voxels as a whole
		bool untouchable = false;
		bool refused = false;
		bool liquid = false;
		bool closed = false;
	};

	// Position of a body, in halves of a unit, because a box that is just touched does not count
	struct Body {
		int64_t x;
		int64_t z;
	};

	Reference(const TestWorld &p_world, const PathAgent &p_agent) :
			world(p_world),
			agent(p_agent),
			width(2 * static_cast<int>(std::lround(p_agent.width * UNIT / 2))),
			height(static_cast<int>(std::lround(p_agent.height * UNIT))),
			max_step_up(static_cast<int>(std::lround(p_agent.max_step_up * UNIT))),
			max_drop(static_cast<int>(std::lround(p_agent.max_drop * UNIT))),
			// Of the rounded width, or a tiny bit more than a whole number would need one more
			columns((width + UNIT - 1) / UNIT) {}

	bool is_refused(const int id) const {
		return id != TestWorld::MISSING &&
				(get_voxel(id).kind == VoxelPathTable::KIND_FORBIDDEN ||
				 (agent.refused_groups & (1u << get_voxel(id).group)) != 0);
	}

	bool is_climbable(const int id) const {
		return id != TestWorld::MISSING && !is_refused(id) && agent.can_climb &&
				get_voxel(id).kind == VoxelPathTable::KIND_CLIMBABLE;
	}

	// Agents don't swim there, whether they can touch what is above or not
	bool is_below_surface(const Vector3i pos) const {
		const int id_above = world.get_id(pos + Vector3i(0, 1, 0));
		return id_above != TestWorld::MISSING && get_voxel(id_above).kind == VoxelPathTable::KIND_LIQUID;
	}

	bool is_liquid(const int id) const {
		return id != TestWorld::MISSING && !is_refused(id) && get_voxel(id).kind == VoxelPathTable::KIND_LIQUID;
	}

	const TestVoxel &get_voxel(const int id) const {
		return world.library.voxels[id];
	}

	// Collects everything around a cell
	void look_around(const Vector3i cell) {
		boxes.clear();
		const int up = static_cast<int>(std::ceil(agent.height + math::max(agent.max_step_up, 1.f))) + 1;
		const int down = static_cast<int>(std::ceil(agent.max_drop)) + 2;
		Vector3i pos;
		for (pos.y = cell.y - down; pos.y <= cell.y + up; ++pos.y) {
			for (pos.z = cell.z - 1; pos.z <= cell.z + columns; ++pos.z) {
				for (pos.x = cell.x - 1; pos.x <= cell.x + columns; ++pos.x) {
					add_voxel(pos);
				}
			}
		}
	}

	void add_voxel(const Vector3i pos) {
		const int id = world.get_id(pos);
		Box cube;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			cube.min[axis] = static_cast<int64_t>(pos[axis]) * UNIT;
			cube.max[axis] = cube.min[axis] + UNIT;
		}
		if (id == TestWorld::MISSING) {
			cube.solid = true;
			boxes.push_back(cube);
			return;
		}
		const TestVoxel &voxel = get_voxel(id);
		if (is_refused(id)) {
			cube.untouchable = true;
			cube.refused = true;
			boxes.push_back(cube);
			return;
		}
		if (voxel.kind == VoxelPathTable::KIND_CLOSED) {
			cube.closed = agent.can_pass_closed;
			cube.solid = !cube.closed;
			boxes.push_back(cube);
			return;
		}
		if (voxel.kind == VoxelPathTable::KIND_LIQUID) {
			cube.untouchable = !agent.can_swim || is_below_surface(pos);
			cube.liquid = agent.can_swim;
			boxes.push_back(cube);
		}
		for (const TestBox &shape : voxel.boxes) {
			Box box;
			for (unsigned int axis = 0; axis < 3; ++axis) {
				box.min[axis] = static_cast<int64_t>(pos[axis]) * UNIT + std::lround(shape.min[axis] * UNIT);
				box.max[axis] = static_cast<int64_t>(pos[axis]) * UNIT + std::lround(shape.max[axis] * UNIT);
			}
			box.solid = true;
			box.carries = true;
			boxes.push_back(box);
		}
	}

	Body get_body(const Vector3i cell) const {
		const int64_t gap = columns * UNIT - width;
		return { static_cast<int64_t>(cell.x) * 2 * UNIT + gap, static_cast<int64_t>(cell.z) * 2 * UNIT + gap };
	}

	// Along the axis where it is smaller, in halves of a unit
	int64_t get_overlap(const Body body, const Box &box) const {
		const int64_t x = math::min(body.x + 2 * width, 2 * box.max[0]) - math::max(body.x, 2 * box.min[0]);
		const int64_t z = math::min(body.z + 2 * width, 2 * box.max[2]) - math::max(body.z, 2 * box.min[2]);
		return math::min(x, z);
	}

	// 0: beside each other, 1: touching, 2: enough to carry
	int get_contact(const Body body, const Box &box) const {
		const int64_t overlap = get_overlap(body, box);
		if (overlap <= 0) {
			return 0;
		}
		return overlap >= 2 * GROUND_OVERLAP ? 2 : 1;
	}

	static int get_layer(const int64_t y) {
		return static_cast<int>(math::floordiv(y, static_cast<int64_t>(UNIT)));
	}

	// Voxels that can't be touched, from the feet to the top of the head
	bool may_touch(const Box &box, const int64_t feet, const int64_t top) const {
		if (box.min[1] >= top) {
			return true;
		}
		if (box.refused && box.max[1] >= feet) {
			return false;
		}
		if (box.untouchable && box.max[1] > feet) {
			return false;
		}
		return !(box.liquid && get_layer(box.min[1]) > get_layer(feet));
	}

	bool fits(const Body body, const int64_t feet, const int64_t top) const {
		for (const Box &box : boxes) {
			if (get_contact(body, box) == 0) {
				continue;
			}
			if (!may_touch(box, feet, top) || (box.solid && box.min[1] < top && box.max[1] > feet)) {
				return false;
			}
		}
		return true;
	}

	// Needs `look_around` near the cell. Returns what holds the agent, and where.
	int get_holds(const Vector3i cell, int64_t &out_feet) const {
		const Body body = get_body(cell);
		int holds = 0;
		for (int z = 0; z < columns; ++z) {
			for (int x = 0; x < columns; ++x) {
				const int id = world.get_id(cell + Vector3i(x, 0, z));
				if (is_climbable(id) || is_climbable(world.get_id(cell + Vector3i(x, -1, z)))) {
					holds |= PathCell::HOLD_CLIMB;
				}
				if (is_liquid(id) && agent.can_swim) {
					holds |= PathCell::HOLD_SWIM;
				}
			}
		}
		const int64_t bottom = static_cast<int64_t>(cell.y) * UNIT;
		for (int64_t feet = bottom + UNIT - SHAPE_GRID; feet >= bottom; feet -= SHAPE_GRID) {
			bool carried = false;
			for (const Box &box : boxes) {
				carried = carried || (box.carries && box.max[1] == feet && get_contact(body, box) == 2);
			}
			if (carried && fits(body, feet, feet + height)) {
				out_feet = feet;
				return holds | PathCell::HOLD_GROUND;
			}
		}
		if (holds != 0 && fits(body, bottom, bottom + height)) {
			out_feet = bottom;
			return holds;
		}
		return 0;
	}

	struct Walk {
		int64_t lowest;
		int64_t highest_now;
		bool passes_closed;
	};

	// Walks in small parts. Returns false if something is in the way.
	bool walk(const Vector3i cell, const Vector3i direction, const int64_t start, int64_t &out_feet, Walk &out_walk) {
		const Body origin = get_body(cell);
		const auto get_body_at = [origin, direction](const int time) {
			return Body{ origin.x + direction.x * time, origin.z + direction.z * time };
		};
		// The others would only make it slower
		StdVector<Box> way_boxes;
		for (const Box &box : boxes) {
			const int64_t size = 2 * (width + UNIT);
			const int64_t min_x = origin.x + math::min(direction.x, 0) * 2 * UNIT;
			const int64_t min_z = origin.z + math::min(direction.z, 0) * 2 * UNIT;
			if (2 * box.max[0] > min_x && 2 * box.min[0] < min_x + size && 2 * box.max[2] > min_z &&
				2 * box.min[2] < min_z + size) {
				way_boxes.push_back(box);
			}
		}
		StdVector<int> contacts;
		StdVector<int> next_contacts;
		contacts.resize(way_boxes.size(), 0);
		StdVector<int> previous_contacts = contacts;
		next_contacts.resize(way_boxes.size(), 0);
		// Boxes that carried it, or would have if it had come from further back
		StdVector<bool> carried_before;
		carried_before.resize(way_boxes.size(), false);
		const auto update_contacts = [&](const int time, StdVector<int> &dst) {
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				dst[i] = get_contact(get_body_at(time), way_boxes[i]);
			}
		};

		int64_t feet = start;
		int64_t ground = start;
		int64_t highest = start;
		int64_t highest_ever = start;
		int64_t lowest = start;
		bool passes_closed = false;

		// Returns false if it can't be there
		const auto check = [&](const int check_time) {
			// Fall
			const int64_t previous_ground = ground;
			ground = std::numeric_limits<int64_t>::min();
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (way_boxes[i].carries && contacts[i] == 2 && way_boxes[i].max[1] <= feet) {
					ground = math::max(ground, way_boxes[i].max[1]);
				}
			}
			if (ground < start - max_drop) {
				return false;
			}
			lowest = math::min(lowest, ground);
			const auto is_solid = [&](const unsigned int i) {
				const bool is_behind = carried_before[i] && contacts[i] == 1 && way_boxes[i].max[1] <= highest_ever;
				return way_boxes[i].solid && contacts[i] != 0 && !is_behind;
			};
			// Climb, one box after the other
			feet = ground;
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (is_solid(i) && way_boxes[i].carries && way_boxes[i].max[1] > feet &&
					way_boxes[i].min[1] < ground + height - 2 * GROUND_OVERLAP) {
					if (way_boxes[i].max[1] > ground + max_step_up ||
						way_boxes[i].max[1] > start + math::max(max_step_up, UNIT)) {
						return false;
					}
					feet = way_boxes[i].max[1];
					// Look at all of them again
					i = -1;
				}
			}
			// Closed voxels can't be climbed, and what is above the head can't either. On a diagonal, being stopped
			// after a fall leads away from it.
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				const bool is_above_head = way_boxes[i].min[1] >= ground + height - 2 * GROUND_OVERLAP;
				if (is_solid(i) && way_boxes[i].max[1] > (is_above_head ? ground : feet) &&
					way_boxes[i].min[1] < feet + height) {
					return false;
				}
			}
			// They don't stop a fall either. What it bumps into must have lifted it before it gets over one, and one
			// that is only touched by less than the margin is not reached yet.
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (is_solid(i) && !way_boxes[i].carries && contacts[i] == 2 && way_boxes[i].max[1] > ground &&
					way_boxes[i].min[1] < feet + height) {
					return false;
				}
			}
			const bool is_diagonal = direction.x != 0 && direction.z != 0;
			// If it bumps into a low and a high box at once, it may first slide a bit along one axis
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (is_diagonal && is_solid(i) && way_boxes[i].carries && previous_contacts[i] == 0 &&
					way_boxes[i].max[1] > ground && way_boxes[i].max[1] < feet &&
					way_boxes[i].min[1] < ground + height) {
					bool is_carried_later = false;
					for (const Box &box : way_boxes) {
						is_carried_later = is_carried_later ||
								(box.carries && box.max[1] == ground &&
								 get_contact(get_body_at(check_time), box) == 2 &&
								 get_contact(get_body_at(check_time + 2 * (SLIDE - 1)), box) == 2);
					}
					if (!is_carried_later) {
						return false;
					}
					// Closed voxels would not stop it
					for (unsigned int j = 0; j < way_boxes.size(); ++j) {
						const Box &box = way_boxes[j];
						const bool is_touched_later =
								contacts[j] == 0 && get_contact(get_body_at(check_time + 2 * SLIDE), box) != 0;
						if (box.solid && !box.carries && box.max[1] > ground && box.min[1] < feet + height &&
							(is_touched_later || is_solid(j))) {
							return false;
						}
					}
				}
			}
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (is_diagonal && highest > ground && is_solid(i) &&
					(previous_contacts[i] == 0 || ground < previous_ground) && way_boxes[i].max[1] > ground &&
					way_boxes[i].min[1] < feet + height) {
					return false;
				}
			}
			previous_contacts = contacts;
			const int64_t body_top = math::max(highest, feet) + height;
			highest = math::max(highest, feet);
			highest_ever = math::max(highest_ever, highest);
			// Or not fallen yet
			bool is_stopped = false;
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (is_solid(i) && way_boxes[i].max[1] > feet && way_boxes[i].min[1] < highest + height) {
					if (way_boxes[i].max[1] <= highest + max_step_up || !way_boxes[i].carries || is_diagonal) {
						return false;
					}
					is_stopped = true;
				}
			}
			if (is_stopped) {
				if (highest - feet > max_step_up) {
					return false;
				}
				highest = feet;
			}
			for (unsigned int i = 0; i < way_boxes.size(); ++i) {
				if (contacts[i] == 0) {
					continue;
				}
				if (!may_touch(way_boxes[i], ground, body_top)) {
					return false;
				}
				if (way_boxes[i].closed && way_boxes[i].min[1] < body_top && way_boxes[i].max[1] > ground &&
					(get_contact(origin, way_boxes[i]) == 0 || way_boxes[i].min[1] >= start + height ||
					 way_boxes[i].max[1] <= start)) {
					passes_closed = true;
				}
			}
			return true;
		};

		static constexpr int PART = 128;
		for (int part_begin = -2 * UNIT; part_begin < 2 * UNIT; part_begin += PART) {
			// Go by single units only where something changes
			update_contacts(part_begin + 1, contacts);
			update_contacts(part_begin + PART - 1, next_contacts);
			// Before it starts, it doesn't matter when exactly something carried it
			const bool is_changing = part_begin >= 0 && contacts != next_contacts;
			for (int time = part_begin + 1; time < part_begin + PART; time += 2) {
				if (time != part_begin + 1) {
					update_contacts(time, contacts);
				}
				// Nothing happens if it touches the same boxes as before
				if (time > 0 && (time == 1 || contacts != previous_contacts) && !check(time)) {
					return false;
				}
				for (unsigned int i = 0; i < way_boxes.size(); ++i) {
					carried_before[i] = carried_before[i] || contacts[i] == 2;
				}
				if (!is_changing) {
					break;
				}
			}
		}
		if (feet != ground) {
			return false;
		}
		// It may still lie on the edge of something that carried it. What it overlaps by more is above its head.
		for (unsigned int i = 0; i < way_boxes.size(); ++i) {
			if (way_boxes[i].carries && carried_before[i] && contacts[i] == 1 && way_boxes[i].max[1] > feet &&
				way_boxes[i].max[1] <= highest_ever &&
				get_overlap(get_body_at(2 * UNIT), way_boxes[i]) >= 2 * HANGING_OVERLAP) {
				return false;
			}
		}
		out_feet = feet;
		out_walk.lowest = lowest;
		out_walk.highest_now = highest;
		out_walk.passes_closed = passes_closed;
		return true;
	}

	// Checks the rectangle a diagonal step goes through, or the way of a straight one
	bool fits_on_way(const Vector3i cell, const Vector3i direction, const int64_t feet, const int64_t top) const {
		static constexpr int PART_COUNT = 8;
		const Body origin = get_body(cell);
		for (int z = 0; z <= (direction.z != 0 ? PART_COUNT : 0); ++z) {
			for (int x = 0; x <= (direction.x != 0 ? PART_COUNT : 0); ++x) {
				const Body body{ origin.x + direction.x * x * (2 * UNIT / PART_COUNT),
								 origin.z + direction.z * z * (2 * UNIT / PART_COUNT) };
				if (!fits(body, feet, top)) {
					return false;
				}
			}
		}
		return true;
	}

	bool touches_closed(const Vector3i cell, const int64_t bottom, const int64_t top) const {
		for (const Box &box : boxes) {
			if (top > bottom && box.closed && box.max[1] > bottom && box.min[1] < top &&
				get_contact(get_body(cell), box) != 0) {
				return true;
			}
		}
		return false;
	}

	uint64_t get_cost(const int id) const {
		const TestVoxel &voxel = get_voxel(id);
		return static_cast<uint64_t>(std::lround(voxel.cost * 1000)) * agent.group_costs[voxel.group];
	}

	uint32_t get_step_cost(
			const Vector3i from,
			const int64_t start,
			const Vector3i to,
			const int64_t feet,
			const int holds
	) {
		// Ground
		uint64_t ground_cost = 0;
		uint64_t body_cost = 0;
		bool climbs_at_feet = false;
		uint64_t climbing_below_cost = 0;
		for (int z = 0; z < columns; ++z) {
			for (int x = 0; x < columns; ++x) {
				for (int y = get_layer(feet) - 1; y <= get_layer(feet); ++y) {
					const Vector3i pos = to + Vector3i(x, y - to.y, z);
					const int id = world.get_id(pos);
					if (is_climbable(id)) {
						if (y == get_layer(feet)) {
							climbs_at_feet = true;
						} else {
							climbing_below_cost = math::max(climbing_below_cost, get_cost(id));
						}
					}
					const size_t box_count = boxes.size();
					add_voxel(pos);
					for (size_t i = box_count; i < boxes.size(); ++i) {
						if (boxes[i].carries && boxes[i].max[1] == feet && get_contact(get_body(to), boxes[i]) == 2) {
							ground_cost = math::max(ground_cost, get_cost(id));
						}
					}
					boxes.resize(box_count);
				}
			}
		}
		if (holds == PathCell::HOLD_CLIMB && !climbs_at_feet) {
			ground_cost = climbing_below_cost;
		}
		// Body, also at the corners of diagonal steps
		uint64_t nearby_cost = 0;
		for (int y = get_layer(feet - 1); y <= get_layer(feet + height - 1); ++y) {
			for (int z = -1; z <= columns; ++z) {
				for (int x = -1; x <= columns; ++x) {
					const Vector3i pos(to.x + x, y, to.z + z);
					const int id = world.get_id(pos);
					if (id == TestWorld::MISSING) {
						continue;
					}
					nearby_cost = math::max<uint64_t>(nearby_cost, std::lround(get_voxel(id).nearby_cost * 1000));
					const bool in_target = x >= 0 && z >= 0 && x < columns && z < columns;
					const bool in_from_x = pos.x >= from.x && pos.x < from.x + columns;
					const bool in_from_z = pos.z >= from.z && pos.z < from.z + columns;
					const bool in_corner = from.x != to.x && from.z != to.z &&
							((in_from_x && z >= 0 && z < columns) || (in_from_z && x >= 0 && x < columns));
					if (y < get_layer(feet) || !(in_target || in_corner)) {
						continue;
					}
					const TestVoxel &voxel = get_voxel(id);
					if (voxel.kind == VoxelPathTable::KIND_AUTO && voxel.boxes.size() > 0) {
						continue;
					}
					const bool is_open = voxel.kind == VoxelPathTable::KIND_AUTO;
					body_cost =
							math::max(body_cost, is_open ? math::max<uint64_t>(get_cost(id), 1000000) : get_cost(id));
				}
			}
		}
		const uint64_t factor =
				((ground_cost == 0 ? 1000000 : ground_cost) * (body_cost == 0 ? 1000000 : body_cost) + 999999) /
				1000000;
		const int sideways = std::abs(from.x - to.x) + std::abs(from.z - to.z);
		const uint64_t length = (sideways == 2 ? 1414 : 1000 * sideways) * UNIT + 1000 * std::abs(feet - start);
		const uint64_t divisor = static_cast<uint64_t>(UNIT) * 1000000;
		uint64_t cost = length * factor / divisor;
		if (cost * divisor < length * factor) {
			++cost;
		}
		return static_cast<uint32_t>(cost + nearby_cost);
	}

	// Highest place to be below a height
	int find_from_above(
			const Vector3i column,
			const int64_t max_feet,
			const int64_t min_feet,
			int64_t &out_feet
	) const {
		for (int y = get_layer(max_feet); y >= get_layer(min_feet); --y) {
			const int holds = get_holds(Vector3i(column.x, y, column.z), out_feet);
			if (holds != 0 && out_feet <= max_feet) {
				return out_feet >= min_feet ? holds : 0;
			}
		}
		return 0;
	}

	// With the feet at `start` in a cell that was looked at
	StdVector<ReferenceStep> get_steps(const Vector3i cell, const int start_holds, const int64_t start) {
		StdVector<ReferenceStep> steps;
		const bool is_held = (start_holds & (PathCell::HOLD_CLIMB | PathCell::HOLD_SWIM)) != 0;

		const auto add_step =
				[&](const Vector3i column, const int64_t feet, const int holds, const int action, const bool closed) {
					ReferenceStep step;
					step.position = Vector3i(column.x, get_layer(feet), column.z);
					step.height = static_cast<int>(feet - static_cast<int64_t>(step.position.y) * UNIT);
					step.holds = holds;
					step.action = action;
					step.passes_closed = closed;
					step.cost = get_step_cost(cell, start, step.position, feet, holds);
					steps.push_back(step);
				};

		for (const Vector3i direction : { Vector3i(1, 0, 0),
										  Vector3i(-1, 0, 0),
										  Vector3i(0, 0, 1),
										  Vector3i(0, 0, -1),
										  Vector3i(1, 0, 1),
										  Vector3i(-1, 0, 1),
										  Vector3i(1, 0, -1),
										  Vector3i(-1, 0, -1) }) {
			const Vector3i column = cell + direction;
			const bool is_diagonal = direction.x != 0 && direction.z != 0;
			const auto passes_closed = [&](const int64_t bottom, const int64_t top) {
				return touches_closed(column, bottom, top) ||
						(is_diagonal &&
						 (touches_closed(cell + Vector3i(direction.x, 0, 0), bottom, top) ||
						  touches_closed(cell + Vector3i(0, 0, direction.z), bottom, top)));
			};

			int64_t feet = 0;
			Walk result;
			if ((start_holds & PathCell::HOLD_GROUND) != 0 && walk(cell, direction, start, feet, result)) {
				bool is_valid = true;
				// It must be the first place that can hold it on the way down
				int64_t target_feet;
				if (agent.can_climb || agent.can_swim) {
					is_valid = find_from_above(column, result.highest_now, feet, target_feet) != 0 &&
							get_layer(target_feet) == get_layer(feet);
				}
				const int holds = get_holds(Vector3i(column.x, get_layer(feet), column.z), target_feet);
				is_valid = is_valid && holds != 0 && target_feet == feet;
				if (is_diagonal) {
					const int64_t upper = math::max(start, feet);
					is_valid = is_valid && upper - result.lowest <= max_step_up && result.highest_now <= upper &&
							fits_on_way(cell, direction, upper, upper + height);
					const int64_t lower = math::min(start, feet);
					for (const Box &box : boxes) {
						// Nothing that can't be touched may be at the corners, up to the feet. No deep liquid either.
						for (const Vector3i corner :
							 { cell, column, cell + Vector3i(direction.x, 0, 0), cell + Vector3i(0, 0, direction.z) }) {
							is_valid = is_valid &&
									(get_contact(get_body(corner), box) == 0 ||
									 !(box.untouchable || box.refused || box.liquid) ||
									 may_touch(box, lower, upper + 1));
						}
					}
				}
				if (is_valid) {
					const int action = feet > start		 ? PathStep::ACTION_STEP_UP
							: start - feet > max_step_up ? PathStep::ACTION_DROP
														 : PathStep::ACTION_WALK;
					const bool closed = result.passes_closed || touches_closed(column, feet, feet + height);
					add_step(column, feet, holds, action, closed);
					continue;
				}
			}

			if (fits_on_way(cell, direction, start, start + height)) {
				const int64_t drop = is_diagonal ? math::min(max_drop, max_step_up) : max_drop;
				const int holds = find_from_above(column, start, start - drop, feet);
				if (holds == 0 || (!is_held && (holds & PathCell::HOLD_GROUND) != 0)) {
					continue;
				}
				if (is_diagonal ? fits_on_way(cell, direction, feet, start + height)
								: fits(get_body(column), feet, start + height)) {
					const int how = (holds & PathCell::HOLD_GROUND) != 0 ? start_holds : holds;
					add_step(
							column,
							feet,
							holds,
							(how & PathCell::HOLD_SWIM) != 0 ? PathStep::ACTION_SWIM : PathStep::ACTION_CLIMB,
							passes_closed(feet, start + height)
					);
				}
				continue;
			}
			if (!is_held) {
				continue;
			}
			for (int y = cell.y; y <= cell.y + 1; ++y) {
				const int holds = get_holds(Vector3i(column.x, y, column.z), feet);
				if ((holds & PathCell::HOLD_GROUND) == 0 || feet <= start ||
					feet > start + (is_diagonal ? math::min(max_step_up, UNIT) : UNIT)) {
					continue;
				}
				if (fits(get_body(cell), start, feet + height) && fits_on_way(cell, direction, feet, feet + height)) {
					add_step(
							column,
							feet,
							holds,
							(start_holds & PathCell::HOLD_SWIM) != 0 ? PathStep::ACTION_SWIM : PathStep::ACTION_CLIMB,
							passes_closed(feet, feet + height) || touches_closed(cell, start + height, feet + height)
					);
					break;
				}
			}
		}

		int64_t feet = 0;
		if (is_held) {
			const int holds = get_holds(cell + Vector3i(0, 1, 0), feet);
			if ((holds & PathCell::HOLD_CLIMB) != 0 && fits(get_body(cell), start, feet + height)) {
				add_step(
						cell, feet, holds, PathStep::ACTION_CLIMB, touches_closed(cell, start + height, feet + height)
				);
			}
		}
		if ((start_holds & PathCell::HOLD_CLIMB) != 0) {
			const int holds = find_from_above(cell, static_cast<int64_t>(cell.y) * UNIT - 1, start - max_drop, feet);
			if (holds != 0 && fits(get_body(cell), feet, start + height)) {
				add_step(cell, feet, holds, PathStep::ACTION_CLIMB, touches_closed(cell, feet, start));
			}
		}
		return steps;
	}

	const TestWorld &world;
	const PathAgent agent;
	const int width;
	const int height;
	const int max_step_up;
	const int max_drop;
	const int columns;
	StdVector<Box> boxes;
};

// Moves boxes with `VoxelBoxMover`, like a project would along steps
class Walker {
public:
	Walker(const TestWorld &p_world, const Reference &p_reference) : world(p_world), reference(p_reference) {
		rng.seed(31415);
		mover.instantiate();
		mover->set_step_climbing_enabled(true);
		mover->set_max_step_height(reference.agent.max_step_up);
		floating_mover.instantiate();
		floating_mover->set_step_climbing_enabled(false);
		const float width = reference.agent.width - 0.02f;
		box = AABB(Vector3(-width / 2, 0, -width / 2), Vector3(width, reference.agent.height - 0.02f, width));
	}

	Vector3 get_position(const Vector3i cell, const int height) const {
		const real_t half_size = 0.5 * reference.columns;
		return Vector3(cell.x + half_size, cell.y + static_cast<real_t>(height) / UNIT, cell.z + half_size);
	}

	// If the agent must not touch something the box touches
	bool touches_wrong_voxel(const Vector3 position) const {
		const AABB moved_box(box.position + position, box.size);
		const Vector3 end = moved_box.position + moved_box.size;
		const Vector3i begin_voxel(
				Math::floor(moved_box.position.x), Math::floor(moved_box.position.y), Math::floor(moved_box.position.z)
		);
		const Vector3i end_voxel(Math::ceil(end.x), Math::ceil(end.y), Math::ceil(end.z));
		bool wrong = false;
		Box3i::from_min_max(begin_voxel, end_voxel).for_each_cell([&](const Vector3i pos) {
			const int id = world.get_id(pos);
			wrong = wrong || id == TestWorld::MISSING || reference.is_refused(id) ||
					(reference.get_voxel(id).kind == VoxelPathTable::KIND_CLOSED && !reference.agent.can_pass_closed) ||
					(reference.is_liquid(id) && !reference.agent.can_swim);
		});
		return wrong;
	}

	// Goes straight to a place, while gravity pulls down. Returns what went wrong, or null.
	const char *walk(const Vector3 start, const Vector3 target, Vector3 &out_position) {
		static constexpr real_t MAX_MOTION = 0.1;
		static constexpr real_t MAX_DISTANCE = 0.05;
		// Horizontal part of each motion
		const real_t speed = 0.02f + 0.075f * rng.randf();
		const real_t max_fall = Math::sqrt(MAX_MOTION * MAX_MOTION - speed * speed) * 0.999;
		// Constant, or getting faster
		const real_t acceleration = rng.rand(3) == 0 ? max_fall : 0.0005f + 0.03f * rng.randf();
		real_t fall_speed = 0;
		Vector3 position = start + Vector3(0, 0.001, 0);

		for (unsigned int i = 0; i < 1000; ++i) {
			const Vector3 to_target(target.x - position.x, 0, target.z - position.z);
			const real_t distance = to_target.length();
			Vector3 motion;
			if (distance > 0.0001) {
				motion = to_target * (math::min(speed, distance) / distance);
			}
			fall_speed = math::min(fall_speed + acceleration, max_fall);
			motion.y = -fall_speed;

			const BoxMoveInfo info =
					mover->move_box(position, motion, box, world.data, Transform3D(), **world.library.mesher);
			++move_count;
			position += info.motion;
			out_position = position;

			if (touches_wrong_voxel(position)) {
				return "touches a wrong voxel";
			}
			if (position.y < start.y - reference.agent.max_drop - 0.01) {
				return "drops too deep";
			}
			if (info.on_ground) {
				if (reference.is_refused(world.get_id(info.ground_voxel))) {
					return "stands on a refused voxel";
				}
				fall_speed = 0;
				if (info.motion.length() < 0.00001) {
					break;
				}
			}
		}
		return position.distance_to(target) <= MAX_DISTANCE ? nullptr : "does not arrive";
	}

	// Climbs or swims: first up and then sideways, or first sideways and then down. Nothing may be in the way.
	const char *climb(const Vector3 start, const Vector3 target, Vector3 &out_position) {
		const real_t upper = math::max(start.y, target.y);
		FixedArray<Vector3, 4> points;
		points[0] = Vector3(start.x, upper, start.z);
		points[1] = Vector3(target.x, upper, target.z);
		// Diagonals are free in all of the area, so it doesn't matter how it is crossed
		switch (rng.rand(3)) {
			case 0:
				points[1].x = start.x;
				break;
			case 1:
				points[1].z = start.z;
				break;
			default:
				break;
		}
		points[2] = Vector3(target.x, upper, target.z);
		points[3] = target;

		static constexpr real_t MAX_MOTION = 0.1;
		const Vector3 above_ground(0, 0.001, 0);
		Vector3 position = start + above_ground;
		for (const Vector3 point : points) {
			while (true) {
				const Vector3 to_point = point + above_ground - position;
				const real_t distance = to_point.length();
				if (distance < 0.0001) {
					break;
				}
				const Vector3 motion = to_point * (math::min(MAX_MOTION, distance) / distance);
				const BoxMoveInfo info = floating_mover->move_box(
						position, motion, box, world.data, Transform3D(), **world.library.mesher
				);
				++move_count;
				position += info.motion;
				out_position = position;
				if (touches_wrong_voxel(position)) {
					return "touches a wrong voxel";
				}
				if (floating_mover->intersects(
							AABB(box.position + position, box.size), world.data, Transform3D(), **world.library.mesher
					)) {
					return "is in a box";
				}
				if (info.motion.distance_to(motion) > 0.005) {
					return "is blocked";
				}
			}
		}
		return position.distance_to(target) <= 0.05 ? nullptr : "does not arrive";
	}

	const TestWorld &world;
	const Reference &reference;
	RandomPCG rng;
	Ref<VoxelBoxMover> mover;
	Ref<VoxelBoxMover> floating_mover;
	AABB box;
	unsigned int move_count = 0;
};

enum WorldStyle { //
	WORLD_HILLS,
	WORLD_DENSE,
	WORLD_SLABS,
	WORLD_WATER,
	WORLD_STYLE_COUNT
};

int get_random_id(RandomPCG &rng) {
	return 1 + static_cast<int>(rng.rand(TEST_VOXEL_COUNT - 1));
}

void fill_world(TestWorld &world, RandomPCG &rng, const WorldStyle style) {
	const Box3i box = world.box;
	Vector3i pos;
	for (pos.z = box.position.z; pos.z < box.position.z + box.size.z; ++pos.z) {
		for (pos.x = box.position.x; pos.x < box.position.x + box.size.x; ++pos.x) {
			const int ground = static_cast<int>(rng.rand(8)) / 3 - 2;
			for (pos.y = box.position.y; pos.y < box.position.y + box.size.y; ++pos.y) {
				int id = AIR;
				if (style == WORLD_DENSE) {
					id = rng.rand(100) < 25 ? get_random_id(rng) : AIR;
				} else if (style == WORLD_SLABS) {
					const int r = rng.rand(100);
					id = pos.y < ground || r < 4 ? CUBE : (r < 9 ? BOTTOM_HALF : (r < 11 ? CARPET : AIR));
					id = pos.y == ground && r > 70 ? BOTTOM_HALF : id;
				} else if (pos.y < ground) {
					id = CUBE;
					if (style == WORLD_WATER && pos.y >= ground - 2 - static_cast<int>(rng.rand(2)) && pos.y < 0) {
						id = rng.rand(4) == 0 ? CUBE : WATER;
					}
				} else if (pos.y == ground) {
					id = rng.rand(100) < 45 ? get_random_id(rng) : AIR;
				} else if (rng.rand(100) < 8) {
					id = get_random_id(rng);
				}
				world.set_id(pos, id);
			}
			if (style == WORLD_WATER && rng.rand(6) == 0) {
				for (pos.y = -3; pos.y < static_cast<int>(rng.rand(4)); ++pos.y) {
					world.set_id(pos, LADDER);
				}
			}
		}
	}
}

// Floor of cubes. The feet of agents on it are at height 0.
void fill_floor(TestWorld &world) {
	world.box.for_each_cell([&world](const Vector3i pos) { //
		world.set_id(pos, pos.y == -1 ? CUBE : AIR);
	});
}

// Steps in a small world, with values that were calculated by hand
struct StepExample {
	const TestLibrary library;
	TestWorld world;
	PathAgent agent;
	PathVoxelReader reader;
	PathSteps steps;

	StepExample() : world(library) {
		fill_floor(world);
		world.load(Vector3i(100, 0, 0), VoxelBuffer::DEPTH_8_BIT);
	}

	void reset() {
		world.box.for_each_cell([this](const Vector3i pos) { set(pos, pos.y == -1 ? CUBE : AIR); });
		agent = PathAgent();
	}

	void set(const Vector3i pos, const int id) {
		if (world.get_id(pos) != id) {
			world.set_id(pos, id);
			ZN_TEST_ASSERT(world.data.try_set_voxel(id, pos, VoxelBuffer::CHANNEL_TYPE));
		}
	}

	void start() {
		reader.start(world.data, library.path_voxels);
		steps.start(agent, library.path_voxels, reader);
	}

	PathCell get_cell(const Vector3i pos) {
		start();
		return steps.get_cell(pos);
	}

	// Gets the step that ends in a column. Holds are 0 if there is none. There must not be more than one.
	PathStep get_step(const Vector3i from, const int x, const int z) {
		const PathCell cell = get_cell(from);
		ZN_TEST_ASSERT(cell.holds != 0);
		FixedArray<PathStep, PathSteps::MAX_STEPS> results;
		const unsigned int count = steps.get_steps(cell, results);
		PathStep found;
		for (unsigned int i = 0; i < count; ++i) {
			if (results[i].cell.position.x == x && results[i].cell.position.z == z) {
				ZN_TEST_ASSERT(found.cell.holds == 0);
				found = results[i];
			}
		}
		return found;
	}

	bool has_step(const Vector3i from, const int x, const int z) {
		return get_step(from, x, z).cell.holds != 0;
	}
};

bool is_step(
		const PathStep &step,
		const Vector3i position,
		const float height,
		const PathStep::Action action,
		const uint32_t cost
) {
	const bool equal = step.cell.holds != 0 && step.cell.position == position &&
			step.cell.height == static_cast<int>(height * UNIT) && step.action == action && step.cost == cost;
	if (!equal) {
		print_line(
				format("Step to {} h {} holds {} action {} cost {}",
					   step.cell.position,
					   step.cell.height,
					   step.cell.holds,
					   static_cast<int>(step.action),
					   step.cost)
		);
	}
	return equal;
}

} // namespace

void test_path_steps_examples() {
	StepExample e;
	const Vector3i origin;

	// Flat ground
	for (int z = -1; z <= 1; ++z) {
		for (int x = -1; x <= 1; ++x) {
			if (x != 0 || z != 0) {
				const uint32_t cost = x != 0 && z != 0 ? 1414 : 1000;
				ZN_TEST_ASSERT(is_step(e.get_step(origin, x, z), Vector3i(x, 0, z), 0, PathStep::ACTION_WALK, cost));
			}
		}
	}
	ZN_TEST_ASSERT(e.get_cell(Vector3i(0, 1, 0)).holds == 0);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(0, -1, 0)).holds == 0);

	// Half a block is low enough, but not as corner of a diagonal step
	e.set(Vector3i(1, 0, 0), BOTTOM_HALF);
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, 0, 0), 0.5, PathStep::ACTION_STEP_UP, 1500));
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
	ZN_TEST_ASSERT(e.has_step(origin, -1, 1));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, 0, 0), 0, 0), Vector3i(), 0, PathStep::ACTION_WALK, 1500));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, 0, 0), 0, 1), Vector3i(0, 0, 1), 0, PathStep::ACTION_WALK, 1914));
	e.agent.max_step_up = 0.49f;
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// A full one is too high
	e.reset();
	e.set(Vector3i(1, 0, 0), CUBE);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.agent.max_step_up = 1;
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, 1, 0), 0, PathStep::ACTION_STEP_UP, 2000));
	// No space above
	e.set(Vector3i(1, 2, 0), TOP_HALF);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.agent.height = 1.5f;
	ZN_TEST_ASSERT(e.has_step(origin, 1, 0));
	// Neither above the start
	e.set(Vector3i(0, 2, 0), CUBE);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// Stairs can be walked from the front, not from the other sides
	e.reset();
	e.set(Vector3i(1, 0, 0), STAIRS_PX);
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, 1, 0), 0, PathStep::ACTION_STEP_UP, 2000));
	ZN_TEST_ASSERT(!e.has_step(Vector3i(1, 0, 1), 1, 0));
	ZN_TEST_ASSERT(!e.has_step(Vector3i(1, 0, -1), 1, 0));
	ZN_TEST_ASSERT(!e.has_step(Vector3i(2, 0, 0), 1, 0));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, 1, 0), 2, 0), Vector3i(2, 0, 0), 0, PathStep::ACTION_DROP, 2000));
	ZN_TEST_ASSERT(e.has_step(Vector3i(1, 1, 0), 0, 0));

	// An agent that is lower than the steps it can climb. Seen from their high side, the upper half of stairs starts
	// above its head, so it is not met before trying to get onto the lower half.
	e.reset();
	e.set(Vector3i(1, 0, 0), STAIRS_NX);
	e.agent.max_step_up = 1;
	for (const float height : { 0.4f, 0.51f }) {
		e.agent.height = height;
		ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	}
	e.agent.height = 0.6f;
	ZN_TEST_ASSERT(e.has_step(origin, 1, 0));
	e.agent.height = 0.4f;
	e.set(Vector3i(1, 0, 0), CUBE);
	ZN_TEST_ASSERT(e.has_step(origin, 1, 0));

	// It can't climb through something above its head
	e.set(Vector3i(0, 0, 0), TOP_HALF);
	ZN_TEST_ASSERT(e.get_cell(origin).holds != 0);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// Drops
	e.reset();
	e.set(Vector3i(1, -1, 0), AIR);
	e.set(Vector3i(1, -4, 0), CUBE);
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, -3, 0), 0, PathStep::ACTION_DROP, 4000));
	e.agent.max_drop = 2.9f;
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	// Diagonal drops are not deeper than what it can climb
	e.agent.max_drop = 3;
	e.set(Vector3i(1, -1, 1), AIR);
	e.set(Vector3i(1, -2, 1), CUBE);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(0, 0, 1), 1, 1), Vector3i(1, -1, 1), 0, PathStep::ACTION_DROP, 2000));

	// Something that is only touched by less than 0.01 is in the way, but doesn't carry
	e.reset();
	e.set(Vector3i(1, 0, 0), WALL_Z);
	e.agent.width = 0.76f;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 0, 0)).holds == 0);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 1, 0)).holds == 0);
	e.agent.width = 0.8f;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 1, 0)).holds == PathCell::HOLD_GROUND);
	e.agent.width = 0.74f;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 0, 0)).holds == PathCell::HOLD_GROUND);
	// It must carry before the end of a step, not only exactly there
	e.agent.max_step_up = 1;
	e.agent.width = 3156.f / UNIT;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 1, 0)).holds == PathCell::HOLD_GROUND);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.agent.width = 3158.f / UNIT;
	ZN_TEST_ASSERT(e.has_step(origin, 1, 0));
	e.agent.width = 0.74f;
	// Small boxes in the middle
	e.set(Vector3i(1, 0, 0), POST);
	e.agent.max_step_up = 0.75f;
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, 0, 0), 0.75, PathStep::ACTION_STEP_UP, 1750));

	// A gap is only crossed by agents that touch both sides, even if a box could be fast enough
	e.reset();
	e.agent.width = 1.4f;
	e.world.box.for_each_cell([&e](const Vector3i pos) {
		if (pos.y == -1 && pos.x == 1) {
			e.set(pos, AIR);
		}
	});
	ZN_TEST_ASSERT(e.has_step(Vector3i(-1, 0, 0), 0, 0));
	ZN_TEST_ASSERT(e.has_step(Vector3i(0, 0, 0), 1, 0));
	e.agent.width = 0.9f;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 0, 0)).holds == 0);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// Forbidden, refused and closed voxels
	e.reset();
	for (const int y : { -1, 0, 1 }) {
		for (const int id : { FORBIDDEN, FORBIDDEN_CUBE, REFUSED_CUBE, REFUSED_PLANT }) {
			e.set(Vector3i(1, y, 0), id);
			e.agent.refused_groups = 1 << REFUSED_GROUP;
			ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
			ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
			ZN_TEST_ASSERT(e.has_step(origin, 0, 1));
			e.agent.refused_groups = 0;
			const bool is_walkable = (id == REFUSED_CUBE && y < 0) || (id == REFUSED_PLANT && y >= 0);
			ZN_TEST_ASSERT(e.has_step(origin, 1, 0) == is_walkable);
		}
		e.set(Vector3i(1, y, 0), y < 0 ? CUBE : AIR);
	}
	e.set(Vector3i(1, 1, 0), CLOSED);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.agent.can_pass_closed = true;
	const PathStep closed_step = e.get_step(origin, 1, 0);
	ZN_TEST_ASSERT(is_step(closed_step, Vector3i(1, 0, 0), 0, PathStep::ACTION_WALK, 1000));
	ZN_TEST_ASSERT(closed_step.passes_closed);
	ZN_TEST_ASSERT(e.get_step(origin, 1, 1).passes_closed);
	ZN_TEST_ASSERT(!e.get_step(origin, -1, 0).passes_closed);
	// Leaving it
	ZN_TEST_ASSERT(!e.get_step(Vector3i(1, 0, 0), 2, 0).passes_closed);
	// It never carries, and can't be climbed
	e.set(Vector3i(1, -1, 0), CLOSED);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.agent.can_pass_closed = false;
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// A closed voxel stops an agent that is not above it yet, even if it gets there before the end of the step
	e.reset();
	e.agent.width = 2;
	e.agent.max_step_up = 1;
	e.set(Vector3i(2, 0, 0), CUBE);
	e.set(Vector3i(2, 0, 1), CLOSED);
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, 1, 0), 0, PathStep::ACTION_STEP_UP, 2000));
	e.set(Vector3i(2, 0, 0), STAIRS_PX);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.set(Vector3i(2, 0, 1), AIR);
	ZN_TEST_ASSERT(e.has_step(origin, 1, 0));

	// Two boxes of different heights are met at once on a diagonal. A box could slide off a thin wall there.
	e.reset();
	e.agent.width = 0.48f;
	e.agent.height = 1.3f;
	e.agent.max_step_up = 1;
	e.set(Vector3i(1, 0, 0), SHELF);
	e.set(Vector3i(1, 0, 1), CUBE);
	ZN_TEST_ASSERT(e.has_step(origin, 1, 1));
	e.set(Vector3i(0, -1, 0), WALL_X);
	e.set(Vector3i(0, -1, 1), AIR);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
	e.set(Vector3i(1, 0, 0), AIR);
	ZN_TEST_ASSERT(e.has_step(origin, 1, 1));

	// The same with slabs, and an agent that is only a bit wider than one voxel, so it leaves them early
	e.reset();
	e.agent.width = 1.05f;
	e.agent.max_step_up = 1;
	e.set(Vector3i(2, 0, 0), BOTTOM_HALF);
	e.set(Vector3i(2, 0, 2), CUBE);
	ZN_TEST_ASSERT(e.has_step(origin, 1, 1));
	e.set(Vector3i(1, -1, 0), AIR);
	e.set(Vector3i(0, -1, 1), AIR);
	e.set(Vector3i(1, -1, 1), AIR);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));

	// It could also slide into a closed voxel, which is only as high as what it climbs in the end
	e.reset();
	e.agent.width = 2;
	e.agent.max_step_up = 1;
	e.set(Vector3i(2, 0, 2), CUBE);
	e.set(Vector3i(2, 0, 1), CLOSED);
	ZN_TEST_ASSERT(e.has_step(origin, 1, 1));
	e.set(Vector3i(2, 0, 0), BOTTOM_HALF);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
}

void test_path_steps_hold() {
	StepExample e;
	const Vector3i origin;

	// A ladder up to a platform
	for (int y = 0; y < 3; ++y) {
		e.set(Vector3i(1, y, 0), LADDER);
		e.set(Vector3i(2, y, 0), CUBE);
	}
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 1, 0)).holds == 0);
	e.agent.can_climb = true;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 0, 0)).holds == (PathCell::HOLD_GROUND | PathCell::HOLD_CLIMB));
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 1, 0)).holds == PathCell::HOLD_CLIMB);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 3, 0)).holds == PathCell::HOLD_CLIMB);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 4, 0)).holds == 0);
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, 0, 0), 1, 0), Vector3i(1, 1, 0), 0, PathStep::ACTION_CLIMB, 2500));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, 2, 0), 2, 0), Vector3i(2, 3, 0), 0, PathStep::ACTION_CLIMB, 2000));
	ZN_TEST_ASSERT(!e.has_step(Vector3i(1, 1, 0), 2, 0));
	// Back onto the ladder. It holds the agent at the same height.
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(2, 3, 0), 1, 0), Vector3i(1, 3, 0), 0, PathStep::ACTION_CLIMB, 2500));
	// Up and down
	FixedArray<PathStep, PathSteps::MAX_STEPS> results;
	unsigned int count = e.steps.get_steps(e.get_cell(Vector3i(1, 2, 0)), results);
	ZN_TEST_ASSERT(count >= 2);
	ZN_TEST_ASSERT(is_step(results[count - 2], Vector3i(1, 3, 0), 0, PathStep::ACTION_CLIMB, 2500));
	ZN_TEST_ASSERT(is_step(results[count - 1], Vector3i(1, 1, 0), 0, PathStep::ACTION_CLIMB, 2500));
	// Nothing to climb higher
	count = e.steps.get_steps(e.get_cell(Vector3i(1, 3, 0)), results);
	ZN_TEST_ASSERT(count >= 1 && results[count - 1].cell.position == Vector3i(1, 2, 0));
	ZN_TEST_ASSERT(count < 2 || results[count - 2].cell.position != Vector3i(1, 4, 0));

	// Water, 3 deep, with ground around it
	e.reset();
	for (int y = -4; y < 0; ++y) {
		for (int z = -2; z <= 2; ++z) {
			for (int x = -2; x <= 3; ++x) {
				e.set(Vector3i(x, y, z), x > 0 && x < 3 && y > -4 && z > -2 && z < 2 ? WATER : CUBE);
			}
		}
	}
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));
	e.agent.can_swim = true;
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, -1, 0)).holds == PathCell::HOLD_SWIM);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, -2, 0)).holds == 0);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, -3, 0)).holds == 0);
	ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 0, 0)).holds == 0);
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, -1, 0), 0, PathStep::ACTION_SWIM, 3400));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, -1, 0), 2, 0), Vector3i(2, -1, 0), 0, PathStep::ACTION_SWIM, 1700));
	ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, -1, 0), 0, 0), Vector3i(), 0, PathStep::ACTION_SWIM, 2000));
	// Agents that fit below the surface don't dive either, neither in the water nor on its ground
	for (const float height : { 0.4f, 0.8f, 1.f }) {
		e.agent.height = height;
		ZN_TEST_ASSERT(e.get_cell(Vector3i(1, -1, 0)).holds == PathCell::HOLD_SWIM);
		ZN_TEST_ASSERT(e.get_cell(Vector3i(1, -2, 0)).holds == 0);
		ZN_TEST_ASSERT(e.get_cell(Vector3i(1, -3, 0)).holds == 0);
		ZN_TEST_ASSERT(e.get_cell(Vector3i(1, 0, 0)).holds == 0);
		ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, -1, 0), 0, PathStep::ACTION_SWIM, 3400));
		ZN_TEST_ASSERT(
				is_step(e.get_step(Vector3i(1, -1, 0), 2, 0), Vector3i(2, -1, 0), 0, PathStep::ACTION_SWIM, 1700)
		);
		ZN_TEST_ASSERT(is_step(e.get_step(Vector3i(1, -1, 0), 0, 0), Vector3i(), 0, PathStep::ACTION_SWIM, 2000));
	}
	e.agent.height = 1.8f;
	// Half a block more is too high
	e.set(origin, BOTTOM_HALF);
	ZN_TEST_ASSERT(!e.has_step(Vector3i(1, -1, 0), 0, 0));
	// Water at the feet is all it can stand in
	e.reset();
	e.agent.can_swim = true;
	e.set(Vector3i(1, 0, 0), WATER);
	ZN_TEST_ASSERT(is_step(e.get_step(origin, 1, 0), Vector3i(1, 0, 0), 0, PathStep::ACTION_WALK, 1700));
	e.set(Vector3i(1, 1, 0), WATER);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// Low agents walk through it too. The step depends on the voxel above, because more water makes it too deep.
	for (const float height : { 0.4f, 0.8f, 1.f }) {
		e.reset();
		e.agent.can_swim = true;
		e.agent.height = height;
		e.set(Vector3i(1, 0, 0), WATER);
		e.set(Vector3i(1, 0, 1), WATER);
		for (int z = 0; z < 2; ++z) {
			const uint32_t cost = z == 0 ? 1700 : 2404;
			const Vector3i target(1, 0, z);
			const PathStep step = e.get_step(origin, 1, z);
			ZN_TEST_ASSERT(is_step(step, target, 0, PathStep::ACTION_WALK, cost));
			const Vector3i above(1, 1, z);
			ZN_TEST_ASSERT(e.steps.get_step_box(e.get_cell(origin), step).contains(above));
			e.set(above, WATER);
			ZN_TEST_ASSERT(e.get_cell(target).holds == 0);
			ZN_TEST_ASSERT(!e.has_step(origin, 1, z));
			e.set(above, AIR);
			// Below water that is above air, they stay dry
			e.set(target, AIR);
			e.set(above, WATER);
			ZN_TEST_ASSERT(e.has_step(origin, 1, z));
			e.set(target, WATER);
			e.set(above, AIR);
		}
		// Deep water at the corner of a diagonal step
		ZN_TEST_ASSERT(e.has_step(origin, 1, 1));
		e.set(Vector3i(1, 1, 0), WATER);
		ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
	}

	// Onto a wall, and from there into water on a cube. The step depends on what is above the highest feet.
	e.reset();
	e.agent.can_swim = true;
	e.agent.width = 0.3f;
	e.agent.height = 0.4f;
	e.agent.max_step_up = 1;
	e.set(origin, WALL_Z);
	e.set(Vector3i(1, 0, 0), CUBE);
	e.set(Vector3i(1, 1, 0), WATER);
	const PathStep step_into_water = e.get_step(origin, 1, 0);
	ZN_TEST_ASSERT(step_into_water.cell.position == Vector3i(1, 1, 0));
	ZN_TEST_ASSERT(step_into_water.action == PathStep::ACTION_STEP_UP);
	ZN_TEST_ASSERT(e.steps.get_step_box(e.get_cell(origin), step_into_water).contains(Vector3i(1, 2, 0)));
	e.set(Vector3i(1, 2, 0), WATER);
	ZN_TEST_ASSERT(!e.has_step(origin, 1, 0));

	// Diagonal steps that end above the water at a corner. The body leaves the corner before it meets the post, and
	// climbs from there onto the wall, so only its way tells that it was in the water.
	for (const float width : { 0.3f, 1.3f }) {
		for (const float height : { 0.4f, 0.8f, 1.f }) {
			e.reset();
			e.agent.can_swim = true;
			e.agent.width = width;
			e.agent.height = height;
			e.agent.max_step_up = 2;
			const int far = width < 1 ? 1 : 2;
			const Vector3i corner(far, 0, 0);
			e.set(Vector3i(far, 0, far), POST);
			e.set(Vector3i(far, 1, far), WALL_X);
			e.set(corner, WATER);
			const PathStep step = e.get_step(origin, 1, 1);
			ZN_TEST_ASSERT(step.cell.position == Vector3i(1, 2, 1));
			ZN_TEST_ASSERT(step.action == PathStep::ACTION_STEP_UP);
			e.set(corner + Vector3i(0, 1, 0), WATER);
			ZN_TEST_ASSERT(!e.has_step(origin, 1, 1));
		}
	}
}

void test_path_steps_costs() {
	StepExample e;
	const Vector3i origin;
	const Vector3i side(1, 0, 0);

	const auto get_side_cost = [&e, origin]() { return e.get_step(origin, 1, 0).cost; };

	// Ground: 1.0625 x 0.5, rounded up
	e.set(side, CARPET);
	ZN_TEST_ASSERT(get_side_cost() == 532);
	// Body: 0.3 counts as 1 for open voxels, but 12.345 x 0.3 is more
	e.set(side, BUSH);
	ZN_TEST_ASSERT(get_side_cost() == 1000);
	e.agent.group_costs[EXPENSIVE_GROUP] = 12345;
	ZN_TEST_ASSERT(get_side_cost() == 3704);
	// Also at the corners of a diagonal step: 1.414 x 3.7035
	ZN_TEST_ASSERT(e.get_step(origin, 1, 1).cost == 5237);
	// Both at once: the cubes of the ground are in group 0, like the air
	e.agent.group_costs[0] = 2000;
	ZN_TEST_ASSERT(get_side_cost() == 7407);
	e.set(side, AIR);
	ZN_TEST_ASSERT(get_side_cost() == 4000);

	// Nearby costs, one voxel away from the agent after the step
	for (const float width : { 0.6f, 2.f }) {
		const int far_x = width < 1 ? 3 : 4;
		for (const Vector3i pos : { Vector3i(far_x - 1, 0, 0),
									Vector3i(far_x - 1, -1, 1),
									Vector3i(1, 1, width < 1 ? 1 : 2),
									Vector3i(1, 2, -1),
									Vector3i(1, -2, 0),
									Vector3i(far_x, 0, 0),
									Vector3i(1, 0, -2) }) {
			e.reset();
			e.agent.width = width;
			ZN_TEST_ASSERT(get_side_cost() == 1000);
			e.set(pos, FORBIDDEN);
			// 1.8 high, so the head is in the voxel with y = 1. The last two are too far away.
			const bool is_near = pos.x < far_x && pos.z > -2 && pos.y < 2 && pos.y > -2;
			ZN_TEST_ASSERT(get_side_cost() == (is_near ? 8250 : 1000));
		}
	}

	// Limited, but never lower than what a path search expects
	e.reset();
	fill(e.agent.group_costs, std::numeric_limits<uint32_t>::max());
	ZN_TEST_ASSERT(get_side_cost() == 10000000);
	fill(e.agent.group_costs, 0u);
	ZN_TEST_ASSERT(get_side_cost() == 100);
}

void test_path_steps_narrow_gaps() {
	struct Gap {
		int width;
		int height;
		// Makes it half a voxel lower
		bool has_half_block;
		bool is_diagonal;
		bool is_passable;
	};
	const TestLibrary library;
	for (const Gap gap : { Gap{ 1, 5, false, false, false },
						   Gap{ 1, 3, false, false, false },
						   Gap{ 7, 2, false, false, false },
						   Gap{ 2, 2, false, false, false },
						   Gap{ 7, 3, true, false, false },
						   Gap{ 2, 3, false, false, true },
						   Gap{ 3, 4, true, false, true },
						   Gap{ 1, 5, false, true, false },
						   Gap{ 1, 3, false, true, false },
						   Gap{ 7, 2, false, true, false },
						   Gap{ 7, 3, true, true, false },
						   Gap{ 2, 3, false, true, true } }) {
		TestWorld world(library);
		fill_floor(world);
		world.box.for_each_cell([&](const Vector3i pos) {
			const bool in_wall = gap.is_diagonal ? pos.x + pos.z == 0 || pos.x + pos.z == 1 : pos.x == 0;
			if (!in_wall || pos.y < 0) {
				return;
			}
			const bool in_gap = pos.z >= -3 && pos.z < -3 + gap.width && pos.y < gap.height;
			if (!in_gap) {
				world.set_id(pos, CUBE);
			} else if (gap.has_half_block && pos.y == 0) {
				world.set_id(pos, BOTTOM_HALF);
			}
		});
		world.load(Vector3i(100, 0, 0), VoxelBuffer::DEPTH_16_BIT);

		PathAgent agent;
		agent.width = 2;
		agent.height = 3;
		PathVoxelReader reader;
		reader.start(world.data, library.path_voxels);
		PathSteps steps;
		steps.start(agent, library.path_voxels, reader);

		// Go everywhere
		StdVector<PathCell> cells;
		StdUnorderedSet<Vector3i> found;
		cells.push_back(steps.get_cell(Vector3i(-4, 0, -4)));
		found.insert(cells[0].position);
		ZN_TEST_ASSERT(cells[0].holds == PathCell::HOLD_GROUND);
		bool passed = false;
		for (unsigned int i = 0; i < cells.size(); ++i) {
			const PathCell cell = cells[i];
			passed = passed || (gap.is_diagonal ? cell.position.x + cell.position.z > 1 : cell.position.x > 0);

			FixedArray<PathStep, PathSteps::MAX_STEPS> results;
			const unsigned int count = steps.get_steps(cell, results);
			for (unsigned int j = 0; j < count; ++j) {
				const Vector3i target = results[j].cell.position;
				// Both ends and everything between them must be free, 2 or 3 voxels wide and 3 high
				const Vector3i min_pos(math::min(cell.position.x, target.x), 0, math::min(cell.position.z, target.z));
				const Vector3i max_pos(
						math::max(cell.position.x, target.x) + 2, 3, math::max(cell.position.z, target.z) + 2
				);
				Box3i::from_min_max(min_pos, max_pos).for_each_cell([&world](const Vector3i pos) { //
					ZN_TEST_ASSERT(world.get_id(pos) != CUBE);
				});
				if (found.insert(target).second) {
					cells.push_back(results[j].cell);
				}
			}
		}
		ZN_TEST_ASSERT(cells.size() > 20);
		ZN_TEST_ASSERT(passed == gap.is_passable);
	}
}

// While nothing carries the agent, it falls until something does. It must not get into a closed voxel then, which would
// not stop it. Nothing may be refused only because there is a closed voxel nearby.
void test_path_steps_beside_closed() {
	static constexpr int WALK_COUNT = 1000;
	StepExample e;
	const Vector3i origin;

	for (const bool along_x : { false, true }) {
		// As if the step always went along Z
		const auto turn = [along_x](const Vector3i pos) { return along_x ? Vector3i(pos.z, pos.y, pos.x) : pos; };
		const Vector3i target = turn(Vector3i(0, 0, 1));

		// The agent stands on the high part of stairs, and falls onto the low part before it reaches a cube
		const auto reset = [&e, &turn, along_x](const float width) {
			e.reset();
			e.world.box.for_each_cell([&e](const Vector3i pos) { e.set(pos, pos.y == -2 ? CUBE : AIR); });
			e.set(turn(Vector3i(0, -1, 0)), along_x ? STAIRS_NX : STAIRS_NZ);
			e.set(turn(Vector3i(1, -1, 2)), CUBE);
			e.agent.width = width;
			e.agent.max_step_up = 1;
		};
		// Tells if there is a step, which then must also work with a box
		const auto has_step = [&e, origin, target]() {
			const PathStep step = e.get_step(origin, target.x, target.z);
			if (step.cell.holds == 0) {
				return false;
			}
			ZN_TEST_ASSERT(is_step(step, target, 0, PathStep::ACTION_WALK, step.cost));
			const Reference reference(e.world, e.agent);
			Walker walker(e.world, reference);
			Vector3 position;
			for (int i = 0; i < WALK_COUNT; ++i) {
				const char *error =
						walker.walk(walker.get_position(origin, 0), walker.get_position(target, 0), position);
				if (error != nullptr) {
					print_line(format("Walk {}: {} at {}", i, error, position));
				}
				ZN_TEST_ASSERT(error == nullptr);
			}
			return true;
		};

		for (const float width : { 1.5131497f, 1.52f }) {
			reset(width);
			ZN_TEST_ASSERT(has_step());
			// Beside the low part
			e.set(turn(Vector3i(1, -1, 1)), CLOSED);
			ZN_TEST_ASSERT(!has_step());
			e.agent.can_pass_closed = true;
			ZN_TEST_ASSERT(has_step());
			ZN_TEST_ASSERT(e.get_step(origin, target.x, target.z).passes_closed);

			// It doesn't fall that deep
			reset(width);
			e.set(turn(Vector3i(1, -2, 1)), CLOSED);
			ZN_TEST_ASSERT(has_step());

			// The cube beside it stops the agent, and then carries it
			reset(width);
			e.set(turn(Vector3i(0, -1, 2)), CLOSED);
			ZN_TEST_ASSERT(has_step());
		}

		// Wide enough to reach the cube before it falls
		reset(1.55f);
		e.set(turn(Vector3i(1, -1, 1)), CLOSED);
		ZN_TEST_ASSERT(has_step());

		// Closed voxels in even ground
		reset(2.f);
		for (int z = 0; z < 3; ++z) {
			e.set(turn(Vector3i(0, -1, z)), CUBE);
			e.set(turn(Vector3i(1, -1, z)), CLOSED);
		}
		ZN_TEST_ASSERT(has_step());
	}
}

// The way of a diagonal step can be free although a box mover that slides along one axis would touch something at a
// corner. A liquid there may only be in the layer of the lower feet, like everywhere else.
void test_path_steps_liquid_at_corner() {
	StepExample e;
	const Vector3i lower(0, 0, 0);

	for (const int height : { 2, 3 }) {
		const Vector3i upper(1, height, -1);
		const auto reset = [&e, height]() {
			e.reset();
			// The agent stands on the post. The wall lifts it before it gets beside the other voxels at the corners, so
			// it only touches those above the post if it leaves the diagonal.
			e.set(Vector3i(1, 0, 1), POST);
			for (int y = 1; y < height; ++y) {
				e.set(Vector3i(1, y, 0), WALL_Z);
			}
			e.agent.width = 1.4f;
			e.agent.max_step_up = static_cast<float>(height) - 0.5f;
			e.agent.can_swim = true;
		};
		// Up and down again
		const auto get_step_count = [&e, lower, upper]() {
			const PathStep up = e.get_step(lower, upper.x, upper.z);
			const PathStep down = e.get_step(upper, lower.x, lower.z);
			ZN_TEST_ASSERT(up.cell.holds == 0 || up.cell.position == upper);
			ZN_TEST_ASSERT(down.cell.holds == 0 || down.cell.position == lower);
			return (up.cell.holds != 0 ? 1 : 0) + (down.cell.holds != 0 ? 1 : 0);
		};

		reset();
		ZN_TEST_ASSERT(get_step_count() == 2);
		for (const Vector3i corner : { Vector3i(0, 0, -1), Vector3i(2, 0, 1) }) {
			// In the layer of the lower feet
			reset();
			e.set(corner, WATER);
			ZN_TEST_ASSERT(get_step_count() == 2);
			// Above it, up to the layer of the upper feet
			for (int y = 1; y <= height; ++y) {
				reset();
				e.set(corner + Vector3i(0, y, 0), WATER);
				ZN_TEST_ASSERT(get_step_count() == 0);
			}
		}
	}
}

// Same if everything else is a slab, where steps are found in a quicker way that knows no liquids. It must not be taken
// if one of the corners has a liquid, even if the target and the way there have none.
void test_path_steps_liquid_at_corner_of_slabs() {
	StepExample e;
	const Vector3i lower(0, 0, 0);
	// All directions are quick without a liquid. Three of them have the column of the corner.
	static constexpr unsigned int DIRECTION_COUNT = 8;
	static constexpr unsigned int DIRECTIONS_AT_CORNER = 3;

	for (const int height : { 1, 2, 3 }) {
		const Vector3i upper(1, height, -1);
		const auto reset = [&e, height]() {
			e.reset();
			for (int y = 0; y < height; ++y) {
				e.set(Vector3i(1, y, -1), CUBE);
			}
			e.agent.width = 0.6f;
			e.agent.height = 2.9f;
			e.agent.max_step_up = static_cast<float>(height);
			e.agent.can_swim = true;
		};
		const auto check = [&e, lower, upper](const bool expected, const unsigned int expected_quick_steps) {
			const unsigned int quick_steps_before = e.steps.testing_get_quick_step_count();
			const PathStep up = e.get_step(lower, upper.x, upper.z);
			const PathStep down = e.get_step(upper, lower.x, lower.z);
			ZN_TEST_ASSERT((up.cell.holds != 0) == expected);
			ZN_TEST_ASSERT((down.cell.holds != 0) == expected);
			ZN_TEST_ASSERT(!expected || (up.cell.position == upper && down.cell.position == lower));
			ZN_TEST_ASSERT(e.steps.testing_get_quick_step_count() - quick_steps_before == 2 * expected_quick_steps);
		};

		reset();
		check(true, DIRECTION_COUNT);
		for (const Vector3i corner : { Vector3i(1, 0, 0), Vector3i(0, 0, -1) }) {
			for (int y = 0; y <= height; ++y) {
				reset();
				e.set(corner + Vector3i(0, y, 0), WATER);
				check(y == 0, DIRECTION_COUNT - DIRECTIONS_AT_CORNER);
			}
		}
	}
}

// Diagonal steps past a box that the agent only touches with an edge while it falls beside it
void test_path_steps_short_touch() {
	StepExample e;
	const auto has_step = [&e](const int width) {
		e.reset();
		e.world.box.for_each_cell([&e](const Vector3i pos) { e.set(pos, pos.y == -2 ? CUBE : AIR); });
		// The agent stands on the high part of the first ones. When it leaves that, it is at the edge of the high part
		// of the second ones, which are as high.
		e.set(Vector3i(0, -1, 1), STAIRS_PX);
		e.set(Vector3i(2, -1, 1), STAIRS_PX);
		e.agent.width = static_cast<float>(width) / UNIT;
		e.agent.max_step_up = 1;
		const PathStep step = e.get_step(Vector3i(), 1, -1);
		ZN_TEST_ASSERT(step.cell.holds == 0 || step.cell.position == Vector3i(1, -1, -1));
		return step.cell.holds != 0;
	};
	// It overlaps both axes of the second ones by `GROUND_OVERLAP` only at a single moment
	static constexpr int WIDTH = UNIT * 3 / 2 + 2 * GROUND_OVERLAP;
	// Never carries, so it is an obstacle
	ZN_TEST_ASSERT(!has_step(WIDTH - 2));
	ZN_TEST_ASSERT(!has_step(WIDTH));
	// Carries for a short time, so it is left behind like the first ones
	ZN_TEST_ASSERT(has_step(WIDTH + 2));
}

// At the end of a step down, the agent can still overlap the box it came from by about as much as a moved box is
// smaller than the agent. Then that could lie on the edge forever, so there must be no such step.
void test_path_steps_hanging_widths() {
	StepExample e;
	const auto get_step = [&e](const Vector3i from, const Vector3i direction) {
		const Vector3i to = from + direction;
		const PathStep step = e.get_step(from, to.x, to.z);
		Reference reference(e.world, e.agent);
		int64_t feet = 0;
		reference.look_around(from);
		const int holds = reference.get_holds(from, feet);
		bool found = false;
		for (const ReferenceStep &expected : reference.get_steps(from, holds, feet)) {
			if (expected.position.x == to.x && expected.position.z == to.z) {
				found = true;
				ZN_TEST_ASSERT(step.cell.position == expected.position && step.cell.height == expected.height);
			}
		}
		ZN_TEST_ASSERT(found == (step.cell.holds != 0));
		if (found) {
			Walker walker(e.world, reference);
			const Vector3 start = walker.get_position(from, static_cast<int>(feet - from.y * UNIT));
			const Vector3 end = walker.get_position(step.cell.position, step.cell.height);
			for (unsigned int i = 0; i < 20; ++i) {
				Vector3 position;
				ZN_TEST_ASSERT(walker.walk(start, end, position) == nullptr);
			}
		}
		return step;
	};
	// Half the width is 41 units more than a multiple of 1/16 voxel for those in the middle, and 40 for the one before
	const auto test_widths = [&e, &get_step](const float base_width, const Vector3i from, const Vector3i direction) {
		e.agent.width = base_width + 0.019f;
		const PathStep step = get_step(from, direction);
		ZN_TEST_ASSERT(step.cell.holds != 0 && step.cell.position.y == 0);
		for (const float more : { 0.0195f, 0.02f, 0.0201f, 0.0202f }) {
			e.agent.width = base_width + more;
			ZN_TEST_ASSERT(get_step(from, direction).cell.holds == 0);
		}
		// Here it is enough to be carried
		e.agent.width = base_width + 0.0203f;
		ZN_TEST_ASSERT(get_step(from, direction).cell.position.y == from.y);
	};

	const Vector3i origin(0, 2, 0);
	// At the end, the shelf it has left is above its head, or there would be no place to stand. Diagonal steps are only
	// possible to where the agent could climb back.
	struct Case {
		int id;
		Vector3i direction;
	};
	for (const Case &c : { Case{ SHELF, Vector3i(0, 0, -1) },
						   Case{ SHELF_NZ, Vector3i(0, 0, 1) },
						   Case{ SHELF_PX, Vector3i(-1, 0, 0) },
						   Case{ SHELF_NX, Vector3i(1, 0, 0) },
						   Case{ SHELF, Vector3i(-1, 0, -1) },
						   Case{ SHELF, Vector3i(1, 0, -1) },
						   Case{ SHELF_NZ, Vector3i(-1, 0, 1) },
						   Case{ SHELF_NZ, Vector3i(1, 0, 1) },
						   Case{ SHELF_PX, Vector3i(-1, 0, 1) },
						   Case{ SHELF_NX, Vector3i(1, 0, -1) },
						   Case{ SHELF_CORNER, Vector3i(-1, 0, -1) } }) {
		const Vector3i direction = c.direction;
		e.reset();
		e.agent.max_step_up = direction.x != 0 && direction.z != 0 ? 3 : 0.5f;
		e.set(origin + Vector3i(direction.x > 0 ? 1 : 0, 0, direction.z > 0 ? 1 : 0), c.id);
		test_widths(1, origin, direction);
	}

	// Nobody hangs at a shelf that was above the head all the time
	e.reset();
	e.set(origin, SHELF);
	e.agent.width = 1.02f;
	ZN_TEST_ASSERT(get_step(Vector3i(), Vector3i(0, 0, -1)).cell.holds != 0);
	// Also if it steps down from something else
	e.set(Vector3i(0, 0, 1), BOTTOM_HALF);
	e.set(Vector3i(1, 0, 1), BOTTOM_HALF);
	for (const float width : { 1.02f, 1.0201f, 1.0202f }) {
		e.agent.width = width;
		const PathStep step = get_step(Vector3i(), Vector3i(0, 0, -1));
		ZN_TEST_ASSERT(step.cell.holds != 0 && step.cell.height == 0);
	}

	// It can touch the edge of something it has left if that is as high as the ground
	e.reset();
	for (const int x : { 0, 1 }) {
		e.set(Vector3i(x, 0, 1), CUBE);
		e.set(Vector3i(x, 0, -1), BOTTOM_HALF);
	}
	e.set(Vector3i(0, 0, 0), SHELF_LOW);
	for (const float width : { 1.02f, 1.0201f, 1.0202f }) {
		e.agent.width = width;
		const PathStep step = get_step(Vector3i(0, 1, 0), Vector3i(0, 0, -1));
		ZN_TEST_ASSERT(step.cell.holds != 0 && step.cell.position.y == 0 && step.cell.height == UNIT / 2);
	}

	// A low agent falls in front of a block and goes on below it. What is above its head there is lower than where it
	// started, but it was never on that.
	e.reset();
	e.agent.height = 0.3f;
	e.agent.max_step_up = 0.5f;
	for (const int x : { 0, 1 }) {
		e.set(Vector3i(x, 0, 1), CUBE);
		e.set(Vector3i(x, 0, 0), BOTTOM_HALF);
		e.set(Vector3i(x, 1, -1), BLOCK_BEHIND_GAP);
	}
	for (const int room : { LOW_ROOM, LOW_ROOM_SIDE }) {
		e.set(Vector3i(0, 0, -1), room);
		e.set(Vector3i(1, 0, -1), room == LOW_ROOM ? LOW_ROOM : BOTTOM_HALF);
		for (const float width : { 1.02f, 1.0201f, 1.0202f }) {
			e.agent.width = width;
			const PathStep step = get_step(Vector3i(0, 1, 0), Vector3i(0, 0, -1));
			ZN_TEST_ASSERT(step.cell.holds != 0 && step.cell.position.y == 0 && step.cell.height == UNIT / 2);
		}
	}

	// A shelf beside the way that is touched by that much all the time never carries, so it is in the way of a fall
	for (const int side : { SHELF_NX, SHELF_PX }) {
		for (const int first_z : { -1, 0 }) {
			e.reset();
			// Ends before the next cell, so the agent doesn't touch it there
			for (const int x : { 0, 1 }) {
				e.set(Vector3i(x, 1, 1), CUBE);
			}
			e.agent.height = 1.2f;
			const Vector3i direction(0, 0, -1);
			const auto set_shelf = [&e, side, first_z](const int id) {
				for (int z = -1; z <= first_z; ++z) {
					e.set(Vector3i(side == SHELF_NX ? 0 : 1, 1, z), id);
				}
			};
			for (const float width : { 1.019f, 1.0195f, 1.02f, 1.0201f, 1.0202f }) {
				e.agent.width = width;
				set_shelf(AIR);
				const PathStep step = get_step(origin, direction);
				ZN_TEST_ASSERT(step.cell.holds != 0 && step.cell.position.y == 0);
				set_shelf(side);
				ZN_TEST_ASSERT(get_step(origin, direction).cell.holds == 0);
			}
			// Here it falls onto the shelf
			e.agent.width = 1.0203f;
			ZN_TEST_ASSERT(get_step(origin, direction).cell.position.y == 1);
		}
	}

	// From a cube over a wall
	e.reset();
	e.set(Vector3i(1, 2, 0), CUBE);
	e.set(Vector3i(0, 2, 0), WALL_Z);
	test_widths(0.75f, Vector3i(1, 3, 0), Vector3i(-1, 0, 0));
	e.reset();
	e.set(Vector3i(-1, 2, 0), CUBE);
	e.set(Vector3i(0, 2, 0), LADDER_WITH_BOX);
	test_widths(0.75f, Vector3i(-1, 3, 0), Vector3i(1, 0, 0));

	// Without the wall, the edge of the cube is between two columns, so the agent doesn't touch it in the next one. The
	// quicker way for shapes that are as wide as voxels can rely on that.
	e.set(Vector3i(0, 2, 0), AIR);
	const unsigned int quick_step_count = e.steps.testing_get_quick_step_count();
	for (const float width : { 0.77f, 0.7701f, 0.7702f }) {
		e.agent.width = width;
		ZN_TEST_ASSERT(get_step(Vector3i(-1, 3, 0), Vector3i(1, 0, 0)).cell.holds != 0);
	}
	ZN_TEST_ASSERT(e.steps.testing_get_quick_step_count() > quick_step_count);

	// Nobody hangs at the high part of stairs, because the low part is as wide as a voxel and carries the agent. It has
	// no place there if it still touches the high part.
	e.reset();
	e.set(Vector3i(0, 0, 0), STAIRS_PZ);
	e.agent.max_step_up = 1;
	for (const float width : { 1.019f, 1.0195f, 1.02f, 1.0202f }) {
		e.agent.width = width;
		ZN_TEST_ASSERT(get_step(Vector3i(0, 1, 0), Vector3i(0, 0, -1)).cell.holds == 0);
	}
	e.agent.width = 1;
	ZN_TEST_ASSERT(get_step(Vector3i(0, 1, 0), Vector3i(0, 0, -1)).cell.holds != 0);

	// The edge of the box and the width are both rounded. Together that is almost one unit, so here 40 are too many.
	e.reset();
	e.set(origin, SHELF_OFF_GRID);
	e.agent.width = 1.01977f;
	ZN_TEST_ASSERT(get_step(origin, Vector3i(0, 0, -1)).cell.holds == 0);
}

void test_path_steps_far_away() {
	const TestLibrary library;
	PathAgent agent;
	agent.width = 1.4f;
	agent.can_climb = true;
	agent.can_swim = true;
	for (const Vector3i offset : { Vector3i(1 << 24, -(1 << 24), 1 << 20),
								   Vector3i(-(1 << 28), 1 << 28, (1 << 28) + 16),
								   Vector3i((1 << 29) - 48, (1 << 29) - 48, -(1 << 29) + 48) }) {
		RandomPCG rng;
		rng.seed(offset.x);
		TestWorld world(library);
		fill_world(world, rng, WORLD_DENSE);
		TestWorld far_world(library, offset);
		far_world.ids = world.ids;
		world.load(Vector3i(-1, 0, 0), VoxelBuffer::DEPTH_16_BIT);
		far_world.load(Vector3i(-1, 0, 0), VoxelBuffer::DEPTH_16_BIT);

		PathVoxelReader reader;
		PathVoxelReader far_reader;
		reader.start(world.data, library.path_voxels);
		far_reader.start(far_world.data, library.path_voxels);
		PathSteps steps;
		PathSteps far_steps;
		steps.start(agent, library.path_voxels, reader);
		far_steps.start(agent, library.path_voxels, far_reader);

		unsigned int step_count = 0;
		world.box.for_each_cell([&](const Vector3i pos) {
			const PathCell cell = steps.get_cell(pos);
			const PathCell far_cell = far_steps.get_cell(pos + offset);
			ZN_TEST_ASSERT(far_cell.position == pos + offset);
			ZN_TEST_ASSERT(cell.height == far_cell.height && cell.holds == far_cell.holds);
			FixedArray<PathStep, PathSteps::MAX_STEPS> a;
			FixedArray<PathStep, PathSteps::MAX_STEPS> b;
			const unsigned int count = steps.get_steps(cell, a);
			ZN_TEST_ASSERT(far_steps.get_steps(far_cell, b) == count);
			step_count += count;
			for (unsigned int i = 0; i < count; ++i) {
				ZN_TEST_ASSERT(b[i].cell.position == a[i].cell.position + offset);
				ZN_TEST_ASSERT(b[i].cell.height == a[i].cell.height && b[i].cell.holds == a[i].cell.holds);
				ZN_TEST_ASSERT(b[i].cost == a[i].cost && b[i].action == a[i].action);
			}
		});
		ZN_TEST_ASSERT(step_count > 200);
	}
}

void test_path_steps_keeps_buffers() {
	const TestLibrary library;
	RandomPCG rng;
	rng.seed(1);
	TestWorld world(library);
	fill_world(world, rng, WORLD_DENSE);
	world.load(Vector3i(100, 0, 0), VoxelBuffer::DEPTH_8_BIT);

	PathVoxelReader reader;
	PathSteps steps;
	size_t capacity = 0;
	for (unsigned int i = 0; i < 4; ++i) {
		PathAgent agent;
		// The larger one comes first
		agent.width = i % 2 == 0 ? 3.f : 1.f;
		agent.height = i % 2 == 0 ? 3.f : 1.f;
		reader.start(world.data, library.path_voxels);
		steps.start(agent, library.path_voxels, reader);
		world.box.for_each_cell([&steps](const Vector3i pos) {
			FixedArray<PathStep, PathSteps::MAX_STEPS> results;
			steps.get_steps(steps.get_cell(pos), results);
		});
		reader.finish();
		const size_t new_capacity = steps.get_capacity() + reader.get_capacity();
		ZN_TEST_ASSERT(i == 0 || new_capacity == capacity);
		capacity = new_capacity;
	}
	ZN_TEST_ASSERT(capacity > 0);
}

// Changes voxels outside of the box that is said to contain everything that matters
void test_path_steps_box() {
	StepExample e;
	RandomPCG rng;
	rng.seed(5);
	const Box3i box = e.world.box;
	unsigned int step_count = 0;
	for (unsigned int i = 0; i < 40; ++i) {
		e.agent.width = 0.5f + 0.5f * rng.rand(4);
		e.agent.height = 0.7f + 0.6f * rng.rand(3);
		e.agent.max_step_up = 0.5f * rng.rand(3);
		e.agent.max_drop = 0.7f * rng.rand(4);
		e.agent.can_climb = rng.rand(2) == 0;
		e.agent.can_swim = rng.rand(2) == 0;

		const auto change_voxels = [&](const Box3i kept_box) {
			box.for_each_cell([&](const Vector3i pos) {
				if (!kept_box.contains(pos)) {
					const int floor_id = rng.rand(5) == 0 ? AIR : BOTTOM_HALF;
					e.set(pos, pos.y == -1 ? floor_id : (rng.rand(12) == 0 ? get_random_id(rng) : AIR));
				}
			});
		};
		change_voxels(Box3i());

		// Find a place to stand
		PathCell cell;
		for (unsigned int j = 0; j < 100 && cell.holds == 0; ++j) {
			cell = e.get_cell(Vector3i(static_cast<int>(rng.rand(5)) - 2, static_cast<int>(rng.rand(3)) - 1, 0));
		}
		FixedArray<PathStep, PathSteps::MAX_STEPS> a;
		const unsigned int count = e.steps.get_steps(cell, a);
		step_count += count;
		const Box3i steps_box = e.steps.get_steps_box(cell);
		ZN_TEST_ASSERT(steps_box.contains(cell.position));

		for (unsigned int j = 0; j < 3; ++j) {
			change_voxels(steps_box);
			e.start();
			FixedArray<PathStep, PathSteps::MAX_STEPS> b;
			ZN_TEST_ASSERT(e.steps.get_steps(cell, b) == count);
			for (unsigned int k = 0; k < count; ++k) {
				ZN_TEST_ASSERT(a[k].cell.position == b[k].cell.position && a[k].cell.height == b[k].cell.height);
				ZN_TEST_ASSERT(a[k].cell.holds == b[k].cell.holds && a[k].cost == b[k].cost);
			}
		}
	}
	ZN_TEST_ASSERT(step_count > 60);
}

void test_path_steps_invalid_agents() {
	StepExample e;
	e.set(Vector3i(1, 0, 0), CUBE);
	e.set(Vector3i(-1, -1, 0), AIR);
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();

	struct Values {
		float width;
		float height;
		float max_step_up;
		float max_drop;
	};
	const Values lowest{ 0.1f, 0.1f, 0, 0 };
	const Values highest{ 8, 16, 8, 64 };

	const auto get_steps = [&e](const Values values, FixedArray<PathStep, PathSteps::MAX_STEPS> &out_steps) {
		e.agent.width = values.width;
		e.agent.height = values.height;
		e.agent.max_step_up = values.max_step_up;
		e.agent.max_drop = values.max_drop;
		const PathCell cell = e.get_cell(Vector3i(0, 0, 0));
		return cell.holds == 0 ? 0 : e.steps.get_steps(cell, out_steps);
	};

	for (const bool use_highest : { false, true }) {
		const Values limit = use_highest ? highest : lowest;
		FixedArray<PathStep, PathSteps::MAX_STEPS> expected_steps;
		const unsigned int expected_count = get_steps(limit, expected_steps);
		const int expected_columns = use_highest ? 8 : 1;
		ZN_TEST_ASSERT(e.steps.get_column_count() == expected_columns);
		for (const float value : { nan, -inf, -1.f, -1e30f, inf, 1e30f, 1000.f }) {
			if ((value > 0) != use_highest) {
				continue;
			}
			FixedArray<PathStep, PathSteps::MAX_STEPS> results;
			ZN_TEST_ASSERT(get_steps(Values{ value, value, value, value }, results) == expected_count);
			ZN_TEST_ASSERT(e.steps.get_column_count() == expected_columns);
			for (unsigned int i = 0; i < expected_count; ++i) {
				ZN_TEST_ASSERT(results[i].cell.position == expected_steps[i].cell.position);
				ZN_TEST_ASSERT(results[i].cost == expected_steps[i].cost);
			}
		}
	}

	// Without `start`
	PathSteps steps;
	FixedArray<PathStep, PathSteps::MAX_STEPS> results;
	ZN_TEST_ASSERT(steps.get_steps(PathCell(), results) == 0);
}

void test_path_steps_random_worlds() {
	const TestLibrary library;
	RandomPCG rng;
	rng.seed(271828);
	PathVoxelReader reader;
	PathVoxelReader general_reader;
	PathSteps steps;
	PathSteps general_steps;
	general_steps.testing_set_quick_steps_enabled(false);

	FixedArray<int, 5> action_counts;
	fill(action_counts, 0);
	unsigned int cell_count = 0;
	unsigned int error_count = 0;
	unsigned int walk_count = 0;
	unsigned int climb_count = 0;
	unsigned int walk_error_count = 0;
	unsigned int move_count = 0;
	unsigned int world_index = 0;

	for (const float width : { 0.6f, 1.f, 1.4f, 2.f, 3.f }) {
		for (const float height : { 1.f, 1.8f, 2.f, 3.f }) {
			for (unsigned int style = 0; style < WORLD_STYLE_COUNT; ++style) {
				TestWorld world(library);
				fill_world(world, rng, static_cast<WorldStyle>(style));
				if (rng.rand(4) == 0) {
					// Cut off by the bounds
					world.data.set_bounds(Box3i(Vector3i(-32, -32, -32), Vector3i(35, 64, 64)));
				}
				world.load(
						rng.rand(2) == 0 ? Vector3i(-1, 0, 0) : Vector3i(100, 0, 0),
						rng.rand(2) == 0 ? VoxelBuffer::DEPTH_8_BIT : VoxelBuffer::DEPTH_16_BIT
				);

				PathAgent agent;
				agent.width = width;
				agent.height = height;
				agent.can_climb = rng.rand(2) == 0;
				agent.can_swim = rng.rand(2) == 0;
				agent.can_pass_closed = rng.rand(3) == 0;
				agent.max_step_up = rng.rand(3) == 0 ? 1.f : 0.5f;
				agent.max_drop = rng.rand(3) == 0 ? 1.3f : 3.f;
				agent.refused_groups = rng.rand(4) != 0 ? 1 << REFUSED_GROUP : 0;
				agent.group_costs[EXPENSIVE_GROUP] = 12345;
				if (world_index % 3 == 0) {
					agent.group_costs[0] = 1500;
				}

				reader.start(world.data, library.path_voxels);
				steps.start(agent, library.path_voxels, reader);
				general_reader.start(world.data, library.path_voxels);
				general_steps.start(agent, library.path_voxels, general_reader);
				Reference reference(world, agent);
				Walker walker(world, reference);

				world.box.for_each_cell([&](const Vector3i pos) {
					const PathCell cell = steps.get_cell(pos);
					int64_t feet = 0;
					reference.look_around(pos);
					const int holds = reference.get_holds(pos, feet);
					const int relative_feet = static_cast<int>(feet - static_cast<int64_t>(pos.y) * UNIT);
					if (cell.position != pos || cell.holds != holds || (holds != 0 && cell.height != relative_feet)) {
						++error_count;
						if (error_count < 10) {
							print_line(
									format("Cell {} world {}: {} {}, expected {} {}",
										   pos,
										   world_index,
										   cell.holds,
										   cell.height,
										   holds,
										   relative_feet)
							);
						}
						return;
					}
					// All cells are compared, but steps only of some, because the reference is slow
					if (holds == 0 || rng.rand(100) >= 25) {
						return;
					}
					++cell_count;
					const StdVector<ReferenceStep> expected_steps = reference.get_steps(pos, holds, feet);
					for (const ReferenceStep &step : expected_steps) {
						const bool is_climbing = step.action >= PathStep::ACTION_CLIMB;
						++(is_climbing ? climb_count : walk_count);
						const Vector3 start = walker.get_position(pos, relative_feet);
						const Vector3 target = walker.get_position(step.position, step.height);
						Vector3 position;
						const char *error = is_climbing ? walker.climb(start, target, position)
														: walker.walk(start, target, position);
						if (error != nullptr) {
							++walk_error_count;
							if (walk_error_count < 10) {
								print_line(
										format("Walk from {} to {} in world {}: {} at {}. Size {} {} S {} D {}",
											   start,
											   target,
											   world_index,
											   error,
											   position,
											   width,
											   height,
											   agent.max_step_up,
											   agent.max_drop)
								);
							}
						}
					}
					for (PathSteps *tested_steps : { &steps, &general_steps }) {
						FixedArray<PathStep, PathSteps::MAX_STEPS> results;
						const unsigned int count = tested_steps->get_steps(cell, results);
						bool equal = count == expected_steps.size();
						for (unsigned int i = 0; i < count && equal; ++i) {
							const PathStep &a = results[i];
							const ReferenceStep &b = expected_steps[i];
							equal = a.cell.position == b.position && a.cell.height == b.height &&
									a.cell.holds == b.holds && a.action == b.action &&
									a.passes_closed == b.passes_closed && a.cost == b.cost;
							++action_counts[a.action];
						}
						if (!equal) {
							++error_count;
							if (error_count < 10) {
								print_line(
										format("Steps from {} world {} quick {} size {} {} S {} D {}",
											   pos,
											   world_index,
											   tested_steps == &steps,
											   width,
											   height,
											   agent.max_step_up,
											   agent.max_drop)
								);
								for (unsigned int i = 0; i < count; ++i) {
									const PathStep &a = results[i];
									print_line(
											format("  got {} h {} holds {} action {} closed {} cost {}",
												   a.cell.position,
												   a.cell.height,
												   a.cell.holds,
												   int(a.action),
												   a.passes_closed,
												   a.cost)
									);
								}
								for (const ReferenceStep &b : expected_steps) {
									print_line(
											format("  expected {} h {} holds {} action {} closed {} cost {}",
												   b.position,
												   b.height,
												   b.holds,
												   b.action,
												   b.passes_closed,
												   b.cost)
									);
								}
							}
						}
					}
				});
				move_count += walker.move_count;
				++world_index;
			}
		}
	}
	print_line(
			format("Path steps: {} cells, {} quick steps, actions {} {} {} {} {}",
				   cell_count,
				   steps.testing_get_quick_step_count(),
				   action_counts[0],
				   action_counts[1],
				   action_counts[2],
				   action_counts[3],
				   action_counts[4])
	);
	print_line(
			format("Walked {} steps, climbed {} with {} moves, {} failed",
				   walk_count,
				   climb_count,
				   move_count,
				   walk_error_count)
	);
	ZN_TEST_ASSERT(error_count == 0);
	ZN_TEST_ASSERT(walk_error_count == 0);
	// The worlds must have all of it
	ZN_TEST_ASSERT(general_steps.testing_get_quick_step_count() == 0);
	ZN_TEST_ASSERT(steps.testing_get_quick_step_count() > 1000);
	for (const int count : action_counts) {
		ZN_TEST_ASSERT(count > 200);
	}
}

} // namespace zylann::voxel::tests
