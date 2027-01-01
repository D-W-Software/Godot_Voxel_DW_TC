#include "test_path_search.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_box_mover.h"
#include "../../terrain/pathfinding/path_search.h"
#include "../../terrain/pathfinding/path_voxels_cache.h"
#include "../../terrain/pathfinding/voxel_path_table.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/io/log.h"
#include "../../util/math/conv.h"
#include "../../util/memory/memory.h"
#include "../../util/profiling_clock.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr int UNIT = 4096;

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
	HALF,
	STAIRS_PX,
	STAIRS_NX,
	FENCE,
	LADDER,
	WATER,
	DOOR,
	FORBIDDEN,
	MUD,
	ROAD,
	PLANT,
	OTHER_CUBE,
	TEST_VOXEL_COUNT
};

constexpr int OTHER_GROUP = 5;

StdVector<TestVoxel> make_test_voxels() {
	StdVector<TestVoxel> v;
	v.resize(TEST_VOXEL_COUNT);
	const TestBox cube{ { 0, 0, 0 }, { 1, 1, 1 } };
	const TestBox half{ { 0, 0, 0 }, { 1, 0.5, 1 } };
	v[CUBE].boxes = { cube };
	v[HALF].boxes = { half };
	v[STAIRS_PX].boxes = { half, { { 0.5, 0.5, 0 }, { 1, 1, 1 } } };
	v[STAIRS_NX].boxes = { half, { { 0, 0.5, 0 }, { 0.5, 1, 1 } } };
	v[FENCE].boxes = { { { 0.375, 0, 0.375 }, { 0.625, 1, 0.625 } } };
	v[LADDER].kind = VoxelPathTable::KIND_CLIMBABLE;
	v[WATER].kind = VoxelPathTable::KIND_LIQUID;
	v[DOOR].kind = VoxelPathTable::KIND_CLOSED;
	v[FORBIDDEN].kind = VoxelPathTable::KIND_FORBIDDEN;
	v[MUD].boxes = { cube };
	v[ROAD].boxes = { cube };
	v[OTHER_CUBE].boxes = { cube };
	v[OTHER_CUBE].group = OTHER_GROUP;
	return v;
}

// Meaning of voxels, with costs that can be changed
struct TestLibrary {
	StdVector<TestVoxel> voxels = make_test_voxels();
	Ref<VoxelMesherBlocky> mesher;
	std::shared_ptr<const PathVoxels> path_voxels;

	TestLibrary() {
		Ref<VoxelBlockyLibrary> library;
		library.instantiate();
		for (const TestVoxel &voxel : voxels) {
			StdVector<AABB> aabbs;
			for (const TestBox &box : voxel.boxes) {
				const Vector3 min(box.min[0], box.min[1], box.min[2]);
				aabbs.push_back(AABB(min, Vector3(box.max[0], box.max[1], box.max[2]) - min));
			}
			Ref<VoxelBlockyModelEmpty> model;
			model.instantiate();
			model->set_collision_aabbs(to_span(aabbs));
			library->add_model(model);
		}
		library->bake();
		mesher.instantiate();
		mesher->set_library(library);
		update();
	}

	void update() {
		Ref<VoxelPathTable> table;
		table.instantiate();
		for (unsigned int id = 0; id < voxels.size(); ++id) {
			const TestVoxel &voxel = voxels[id];
			table->set_voxel_kind(id, voxel.kind);
			table->set_voxel_group(id, voxel.group);
			table->set_voxel_cost(id, voxel.cost);
			table->set_voxel_nearby_cost(id, voxel.nearby_cost);
		}
		PathVoxelsCache cache;
		path_voxels = cache.get(mesher.ptr(), table->get_shared_settings());
		ZN_TEST_ASSERT(path_voxels != nullptr);
	}

	// Values from 0.1 to 100. Low and high ones are equally likely.
	static float get_random_cost(RandomPCG &rng) {
		return math::clamp(std::pow(10.f, rng.randf() * 3.f - 1.f), 0.1f, 100.f);
	}

	void set_random_costs(RandomPCG &rng) {
		const int style = rng.rand(4);
		for (TestVoxel &voxel : voxels) {
			voxel.cost = 1;
			voxel.nearby_cost = 0;
			if (style == 1) {
				voxel.cost = 0.5f + 0.5f * rng.rand(4);
			} else if (style == 2) {
				voxel.cost = get_random_cost(rng);
			} else if (style == 3) {
				voxel.cost = rng.rand(3) == 0 ? get_random_cost(rng) : 1.f;
				voxel.nearby_cost = rng.rand(5) == 0 ? get_random_cost(rng) : 0.f;
			}
		}
		update();
	}
};

// Voxels in loaded blocks. Everything that is not set is air.
struct TestWorld {
	static constexpr int MISSING = -1;

	TestLibrary &library;
	VoxelData data;
	// Added to all positions
	const Vector3i offset;

	TestWorld(TestLibrary &p_library, const Box3i block_box, const Vector3i p_offset = Vector3i()) :
			library(p_library), offset(p_offset) {
		data.set_bounds(Box3i(block_box.position * BLOCK_SIZE + offset, block_box.size * BLOCK_SIZE));
		data.set_streaming_enabled(true);
		block_box.for_each_cell([this](const Vector3i bpos) { load_block(bpos); });
	}

	void load_block(const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels->create(Vector3iUtil::create(BLOCK_SIZE));
		ZN_TEST_ASSERT(data.try_set_block(bpos + data.voxel_to_block(offset), VoxelDataBlock(voxels, 0)));
	}

	void set(const Vector3i pos, const int id) {
		ZN_TEST_ASSERT(data.try_set_voxel(id, pos + offset, VoxelBuffer::CHANNEL_TYPE));
	}

	void fill(const Box3i box, const int id) {
		box.for_each_cell([this, id](const Vector3i pos) { set(pos, id); });
	}

	int get(const Vector3i pos) const {
		const Vector3i data_pos = pos + offset;
		if (!data.get_bounds().contains(data_pos) || !data.has_block(data.voxel_to_block(data_pos), 0)) {
			return MISSING;
		}
		VoxelSingleValue defval;
		defval.i = AIR;
		return data.get_voxel(data_pos, VoxelBuffer::CHANNEL_TYPE, defval).i;
	}
};

struct Searcher {
	PathSearch search;
	PathSearchSettings settings;

	PathResult find(const TestWorld &world, const Vector3 from, const Vector3 to, const int part_size = 1 << 30) {
		const Vector3 offset = to_vec3(world.offset);
		search.start(world.data, world.library.path_voxels, settings, from + offset, to + offset);
		// Each part visits something, so this ends
		unsigned int part_count = 0;
		while (!search.run(part_size)) {
			++part_count;
			ZN_TEST_ASSERT_V(part_count <= static_cast<unsigned int>(settings.max_visited_cells), PathResult());
		}
		ZN_TEST_ASSERT_V(!search.is_running(), PathResult());
		ZN_TEST_ASSERT_V(search.testing_get_late_improvement_count() == 0, PathResult());
		return search.get_result();
	}
};

bool operator==(const PathResult &a, const PathResult &b) {
	if (a.status != b.status || a.cost != b.cost || a.points.size() != b.points.size() ||
		a.visited_cell_count != b.visited_cell_count || a.searched_box != b.searched_box || a.path_box != b.path_box) {
		return false;
	}
	for (size_t i = 0; i < a.points.size(); ++i) {
		const PathResult::Point &pa = a.points[i];
		const PathResult::Point &pb = b.points[i];
		if (pa.cell.position != pb.cell.position || pa.cell.height != pb.cell.height || pa.action != pb.action ||
			pa.cell.holds != pb.cell.holds || pa.passes_closed != pb.passes_closed) {
			return false;
		}
	}
	return true;
}

unsigned int count_actions(const PathResult &result, const PathStep::Action action) {
	unsigned int count = 0;
	for (const PathResult::Point &point : result.points) {
		count += point.action == action ? 1 : 0;
	}
	return count;
}

Vector3 get_point(const PathResult &result, const unsigned int index) {
	const PathCell &cell = result.points[index].cell;
	const real_t half_size = 0.5 * result.column_count;
	return Vector3(
			cell.position.x + half_size,
			cell.position.y + static_cast<real_t>(cell.height) / UNIT,
			cell.position.z + half_size
	);
}

const Box3i SMALL_BLOCK_BOX(Vector3i(-1, -1, -1), Vector3i(2, 2, 2));

// A floor with its top at 0
void fill_floor(TestWorld &world) {
	const Box3i box = world.data.get_bounds();
	world.fill(Box3i(Vector3i(box.position.x, -1, box.position.z), Vector3i(box.size.x, 1, box.size.z)), CUBE);
}

} // namespace

// Ways that only an agent with a certain ability can take
void test_path_search_examples() {
	TestLibrary library;
	const Vector3 from(-5.5, 0, 0.5);
	const Vector3 to(6.5, 0, 0.5);
	Searcher s;

	{
		// Round a wall. It is open at one end only.
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		world.fill(Box3i(Vector3i(0, 0, -16), Vector3i(1, 2, 19)), CUBE);
		const PathResult result = s.find(world, from, to);
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		// 12 to the right and 3 aside, but not diagonally past the corner of the wall
		ZN_TEST_ASSERT(result.cost == 2 * 3 * 1414 + 6 * 1000);
		ZN_TEST_ASSERT(result.points.size() == 13);
		ZN_TEST_ASSERT(get_point(result, 0) == from && get_point(result, 12) == to);
		ZN_TEST_ASSERT(count_actions(result, PathStep::ACTION_WALK) == 13);

		// Through a gap in it
		world.fill(Box3i(Vector3i(0, 0, 0), Vector3i(1, 2, 1)), AIR);
		ZN_TEST_ASSERT(s.find(world, from, to).cost == 12000);
		s.settings.agent.width = 1.5;
		const PathResult wide_result = s.find(world, from + Vector3(0.5, 0, 0.5), to + Vector3(0.5, 0, 0.5));
		ZN_TEST_ASSERT(wide_result.status == PathResult::STATUS_FOUND && wide_result.cost > 12000);
		world.fill(Box3i(Vector3i(0, 0, 3), Vector3i(1, 2, 13)), CUBE);
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		s.settings.agent.width = 0.6f;
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_FOUND);
		s.settings.agent.height = 2.1f;
		world.set(Vector3i(0, 2, 0), CUBE);
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		s.settings.agent.height = 1.8f;
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_FOUND);

		// Through a door
		world.fill(Box3i(Vector3i(0, 0, 0), Vector3i(1, 2, 1)), DOOR);
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		s.settings.agent.can_pass_closed = true;
		const PathResult door_result = s.find(world, from, to);
		ZN_TEST_ASSERT(door_result.status == PathResult::STATUS_FOUND && door_result.points.size() == 13);
		for (unsigned int i = 0; i < 13; ++i) {
			ZN_TEST_ASSERT(door_result.points[i].passes_closed == (i == 6));
		}
		s.settings.agent.can_pass_closed = false;
	}
	{
		// Over a wall with half blocks and stairs beside it
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		world.fill(Box3i(Vector3i(0, 0, -16), Vector3i(1, 2, 32)), CUBE);
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		world.fill(Box3i(Vector3i(-3, 0, 0), Vector3i(1, 1, 1)), HALF);
		world.fill(Box3i(Vector3i(-2, 0, 0), Vector3i(2, 1, 1)), CUBE);
		world.set(Vector3i(-1, 1, 0), STAIRS_PX);
		const PathResult result = s.find(world, from, to);
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		ZN_TEST_ASSERT(count_actions(result, PathStep::ACTION_STEP_UP) == 3);
		ZN_TEST_ASSERT(count_actions(result, PathStep::ACTION_DROP) == 1);
		// Two up and two down
		ZN_TEST_ASSERT(result.cost == 12000 + 4000);
		s.settings.agent.max_step_up = 0.4f;
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		s.settings.agent.max_step_up = 0.5f;
	}
	{
		// Up a ladder, and down a hill
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		world.fill(Box3i(Vector3i(0, 0, -16), Vector3i(1, 5, 32)), CUBE);
		world.fill(Box3i(Vector3i(1, 0, -16), Vector3i(3, 3, 32)), CUBE);
		world.fill(Box3i(Vector3i(-1, 0, 0), Vector3i(1, 5, 1)), LADDER);
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		s.settings.agent.can_climb = true;
		const PathResult result = s.find(world, from, to);
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		ZN_TEST_ASSERT(count_actions(result, PathStep::ACTION_CLIMB) >= 4);
		ZN_TEST_ASSERT(count_actions(result, PathStep::ACTION_DROP) == 2);
		ZN_TEST_ASSERT(result.cost == 12000 + 10000);
		s.settings.agent.max_drop = 2.5;
		const PathResult partial_result = s.find(world, from, to);
		ZN_TEST_ASSERT(partial_result.status == PathResult::STATUS_PARTIAL);
		// It gets down to the first part of the hill
		ZN_TEST_ASSERT(partial_result.points.back().cell.position == Vector3i(3, 3, 0));
		s.settings.agent.max_drop = 3;
		s.settings.agent.can_climb = false;
	}
	{
		// Across water
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		world.fill(Box3i(Vector3i(-2, -1, -16), Vector3i(4, 1, 32)), WATER);
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		s.settings.agent.can_swim = true;
		const PathResult result = s.find(world, from, to);
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		ZN_TEST_ASSERT(count_actions(result, PathStep::ACTION_SWIM) >= 4);
		s.settings.agent.can_swim = false;
	}
	{
		// Costs, forbidden voxels and groups
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		world.fill(Box3i(Vector3i(0, -1, -3), Vector3i(1, 1, 6)), MUD);
		ZN_TEST_ASSERT(s.find(world, from, to).cost == 12000);
		library.voxels[MUD].cost = 2;
		library.update();
		// Going round it costs more
		ZN_TEST_ASSERT(s.find(world, from, to).cost == 13000);
		library.voxels[MUD].cost = 50;
		library.update();
		ZN_TEST_ASSERT(s.find(world, from, to).cost == 2 * 3 * 1414 + 6 * 1000);
		world.fill(Box3i(Vector3i(0, -1, -16), Vector3i(1, 1, 32)), OTHER_CUBE);
		ZN_TEST_ASSERT(s.find(world, from, to).cost == 12000);
		s.settings.agent.group_costs[OTHER_GROUP] = 3000;
		ZN_TEST_ASSERT(s.find(world, from, to).cost == 14000);
		s.settings.agent.refused_groups = 1 << OTHER_GROUP;
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
		world.fill(Box3i(Vector3i(0, -1, -16), Vector3i(1, 1, 32)), FORBIDDEN);
		s.settings.agent = PathAgent();
		ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
	}
}

// If costs are equal, cells near the target come first
void test_path_search_order() {
	TestLibrary library;
	TestWorld world(library, SMALL_BLOCK_BOX);
	fill_floor(world);
	Searcher s;
	const Vector3 from(-9.5, 0, 0.5);
	// There are many equal ways to the last two
	for (const Vector3 to :
		 { Vector3(8.5, 0, 0.5), Vector3(-9.5, 0, 12.5), Vector3(5.5, 0, -14.5), Vector3(8.5, 0, 7.5) }) {
		const PathResult result = s.find(world, from, to);
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		// Only what is on the way
		ZN_TEST_ASSERT(result.visited_cell_count == result.points.size() - 1);
	}
	// Two equal ways round a column: the one that is found first. X comes before Z, and higher coordinates first.
	world.fill(Box3i(Vector3i(0, 0, 0), Vector3i(1, 2, 1)), CUBE);
	const PathResult result = s.find(world, from, Vector3(8.5, 0, 0.5));
	bool is_positive = false;
	for (const PathResult::Point &point : result.points) {
		is_positive = is_positive || point.cell.position.z > 0;
		ZN_TEST_ASSERT(point.cell.position.z >= 0);
	}
	ZN_TEST_ASSERT(is_positive);

	// Two equal ends of a partial way: inside of a wall, with a place on both sides that is just as near
	world.fill(Box3i(Vector3i(-8, 0, 0), Vector3i(3, 2, 1)), CUBE);
	const PathResult wall_result = s.find(world, from, Vector3(-6.5, 0, 0.5));
	ZN_TEST_ASSERT(wall_result.status == PathResult::STATUS_PARTIAL);
	ZN_TEST_ASSERT(wall_result.points.back().cell.position == Vector3i(-7, 0, 1));

	// The start is the target
	const PathResult same_result = s.find(world, from, from);
	ZN_TEST_ASSERT(same_result.status == PathResult::STATUS_FOUND && same_result.cost == 0);
	ZN_TEST_ASSERT(same_result.points.size() == 1 && get_point(same_result, 0) == from);
}

void test_path_search_start_and_target() {
	TestLibrary library;
	TestWorld world(library, SMALL_BLOCK_BOX);
	fill_floor(world);
	Searcher s;
	s.settings.agent.max_drop = 2;
	const Vector3 to(5.5, 0, 0.5);

	const auto get_start = [&s, &world, to](const Vector3 from) {
		const PathResult result = s.find(world, from, to);
		return result.status == PathResult::STATUS_NO_START ? Vector3(100, 100, 100) : get_point(result, 0);
	};
	const Vector3 none(100, 100, 100);

	// Above and below the floor
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, 0.001, 0.9)) == Vector3(-5.5, 0, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, -0.0001, 0.9)) == Vector3(-5.5, 0, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, 1.99, 0.9)) == Vector3(-5.5, 0, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, 2.01, 0.9)) == none);
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, -0.49, 0.9)) == Vector3(-5.5, 0, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, -0.51, 0.9)) == none);
	s.settings.agent.max_drop = 0;
	s.settings.agent.max_step_up = 0;
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, 0.09, 0.9)) == Vector3(-5.5, 0, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, -0.09, 0.9)) == Vector3(-5.5, 0, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.2, 0.2, 0.9)) == none);
	s.settings.agent.max_drop = 3;
	s.settings.agent.max_step_up = 0.5;

	// At the edge of a cube, while the middle is beside it
	world.set(Vector3i(-6, 0, 0), CUBE);
	ZN_TEST_ASSERT(get_start(Vector3(-4.8, 1, 0.5)) == Vector3(-5.5, 1, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-4.8, 1, -0.2)) == Vector3(-5.5, 1, 0.5));
	// Not touching it, it falls down
	ZN_TEST_ASSERT(get_start(Vector3(-4.65, 1, 0.5)) == Vector3(-4.5, 0, 0.5));
	// Just as near, but not as high
	ZN_TEST_ASSERT(get_start(Vector3(-4.8, 0, 0.5)) == Vector3(-4.5, 0, 0.5));
	// Two places above each other: the nearest one
	world.set(Vector3i(-6, 3, 0), CUBE);
	ZN_TEST_ASSERT(get_start(Vector3(-5.5, 4.1, 0.5)) == Vector3(-5.5, 4, 0.5));
	ZN_TEST_ASSERT(get_start(Vector3(-5.5, 3.1, 0.5)) == Vector3(-5.5, 1, 0.5));
	// In a wall
	world.fill(Box3i(Vector3i(-6, 0, 0), Vector3i(1, 5, 1)), CUBE);
	ZN_TEST_ASSERT(get_start(Vector3(-5.5, 2, 0.5)) == none);

	// Agents with an even width stand between voxels
	s.settings.agent.width = 2;
	ZN_TEST_ASSERT(get_start(Vector3(-9.1, 0, 3.2)) == Vector3(-9, 0, 3));
	ZN_TEST_ASSERT(get_start(Vector3(-8.6, 0, 2.4)) == Vector3(-9, 0, 2));
	s.settings.agent.width = 0.6f;

	// Anywhere in the highest voxel of water or a ladder
	s.settings.agent.can_swim = true;
	s.settings.agent.can_climb = true;
	s.settings.agent.max_drop = 0;
	world.fill(Box3i(Vector3i(-10, -3, 5), Vector3i(3, 3, 3)), WATER);
	ZN_TEST_ASSERT(get_start(Vector3(-8.5, -0.3, 6.5)) == Vector3(-8.5, -1, 6.5));
	world.fill(Box3i(Vector3i(-10, 0, 0), Vector3i(1, 5, 1)), LADDER);
	ZN_TEST_ASSERT(get_start(Vector3(-9.5, 3.7, 0.5)) == Vector3(-9.5, 3, 0.5));
	s.settings.agent = PathAgent();

	// The target is found the same way
	const Vector3 from(3.5, 0, 0.5);
	ZN_TEST_ASSERT(get_point(s.find(world, from, Vector3(5.3, 1.7, 0.4)), 2) == to);
	// It is no place to stand: go near it
	world.fill(Box3i(Vector3i(8, 0, 0), Vector3i(1, 9, 1)), CUBE);
	const PathResult wall_result = s.find(world, from, Vector3(8.5, 3, 0.5));
	ZN_TEST_ASSERT(wall_result.status == PathResult::STATUS_PARTIAL);
	ZN_TEST_ASSERT(get_point(wall_result, wall_result.points.size() - 1) == Vector3(7.5, 0, 0.5));
	const PathResult air_result = s.find(world, from, Vector3(5.5, 9, 0.5));
	ZN_TEST_ASSERT(air_result.status == PathResult::STATUS_PARTIAL);
	ZN_TEST_ASSERT(get_point(air_result, air_result.points.size() - 1) == to);

	// Far outside of the terrain. The voxels between don't matter.
	const PathResult far_result = s.find(world, from, Vector3(1e30, -1e30, 0.5));
	ZN_TEST_ASSERT(far_result.status == PathResult::STATUS_PARTIAL);
	ZN_TEST_ASSERT(far_result.points.back().cell.position.x == 15);
	ZN_TEST_ASSERT(far_result.searched_box.size.x < 40 && far_result.searched_box.size.y < 40);
	ZN_TEST_ASSERT(s.find(world, Vector3(1e30, 0, 0), to).status == PathResult::STATUS_NO_START);
	const PathResult no_start_result = s.find(world, Vector3(0.5, 100, 0.5), to);
	ZN_TEST_ASSERT(no_start_result.status == PathResult::STATUS_NO_START);
	ZN_TEST_ASSERT(no_start_result.points.size() == 0 && no_start_result.path_box.is_empty());
	ZN_TEST_ASSERT(no_start_result.searched_box.contains(Vector3i(0, 100, 0)));
}

// Agents that fit below the surface of a liquid stay at the surface like others
void test_path_search_surface() {
	TestLibrary library;
	Searcher s;
	s.settings.agent.can_swim = true;
	const Vector3 from(-9.5, 0, 0.5);
	const Vector3 to(9.5, 0, 0.5);

	struct Case {
		// Where the water is
		int bottom;
		int top;
		PathStep::Action action;
	};
	const Case cases[] = {
		{ -3, 0, PathStep::ACTION_SWIM }, //
		{ -1, 0, PathStep::ACTION_WALK }, //
		// On the ground
		{ 0, 1, PathStep::ACTION_WALK } //
	};
	for (const Case &c : cases) {
		TestWorld world(library, SMALL_BLOCK_BOX);
		world.fill(Box3i(Vector3i(-16, -5, -16), Vector3i(32, 5, 32)), CUBE);
		world.fill(Box3i(Vector3i(-3, c.bottom, -16), Vector3i(6, c.top - c.bottom, 32)), WATER);

		// It can't fit below the surface
		s.settings.agent.height = 1.8f;
		const PathResult high_result = s.find(world, from, to);

		for (const float height : { 0.4f, 0.8f, 1.f, 1.1f, 1.8f }) {
			s.settings.agent.height = height;
			const PathResult result = s.find(world, from, to);
			ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
			ZN_TEST_ASSERT(count_actions(result, c.action) >= 4);
			ZN_TEST_ASSERT(result.cost == high_result.cost && result.points.size() == high_result.points.size());
			unsigned int water_count = 0;
			for (unsigned int i = 0; i < result.points.size(); ++i) {
				const Vector3i pos = result.points[i].cell.position;
				ZN_TEST_ASSERT(pos == high_result.points[i].cell.position);
				ZN_TEST_ASSERT(result.points[i].action == high_result.points[i].action);
				if (world.get(pos) != WATER) {
					continue;
				}
				++water_count;
				ZN_TEST_ASSERT(pos.y == c.top - 1);
				// The way is no longer possible if the water gets deeper, and its box tells that
				const Vector3i above = pos + Vector3i(0, 1, 0);
				ZN_TEST_ASSERT(result.path_box.contains(above) && result.searched_box.contains(above));
				world.set(above, WATER);
				const PathResult new_result = s.find(world, from, to);
				ZN_TEST_ASSERT(new_result.status == PathResult::STATUS_FOUND);
				for (const PathResult::Point &point : new_result.points) {
					ZN_TEST_ASSERT(point.cell.position != pos);
				}
				world.set(above, AIR);
			}
			ZN_TEST_ASSERT(water_count == 6);

			// Nobody starts below the surface, or goes there
			for (int y = c.bottom; y < c.top; ++y) {
				const Vector3 position(0.5, y, 0.5);
				const PathResult start_result = s.find(world, position, to);
				const bool is_surface = y == c.top - 1;
				ZN_TEST_ASSERT(
						start_result.status == (is_surface ? PathResult::STATUS_FOUND : PathResult::STATUS_NO_START)
				);
				const PathResult target_result = s.find(world, from, position);
				ZN_TEST_ASSERT(
						target_result.status == (is_surface ? PathResult::STATUS_FOUND : PathResult::STATUS_PARTIAL)
				);
				ZN_TEST_ASSERT(target_result.points.back().cell.position == Vector3i(0, c.top - 1, 0));
			}
		}
	}

	// In voxels that are liquid and have boxes, and with a liquid above that the agent refuses
	library.voxels[HALF].kind = VoxelPathTable::KIND_LIQUID;
	library.voxels[PLANT].kind = VoxelPathTable::KIND_LIQUID;
	library.voxels[PLANT].group = OTHER_GROUP;
	library.update();
	TestWorld world(library, SMALL_BLOCK_BOX);
	fill_floor(world);
	s.settings.agent.refused_groups = 1 << OTHER_GROUP;
	s.settings.agent.height = 0.4f;
	// Else it would start at the surface above
	s.settings.agent.max_step_up = 0.4f;
	for (const int id : { HALF, WATER }) {
		world.set(Vector3i(), id);
		const Vector3 position(0.5, id == HALF ? 0.5 : 0, 0.5);
		const PathResult result = s.find(world, position, to);
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND && get_point(result, 0) == position);
		for (const int id_above : { WATER, PLANT }) {
			world.set(Vector3i(0, 1, 0), id_above);
			ZN_TEST_ASSERT(s.find(world, position, to).status == PathResult::STATUS_NO_START);
		}
		world.set(Vector3i(0, 1, 0), AIR);
	}
}

void test_path_search_limits() {
	TestLibrary library;
	TestWorld world(library, Box3i(Vector3i(-3, -5, -3), Vector3i(6, 10, 6)));
	fill_floor(world);
	Searcher s;
	const Vector3 from(-9.5, 0, 0.5);
	const Vector3 to(10.5, 0, 0.5);

	// Visited cells. The target is not visited.
	s.settings.max_visited_cells = 20;
	ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_FOUND);
	s.settings.max_visited_cells = 19;
	PathResult result = s.find(world, from, to);
	ZN_TEST_ASSERT(result.status == PathResult::STATUS_LIMIT && result.visited_cell_count == 19);
	ZN_TEST_ASSERT(result.points.size() == 19 && result.points.back().cell.position == Vector3i(8, 0, 0));
	s.settings.max_visited_cells = -5;
	result = s.find(world, from, to);
	ZN_TEST_ASSERT(result.status == PathResult::STATUS_LIMIT && result.points.size() == 1);
	s.settings = PathSearchSettings();

	// Sideways
	s.settings.max_distance = 20;
	ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_FOUND);
	s.settings.max_distance = 19;
	result = s.find(world, from, to);
	ZN_TEST_ASSERT(result.status == PathResult::STATUS_LIMIT);
	ZN_TEST_ASSERT(result.points.back().cell.position == Vector3i(9, 0, 0));
	// A square of cells
	ZN_TEST_ASSERT(result.visited_cell_count == 39 * 39);
	// Nothing is outside of the limits, so it is no limit
	world.fill(Box3i(Vector3i(-16, 0, -10), Vector3i(1, 2, 20)), CUBE);
	world.fill(Box3i(Vector3i(5, 0, -10), Vector3i(1, 2, 20)), CUBE);
	world.fill(Box3i(Vector3i(-16, 0, -10), Vector3i(22, 2, 1)), CUBE);
	world.fill(Box3i(Vector3i(-16, 0, 9), Vector3i(22, 2, 1)), CUBE);
	result = s.find(world, from, to);
	ZN_TEST_ASSERT(result.status == PathResult::STATUS_PARTIAL);
	ZN_TEST_ASSERT(result.points.back().cell.position == Vector3i(4, 0, 0));
	// Everything was visited, so nothing was left out because of the limit
	s.settings.max_visited_cells = result.visited_cell_count;
	ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_PARTIAL);
	--s.settings.max_visited_cells;
	ZN_TEST_ASSERT(s.find(world, from, to).status == PathResult::STATUS_LIMIT);
	s.settings = PathSearchSettings();

	// Up and down
	s.settings.agent.can_climb = true;
	world.fill(Box3i(Vector3i(0, 0, 0), Vector3i(1, 30, 1)), CUBE);
	world.fill(Box3i(Vector3i(-1, 0, 0), Vector3i(1, 30, 1)), LADDER);
	const Vector3 top(0.5, 30, 0.5);
	s.settings.max_vertical_distance = 30;
	ZN_TEST_ASSERT(s.find(world, from, top).status == PathResult::STATUS_FOUND);
	ZN_TEST_ASSERT(s.find(world, top, from).status == PathResult::STATUS_FOUND);
	s.settings.max_vertical_distance = 29;
	result = s.find(world, from, top);
	ZN_TEST_ASSERT(result.status == PathResult::STATUS_LIMIT);
	ZN_TEST_ASSERT(result.points.back().cell.position == Vector3i(-1, 29, 0));
	ZN_TEST_ASSERT(s.find(world, top, from).status == PathResult::STATUS_LIMIT);
	s.settings = PathSearchSettings();

	// Blocks. A deep drop and a high agent need many of them.
	{
		TestWorld large_world(library, Box3i(Vector3i(-16, -1, -16), Vector3i(32, 2, 32)));
		fill_floor(large_world);
		s.settings.agent.height = 16;
		s.settings.agent.max_drop = 64;
		s.settings.max_distance = 1000000;
		s.settings.max_visited_cells = 2000000;
		result = s.find(large_world, from, Vector3(200.5, 9, 0.5));
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		result = s.find(large_world, from, Vector3(20.5, 70, 0.5));
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_LIMIT);
		ZN_TEST_ASSERT(get_point(result, result.points.size() - 1) == Vector3(20.5, 0, 0.5));
		const Box3i blocks = result.searched_box.downscaled(BLOCK_SIZE);
		print_line(
				format("Path search with too many blocks: {} cells, blocks {}", result.visited_cell_count, blocks.size)
		);
		ZN_TEST_ASSERT(result.visited_cell_count < 256 * 256);
		// So much memory is not kept
		ZN_TEST_ASSERT(s.search.get_capacity() < 1024 * 1024);
		s.settings = PathSearchSettings();
		ZN_TEST_ASSERT(s.find(large_world, from, to).status == PathResult::STATUS_FOUND);
	}
}

void test_path_search_cancel() {
	TestLibrary library;
	TestWorld world(library, SMALL_BLOCK_BOX);
	fill_floor(world);
	Searcher s;
	const Vector3 from(-9.5, 0, 0.5);
	const Vector3 to(8.5, 0, 0.5);

	// Nothing to do
	s.search.cancel();
	ZN_TEST_ASSERT(s.search.run(10) && !s.search.is_running());

	const PathResult expected_result = s.find(world, from, to);
	for (const unsigned int cell_count : { 0, 1, 5 }) {
		s.search.start(world.data, library.path_voxels, s.settings, from, to);
		ZN_TEST_ASSERT(s.search.is_running() && !s.search.run(cell_count));
		ZN_TEST_ASSERT(s.search.get_result().visited_cell_count == cell_count);
		s.search.cancel();
		ZN_TEST_ASSERT(!s.search.is_running() && s.search.run(10));
		ZN_TEST_ASSERT(s.search.get_result().status == PathResult::STATUS_CANCELLED);
		ZN_TEST_ASSERT(s.search.get_result().points.size() == 0);
		ZN_TEST_ASSERT(s.find(world, from, to) == expected_result);
	}
	// Starting again without finishing, and cancelling too late
	s.search.start(world.data, library.path_voxels, s.settings, to, from);
	s.search.run(3);
	ZN_TEST_ASSERT(s.find(world, from, to) == expected_result);
	s.search.cancel();
	ZN_TEST_ASSERT(s.search.get_result() == expected_result);
}

namespace {

constexpr int AREA_SIZE = 24;
constexpr int AREA_HEIGHT = 12;
const Box3i AREA(Vector3i(-12, -6, -12), Vector3i(AREA_SIZE, AREA_HEIGHT, AREA_SIZE));

int get_random_decoration(RandomPCG &rng) {
	return HALF + static_cast<int>(rng.rand(TEST_VOXEL_COUNT - HALF));
}

// Terraces with walls, water, ladders and other things
void fill_random_world(TestWorld &world, RandomPCG &rng) {
	const int style = rng.rand(3);
	const int decoration_chance = 3 + rng.rand(25);
	const int terrace_size = 2 + rng.rand(5);
	FixedArray<int, AREA_SIZE * AREA_SIZE> heights;
	for (int &height : heights) {
		height = static_cast<int>(rng.rand(4)) - 2;
	}
	Vector3i pos;
	for (pos.z = 0; pos.z < AREA_SIZE; ++pos.z) {
		for (pos.x = 0; pos.x < AREA_SIZE; ++pos.x) {
			int ground = heights[(pos.z / terrace_size) * AREA_SIZE + pos.x / terrace_size];
			if (style == 1) {
				// Flat with walls
				ground = (pos.x % 6 == 0 || pos.z % 6 == 0) && rng.rand(8) != 0 ? 3 : 0;
			} else if (style == 2) {
				ground = static_cast<int>(rng.rand(8)) / 3 - 1;
			}
			const int surface_id = rng.rand(4) == 0 ? (rng.rand(2) == 0 ? MUD : ROAD) : CUBE;
			for (pos.y = 0; pos.y < AREA_HEIGHT; ++pos.y) {
				const int y = pos.y + AREA.position.y;
				int id = y < ground ? CUBE : (y < 0 ? WATER : AIR);
				if (y == ground - 1) {
					id = surface_id;
				} else if (y == ground && static_cast<int>(rng.rand(100)) < decoration_chance) {
					id = get_random_decoration(rng);
				} else if (y > ground && rng.rand(100) < 3) {
					id = get_random_decoration(rng);
				}
				if (id != AIR) {
					world.set(pos + AREA.position, id);
				}
			}
			if (rng.rand(40) == 0) {
				for (int y = ground; y < 4; ++y) {
					world.set(Vector3i(pos.x + AREA.position.x, y, pos.z + AREA.position.z), LADDER);
				}
			}
		}
	}
}

PathAgent get_random_agent(RandomPCG &rng) {
	static constexpr float WIDTHS[] = { 0.6f, 0.6f, 1.f, 1.4f, 2.f, 3.f };
	// The lowest one fits on a half block, so that its body only touches that voxel
	static constexpr float HEIGHTS[] = { 0.4f, 1.f, 1.8f, 1.8f, 2.f, 3.f };
	PathAgent agent;
	agent.width = WIDTHS[rng.rand(6)];
	agent.height = HEIGHTS[rng.rand(6)];
	agent.max_step_up = rng.rand(2) == 0 ? 1.f : 0.5f;
	agent.max_drop = rng.rand(3) == 0 ? 1.3f : 3.f;
	agent.can_climb = rng.rand(2) == 0;
	agent.can_swim = rng.rand(2) == 0;
	agent.can_pass_closed = rng.rand(3) == 0;
	if (rng.rand(4) == 0) {
		agent.refused_groups = 1 << OTHER_GROUP;
	}
	if (rng.rand(4) == 0) {
		agent.group_costs[OTHER_GROUP] = rng.rand(2) == 0 ? 100 : 100000;
		agent.group_costs[0] = rng.rand(2) == 0 ? 300 : 7000;
	}
	return agent;
}

// Own definition of the length of a way without obstacles, in thousandths of units
int64_t get_length(const Vector3i a, const int height_a, const Vector3i b, const int height_b) {
	int64_t x = std::abs(a.x - b.x);
	int64_t z = std::abs(a.z - b.z);
	int64_t length = std::abs(static_cast<int64_t>(a.y - b.y) * UNIT + height_a - height_b) * 1000;
	while (x > 0 && z > 0) {
		length += 1414 * UNIT;
		--x;
		--z;
	}
	return length + (x + z) * 1000 * UNIT;
}

// Visits everything that can be reached, without any estimate, limits or special order
struct Flood {
	struct Cell {
		PathCell cell;
		uint64_t cost = 0;
		bool visited = false;
	};

	PathVoxelReader reader;
	PathSteps steps;
	StdVector<Cell> cells;
	StdUnorderedMap<Vector3i, unsigned int> indices;

	void add(const PathCell cell, const uint64_t cost) {
		const auto it = indices.find(cell.position);
		if (it == indices.end()) {
			indices[cell.position] = cells.size();
			cells.push_back(Cell{ cell, cost, false });
			return;
		}
		Cell &known_cell = cells[it->second];
		if (cost < known_cell.cost) {
			known_cell.cost = cost;
			// Also if it was visited before, so this doesn't rely on the order
			known_cell.visited = false;
		}
	}

	void run(const TestWorld &world, const PathAgent &agent, const Vector3i start) {
		cells.clear();
		indices.clear();
		reader.start(world.data, world.library.path_voxels);
		steps.start(agent, world.library.path_voxels, reader);
		const PathCell start_cell = steps.get_cell(start);
		if (start_cell.holds == 0) {
			return;
		}
		add(start_cell, 0);
		std::multimap<uint64_t, unsigned int> queue;
		queue.insert({ 0, 0 });
		while (queue.size() > 0) {
			const unsigned int index = queue.begin()->second;
			queue.erase(queue.begin());
			if (cells[index].visited) {
				continue;
			}
			cells[index].visited = true;
			const uint64_t cost = cells[index].cost;
			FixedArray<PathStep, PathSteps::MAX_STEPS> results;
			const unsigned int count = steps.get_steps(cells[index].cell, results);
			for (unsigned int i = 0; i < count; ++i) {
				add(results[i].cell, cost + results[i].cost);
				const unsigned int next_index = indices[results[i].cell.position];
				if (!cells[next_index].visited) {
					queue.insert({ cells[next_index].cost, next_index });
				}
			}
		}
	}

	const Cell *find(const Vector3i position) const {
		const auto it = indices.find(position);
		return it == indices.end() ? nullptr : &cells[it->second];
	}
};

// Checks ways without using anything of the search
struct WayChecker {
	const TestWorld &world;
	const PathAgent agent;

	bool is_refused(const int id) const {
		return id == TestWorld::MISSING || world.library.voxels[id].kind == VoxelPathTable::KIND_FORBIDDEN ||
				((agent.refused_groups >> world.library.voxels[id].group) & 1) != 0 ||
				(world.library.voxels[id].kind == VoxelPathTable::KIND_CLOSED && !agent.can_pass_closed) ||
				(world.library.voxels[id].kind == VoxelPathTable::KIND_LIQUID && !agent.can_swim);
	}

	// Tells if a box of a size, with the position in the middle of its bottom, is free
	bool is_free(const Vector3 position, const real_t width, const real_t height) const {
		const Vector3 min(position.x - width / 2, position.y, position.z - width / 2);
		const Vector3 max(position.x + width / 2, position.y + height, position.z + width / 2);
		bool is_free = true;
		Box3i::from_min_max(
				Vector3i(Math::floor(min.x), Math::floor(min.y), Math::floor(min.z)),
				Vector3i(Math::ceil(max.x), Math::ceil(max.y), Math::ceil(max.z))
		)
				.for_each_cell([&](const Vector3i pos) {
					const int id = world.get(pos);
					if (is_refused(id)) {
						is_free = false;
						return;
					}
					for (const TestBox &box : world.library.voxels[id].boxes) {
						bool overlaps = true;
						for (unsigned int axis = 0; axis < 3; ++axis) {
							overlaps = overlaps && pos[axis] + box.min[axis] < max[axis] &&
									pos[axis] + box.max[axis] > min[axis];
						}
						is_free = is_free && !overlaps;
					}
				});
		return is_free;
	}

	// Tells if the feet are in a liquid that has more of it above, no matter if the agent is high enough to touch that
	bool is_below_surface(const Vector3 position, const real_t width) const {
		bool is_below = false;
		Box3i::from_min_max(
				Vector3i(
						Math::floor(position.x - width / 2),
						Math::floor(position.y),
						Math::floor(position.z - width / 2)
				),
				Vector3i(
						Math::ceil(position.x + width / 2),
						Math::floor(position.y) + 1,
						Math::ceil(position.z + width / 2)
				)
		)
				.for_each_cell([&](const Vector3i pos) {
					const int id_above = world.get(pos + Vector3i(0, 1, 0));
					is_below = is_below ||
							(world.library.voxels[world.get(pos)].kind == VoxelPathTable::KIND_LIQUID &&
							 id_above != TestWorld::MISSING &&
							 world.library.voxels[id_above].kind == VoxelPathTable::KIND_LIQUID);
				});
		return is_below;
	}

	const char *check(const PathResult &result) const {
		// Positions have an error of up to half a unit, and are exact in most cases
		static constexpr real_t MARGIN = 0.0003;
		for (unsigned int i = 0; i < result.points.size(); ++i) {
			const Vector3 point = get_point(result, i);
			if (!is_free(point + Vector3(0, MARGIN, 0), agent.width - 2 * MARGIN, agent.height - 2 * MARGIN)) {
				return "does not fit";
			}
			if (is_below_surface(point + Vector3(0, MARGIN, 0), agent.width - 2 * MARGIN)) {
				return "is below the surface";
			}
			const uint8_t holds = result.points[i].cell.holds;
			if (holds == PathCell::HOLD_GROUND &&
				is_free(point - Vector3(0, 0.001, 0), agent.width - 0.02f, agent.height)) {
				return "stands on nothing";
			}
			if (i == 0) {
				continue;
			}
			const Vector3 difference = point - get_point(result, i - 1);
			if (math::max(std::abs(difference.x), std::abs(difference.z)) > 1 || difference.y > 1.001 ||
				difference.y < -agent.max_drop - MARGIN) {
				return "step is too large";
			}
		}
		return nullptr;
	}
};

// Moves a box along ways, like a project would
struct WayWalker {
	const TestWorld &world;
	const PathAgent agent;
	Ref<VoxelBoxMover> mover;
	AABB box;
	unsigned int walked_step_count = 0;
	unsigned int walked_way_count = 0;

	WayWalker(const TestWorld &p_world, const PathAgent &p_agent) : world(p_world), agent(p_agent) {
		mover.instantiate();
		mover->set_step_climbing_enabled(true);
		mover->set_max_step_height(agent.max_step_up);
		const float width = agent.width - 0.02f;
		box = AABB(Vector3(-width / 2, 0, -width / 2), Vector3(width, agent.height - 0.02f, width));
	}

	// Goes on from where the last step really ended. What is climbed or swum is skipped.
	const char *walk(const PathResult &result) {
		const WayChecker checker{ world, agent };
		static constexpr real_t MOTION = 0.07;
		Vector3 position = get_point(result, 0) + Vector3(0, 0.001, 0);
		bool is_whole_way = true;
		for (unsigned int i = 1; i < result.points.size(); ++i) {
			const Vector3 target = get_point(result, i);
			const PathStep::Action action = result.points[i].action;
			if (action == PathStep::ACTION_CLIMB || action == PathStep::ACTION_SWIM) {
				position = target + Vector3(0, 0.001, 0);
				is_whole_way = false;
				continue;
			}
			bool arrived = false;
			for (unsigned int j = 0; j < 500 && !arrived; ++j) {
				Vector3 motion(target.x - position.x, 0, target.z - position.z);
				const real_t distance = motion.length();
				if (distance > MOTION) {
					motion *= MOTION / distance;
				}
				motion.y = -MOTION;
				const BoxMoveInfo info =
						mover->move_box(position, motion, box, world.data, Transform3D(), **world.library.mesher);
				position += info.motion;
				if (!checker.is_free(position + Vector3(0, 0.0005, 0), box.size.x - 0.001, box.size.y - 0.001)) {
					return "touches something";
				}
				arrived = distance < 0.0001 && std::abs(position.y - target.y) < 0.01;
			}
			if (!arrived) {
				return "does not arrive";
			}
			++walked_step_count;
		}
		walked_way_count += is_whole_way ? 1 : 0;
		return nullptr;
	}
};

Vector3 get_random_position(RandomPCG &rng) {
	return Vector3(rng.randf() * AREA_SIZE, rng.randf() * AREA_HEIGHT, rng.randf() * AREA_SIZE) +
			to_vec3(AREA.position);
}

} // namespace

// Compares results with a search that visits everything
void test_path_search_random_worlds() {
	TestLibrary library;
	RandomPCG rng;
	rng.seed(1618);
	Searcher s;
	// Larger than the world, so that they don't matter
	s.settings.max_distance = 60;
	s.settings.max_vertical_distance = 60;
	s.settings.max_visited_cells = 1000000;
	Flood flood;

	static constexpr unsigned int WORLD_COUNT = 220;
	static constexpr unsigned int TARGET_COUNT = 5;
	unsigned int error_count = 0;
	FixedArray<unsigned int, 5> status_counts;
	fill(status_counts, 0u);
	FixedArray<unsigned int, 5> action_counts;
	fill(action_counts, 0u);
	unsigned int walked_step_count = 0;
	unsigned int walked_way_count = 0;
	uint64_t visited_count = 0;
	uint64_t flooded_count = 0;

	for (unsigned int world_index = 0; world_index < WORLD_COUNT; ++world_index) {
		library.set_random_costs(rng);
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_random_world(world, rng);
		if (rng.rand(8) == 0) {
			world.data.unload_blocks(Box3i(Vector3i(0, -1, 0), Vector3i(1, 2, 1)), 0, nullptr);
		}
		s.settings.agent = get_random_agent(rng);
		const WayChecker checker{ world, s.settings.agent };
		WayWalker walker(world, s.settings.agent);

		const auto add_error = [&](const char *what, const PathResult &result) {
			++error_count;
			if (error_count < 10) {
				const PathAgent &agent = s.settings.agent;
				print_line(
						format("World {}: {}. Size {} {} S {} D {}, status {}, cost {}, {} points",
							   world_index,
							   what,
							   agent.width,
							   agent.height,
							   agent.max_step_up,
							   agent.max_drop,
							   static_cast<int>(result.status),
							   result.cost,
							   result.points.size())
				);
			}
		};

		// Search a place to start that leads somewhere
		Vector3 from;
		PathResult result;
		for (unsigned int i = 0; i < 100 && result.visited_cell_count < 30; ++i) {
			from = get_random_position(rng);
			result = s.find(world, from, from + Vector3(0, 1000, 0));
		}
		if (result.points.size() == 0) {
			continue;
		}
		flood.run(world, s.settings.agent, result.points[0].cell.position);

		for (unsigned int i = 0; i < TARGET_COUNT; ++i) {
			Vector3 to = get_random_position(rng);
			if (i < 3) {
				// Exactly at a place to stand, which can be reached in most cases
				const PathCell cell = flood.cells[rng.rand(flood.cells.size())].cell;
				to = to_vec3(cell.position) +
						Vector3(result.column_count * 0.5,
								static_cast<real_t>(cell.height) / UNIT,
								result.column_count * 0.5);
			} else if (i == 3) {
				to *= 10;
			}
			result = s.find(world, from, to);
			++status_counts[result.status];
			visited_count += result.visited_cell_count;
			flooded_count += flood.cells.size();
			for (const PathResult::Point &point : result.points) {
				++action_counts[point.action];
			}

			// Costs
			const Vector3i end = result.points.back().cell.position;
			const Flood::Cell *end_cell = flood.find(end);
			if (end_cell == nullptr || end_cell->cost != result.cost) {
				add_error("wrong cost", result);
				continue;
			}
			uint64_t cost_sum = 0;
			for (unsigned int j = 1; j < result.points.size(); ++j) {
				FixedArray<PathStep, PathSteps::MAX_STEPS> steps;
				const unsigned int count = flood.steps.get_steps(result.points[j - 1].cell, steps);
				for (unsigned int k = 0; k < count; ++k) {
					if (steps[k].cell.position == result.points[j].cell.position) {
						cost_sum += steps[k].cost;
						if (steps[k].action != result.points[j].action) {
							add_error("wrong action", result);
						}
					}
				}
			}
			if (cost_sum != result.cost) {
				add_error("steps don't have that cost", result);
			}

			// End
			if (i < 3 && result.status != PathResult::STATUS_FOUND) {
				add_error("did not find a target that can be reached", result);
			}
			if (result.status != PathResult::STATUS_FOUND) {
				if (result.status != PathResult::STATUS_PARTIAL) {
					add_error("unexpected status", result);
				}
				if (result.visited_cell_count != flood.cells.size()) {
					add_error("has not visited everything", result);
				}
				// The cell with the lowest coordinates under the agent, if it were at the target
				const real_t half_size = result.column_count * 0.5;
				Vector3i target(
						Math::floor(to.x - half_size + 0.5), Math::floor(to.y), Math::floor(to.z - half_size + 0.5)
				);
				int target_height = static_cast<int>(Math::floor((to.y - target.y) * UNIT + 0.5));
				const PathCell target_cell = s.search.testing_get_target_cell();
				if (target_cell.holds != 0) {
					target = target_cell.position;
					target_height = target_cell.height;
					if (flood.find(target) != nullptr) {
						add_error("could have reached the target", result);
					}
				}
				const int64_t end_length = get_length(end, result.points.back().cell.height, target, target_height);
				for (const Flood::Cell &cell : flood.cells) {
					const int64_t length = get_length(cell.cell.position, cell.cell.height, target, target_height);
					if (length < end_length || (length == end_length && cell.cost < result.cost)) {
						add_error("did not go to the nearest place", result);
						break;
					}
				}
			}

			const char *error = checker.check(result);
			if (error != nullptr) {
				add_error(error, result);
			}
			error = walker.walk(result);
			if (error != nullptr) {
				add_error(error, result);
			}

			// In parts. Once for each world, because it takes longer.
			if (i != world_index % TARGET_COUNT) {
				continue;
			}
			for (const int part_size : { 1, 100 }) {
				if (!(s.find(world, from, to, part_size) == result)) {
					add_error("different result in parts", result);
				}
			}
		}
		walked_step_count += walker.walked_step_count;
		walked_way_count += walker.walked_way_count;
	}

	print_line(format(
			"Path search: {} found, {} partial, visited {} of {} cells, walked {} ways and {} steps, actions {} {} "
			"{} {} {}",
			status_counts[PathResult::STATUS_FOUND],
			status_counts[PathResult::STATUS_PARTIAL],
			visited_count,
			flooded_count,
			walked_way_count,
			walked_step_count,
			action_counts[0],
			action_counts[1],
			action_counts[2],
			action_counts[3],
			action_counts[4]
	));
	ZN_TEST_ASSERT(error_count == 0);
	// The worlds must have all of it
	ZN_TEST_ASSERT(status_counts[PathResult::STATUS_FOUND] > 500);
	ZN_TEST_ASSERT(status_counts[PathResult::STATUS_PARTIAL] > 200);
	ZN_TEST_ASSERT(walked_way_count > 200);
	for (const unsigned int count : action_counts) {
		ZN_TEST_ASSERT(count > 100);
	}
}

// The direct way is on expensive ground, and a longer one is cheaper. There is a case for each reason why steps can be
// cheap. If the estimate ignored one of them, the search would only find the direct way.
void test_path_search_cheap_voxels() {
	struct Case {
		int feet_id;
		int ground_id;
		float cost;
		// Around the direct way
		int direct_feet_id;
		float direct_ground_cost;
		float agent_height;
	};
	const Case cases[] = {
		{ AIR, ROAD, 0.1f, AIR, 0.16f, 1.8f }, //
		{ DOOR, CUBE, 0.1f, AIR, 0.16f, 1.8f }, //
		{ LADDER, CUBE, 0.1f, AIR, 0.16f, 1.8f }, //
		{ AIR, LADDER, 0.1f, AIR, 0.16f, 1.8f }, //
		// The costs of both are multiplied
		{ DOOR, LADDER, 0.3f, DOOR, 0.5f, 1.8f }, //
		{ LADDER, AIR, 5.f, AIR, 8.f, 1.8f }, //
		{ WATER, AIR, 5.f, AIR, 8.f, 1.8f }, //
		// Low enough to have its head in the water, because air is never cheap
		{ WATER, AIR, 0.1f, AIR, 0.16f, 1.f } //
	};
	for (const Case &c : cases) {
		TestLibrary library;
		for (TestVoxel &voxel : library.voxels) {
			voxel.cost = c.cost > 1 ? 50 : 1;
		}
		library.voxels[AIR].cost = 1;
		library.voxels[MUD].cost = c.direct_ground_cost;
		for (const int id : { c.feet_id, c.ground_id }) {
			if (id != AIR && id != CUBE) {
				library.voxels[id].cost = c.cost;
			}
		}
		library.update();

		TestWorld world(library, SMALL_BLOCK_BOX);
		// Agents only swim at the surface
		const int feet_layers = c.feet_id == WATER ? 1 : 2;
		world.fill(Box3i(Vector3i(-14, 0, -8), Vector3i(28, feet_layers, 16)), c.feet_id);
		world.fill(Box3i(Vector3i(-14, -1, -8), Vector3i(28, 1, 16)), c.ground_id);
		world.fill(Box3i(Vector3i(-14, 0, -3), Vector3i(28, 2, 7)), c.direct_feet_id);
		world.fill(Box3i(Vector3i(-14, -1, -3), Vector3i(28, 1, 7)), MUD);

		Searcher s;
		s.settings.agent.height = c.agent_height;
		s.settings.agent.can_climb = true;
		s.settings.agent.can_swim = true;
		s.settings.agent.can_pass_closed = true;
		const PathResult result = s.find(world, Vector3(-9.5, 0, 0.5), Vector3(10.5, 0, 0.5));
		ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND);
		bool is_direct = true;
		for (const PathResult::Point &point : result.points) {
			is_direct = is_direct && std::abs(point.cell.position.z) <= 3;
		}
		ZN_TEST_ASSERT(!is_direct);
		Flood flood;
		flood.run(world, s.settings.agent, result.points[0].cell.position);
		ZN_TEST_ASSERT(flood.find(result.points.back().cell.position)->cost == result.cost);
	}
}

// Ways with costs that differ by a thousandth. An estimate that is only that much too high would find the wrong one.
void test_path_search_similar_costs() {
	TestLibrary library;
	// The cost for the test agent is 1.000694. Only diagonal steps get more expensive by that.
	library.voxels[PLANT].group = OTHER_GROUP;
	library.voxels[PLANT].cost = 1.018f;
	// Not used, and must not make the estimate lower
	library.voxels[OTHER_CUBE].cost = 2;
	library.update();
	Searcher s;
	s.settings.agent.group_costs[OTHER_GROUP] = 983;
	Flood flood;
	RandomPCG rng;
	rng.seed(1001);
	unsigned int found_count = 0;

	for (unsigned int world_index = 0; world_index < 150; ++world_index) {
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		Box3i(Vector3i(-8, 0, -8), Vector3i(16, 1, 16)).for_each_cell([&world, &rng](const Vector3i pos) {
			const unsigned int number = rng.rand(10);
			if (number < 2) {
				world.fill(Box3i(pos, Vector3i(1, 2, 1)), CUBE);
			} else if (number < 6) {
				world.set(pos, PLANT);
			}
		});
		const Vector3i start(-9, 0, static_cast<int>(rng.rand(16)) - 8);
		flood.run(world, s.settings.agent, start);
		for (unsigned int i = 0; i < 20; ++i) {
			const Vector3i target(static_cast<int>(rng.rand(16)) - 8, 0, static_cast<int>(rng.rand(16)) - 8);
			const Flood::Cell *cell = flood.find(target);
			if (cell == nullptr) {
				continue;
			}
			const Vector3 half(0.5, 0, 0.5);
			const PathResult result = s.find(world, to_vec3(start) + half, to_vec3(target) + half);
			ZN_TEST_ASSERT(result.status == PathResult::STATUS_FOUND && result.cost == cell->cost);
			++found_count;
		}
	}
	ZN_TEST_ASSERT(found_count > 2000);
}

// Changes voxels outside of the boxes that are said to contain everything that matters
void test_path_search_boxes() {
	TestLibrary library;
	Searcher s;
	{
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_floor(world);
		const PathResult result = s.find(world, Vector3(-5.5, 0, 0.5), Vector3(6.5, 0, 0.5));
		// Only the floor and what the agent touches
		ZN_TEST_ASSERT(result.path_box == Box3i(Vector3i(-6, -1, 0), Vector3i(13, 3, 1)));
		// One step farther in all directions, and as deep as it can drop
		ZN_TEST_ASSERT(result.searched_box.contains(Box3i(Vector3i(-7, -4, -1), Vector3i(14, 6, 3))));
		ZN_TEST_ASSERT(result.searched_box.size.z <= 5 && result.searched_box.size.x <= 17);
	}

	RandomPCG rng;
	rng.seed(4096);
	Flood flood;
	unsigned int changed_result_count = 0;
	unsigned int outside_count = 0;
	unsigned int outside_path_count = 0;
	unsigned int step_count = 0;
	FixedArray<unsigned int, 5> status_counts;
	fill(status_counts, 0u);

	for (unsigned int world_index = 0; world_index < 45; ++world_index) {
		library.set_random_costs(rng);
		TestWorld world(library, SMALL_BLOCK_BOX);
		fill_random_world(world, rng);
		s.settings.agent = get_random_agent(rng);

		for (unsigned int i = 0; i < 6; ++i) {
			// Small, so that there is something outside
			s.settings.max_distance = 3 + rng.rand(8);
			s.settings.max_vertical_distance = 2 + rng.rand(4);
			s.settings.max_visited_cells = rng.rand(2) == 0 ? 1000 : 5 + rng.rand(40);
			Vector3 from;
			for (unsigned int j = 0; j < 3; ++j) {
				from = get_random_position(rng);
				if (s.find(world, from, from).status != PathResult::STATUS_NO_START) {
					break;
				}
			}
			const Vector3 to = from +
					Vector3((rng.randf() - 0.5) * 2 * s.settings.max_distance,
							(rng.randf() - 0.5) * 4,
							(rng.randf() - 0.5) * 2 * s.settings.max_distance);
			const PathResult result = s.find(world, from, to);
			++status_counts[result.status];

			for (unsigned int j = 0; j < 30; ++j) {
				// Near the edge of one of the boxes, inside and outside
				const bool use_path_box = j % 2 == 0 && result.points.size() > 0;
				const Box3i box = use_path_box ? result.path_box : result.searched_box;
				Vector3i pos;
				for (unsigned int axis = 0; axis < 3; ++axis) {
					pos[axis] = box.position[axis] - 2 + static_cast<int>(rng.rand(box.size[axis] + 4));
				}
				const unsigned int axis = rng.rand(3);
				pos[axis] = rng.rand(2) == 0 ? box.position[axis] - 1 - static_cast<int>(rng.rand(2))
											 : box.position[axis] + box.size[axis] + static_cast<int>(rng.rand(2));
				const int old_id = world.get(pos);
				const int new_id = rng.rand(TEST_VOXEL_COUNT);
				if (old_id == TestWorld::MISSING || new_id == old_id) {
					continue;
				}
				world.set(pos, new_id);

				if (!result.searched_box.contains(pos)) {
					++outside_count;
					ZN_TEST_ASSERT(s.find(world, from, to) == result);
				} else if (j % 4 == 0) {
					changed_result_count += s.find(world, from, to) == result ? 0 : 1;
				}
				if (result.points.size() > 0 && !result.path_box.contains(pos)) {
					++outside_path_count;
					flood.reader.start(world.data, library.path_voxels);
					flood.steps.start(s.settings.agent, library.path_voxels, flood.reader);
					uint64_t cost = 0;
					for (unsigned int k = 1; k < result.points.size(); ++k) {
						FixedArray<PathStep, PathSteps::MAX_STEPS> steps;
						const PathCell cell = flood.steps.get_cell(result.points[k - 1].cell.position);
						const unsigned int count = flood.steps.get_steps(cell, steps);
						for (unsigned int n = 0; n < count; ++n) {
							const PathCell &next_cell = steps[n].cell;
							const PathCell &expected_cell = result.points[k].cell;
							if (next_cell.position == expected_cell.position &&
								next_cell.height == expected_cell.height &&
								steps[n].action == result.points[k].action) {
								cost += steps[n].cost;
								++step_count;
							}
						}
					}
					// Costs are never 0, so all steps must be there
					ZN_TEST_ASSERT(cost == result.cost);
				}
				world.set(pos, old_id);
			}
		}
	}
	print_line(
			format("Path search boxes: {} voxels changed outside of what was searched, {} outside of the way with {} "
				   "steps, {} results changed by voxels inside, status {} {} {} {}",
				   outside_count,
				   outside_path_count,
				   step_count,
				   changed_result_count,
				   status_counts[0],
				   status_counts[1],
				   status_counts[2],
				   status_counts[3])
	);
	ZN_TEST_ASSERT(outside_count > 1000 && outside_path_count > 1000 && step_count > 1000);
	ZN_TEST_ASSERT(changed_result_count > 20);
	for (unsigned int i = 0; i < 4; ++i) {
		ZN_TEST_ASSERT(status_counts[i] > 20);
	}
}

void test_path_search_keeps_buffers() {
	TestLibrary library;
	RandomPCG rng;
	rng.seed(7);
	TestWorld world(library, SMALL_BLOCK_BOX);
	fill_random_world(world, rng);
	Searcher s;
	// Never reached, so everything is visited
	const Vector3 to(0, 1000, 0);
	Vector3 from;
	PathResult result;
	for (unsigned int i = 0; i < 100 && result.visited_cell_count < 100; ++i) {
		from = get_random_position(rng);
		result = s.find(world, from, to);
	}
	ZN_TEST_ASSERT(result.visited_cell_count >= 100);

	Searcher new_searcher;
	ZN_TEST_ASSERT(new_searcher.find(world, from, to) == result);
	const size_t capacity = new_searcher.search.get_capacity();
	ZN_TEST_ASSERT(capacity > 0);
	for (unsigned int i = 0; i < 3; ++i) {
		ZN_TEST_ASSERT(new_searcher.find(world, from, to) == result);
		ZN_TEST_ASSERT(new_searcher.search.get_capacity() == capacity);
		// A smaller one
		new_searcher.find(world, from, from);
		ZN_TEST_ASSERT(new_searcher.search.get_capacity() == capacity);
	}
}

// Same results far from the origin
void test_path_search_far_away() {
	TestLibrary library;
	Searcher s;
	for (unsigned int seed = 0; seed < 5; ++seed) {
		const Vector3i offset = Vector3i(1 << 20, -(1 << 19), 3 << 18);
		TestWorld world(library, SMALL_BLOCK_BOX);
		TestWorld far_world(library, SMALL_BLOCK_BOX, offset);
		RandomPCG rng;
		rng.seed(seed);
		fill_random_world(world, rng);
		rng.seed(seed);
		fill_random_world(far_world, rng);
		for (unsigned int i = 0; i < 20; ++i) {
			const Vector3 from = to_vec3(to_vec3i(get_random_position(rng))) + Vector3(0.5, 0.25, 0.5);
			const Vector3 to = to_vec3(to_vec3i(get_random_position(rng))) + Vector3(0.5, 0.25, 0.5);
			const PathResult result = s.find(world, from, to);
			PathResult far_result = s.find(far_world, from, to);
			for (PathResult::Point &point : far_result.points) {
				point.cell.position -= offset;
			}
			far_result.searched_box.position -= offset;
			if (far_result.points.size() > 0) {
				far_result.path_box.position -= offset;
			}
			ZN_TEST_ASSERT(far_result == result);
		}
	}
}

// Prints the median times of searches between four corners, but doesn't check them
void test_path_search_bench() {
	TestLibrary library;
	static constexpr int SIZE = 48;
	TestWorld world(library, Box3i(Vector3i(-1, -1, -1), Vector3i(5, 3, 5)));
	fill_floor(world);
	RandomPCG rng;
	rng.seed(48);
	const Vector2i corners[4] = { Vector2i(2, 2), Vector2i(44, 44), Vector2i(44, 2), Vector2i(2, 44) };
	// Hills made of steps that are one or half a voxel high, and walls with gaps
	Vector3i pos;
	for (pos.z = 0; pos.z < SIZE; ++pos.z) {
		for (pos.x = 0; pos.x < SIZE; ++pos.x) {
			const float hill = 3.f + 2.5f * std::sin(pos.x * 0.21f) + 2.5f * std::sin(pos.z * 0.17f);
			const int half_height = static_cast<int>(math::max(hill, 0.f) * 2);
			const int height = half_height / 2;
			world.fill(Box3i(Vector3i(pos.x, 0, pos.z), Vector3i(1, height, 1)), CUBE);
			if (half_height % 2 == 1) {
				world.set(Vector3i(pos.x, height, pos.z), HALF);
			}
			const bool is_wall = (pos.x % 12 == 6 && pos.z % 12 > 2) || (pos.z % 12 == 6 && pos.x % 12 > 2);
			bool is_corner = false;
			for (const Vector2i corner : corners) {
				is_corner = is_corner || (std::abs(pos.x - corner.x) < 3 && std::abs(pos.z - corner.y) < 3);
			}
			if (!is_corner && (is_wall || rng.rand(25) == 0)) {
				world.fill(Box3i(Vector3i(pos.x, height, pos.z), Vector3i(1, 3, 1)), CUBE);
			}
		}
	}
	// The sides are closed
	for (const int x : { -1, SIZE }) {
		world.fill(Box3i(Vector3i(x, 0, -1), Vector3i(1, 24, SIZE + 2)), CUBE);
		world.fill(Box3i(Vector3i(-1, 0, x), Vector3i(SIZE + 2, 24, 1)), CUBE);
	}

	Searcher s;
	s.settings.max_distance = SIZE;
	s.settings.max_vertical_distance = 24;
	FixedArray<Vector3, 4> positions;
	for (unsigned int i = 0; i < 4; ++i) {
		int y = 20;
		while (world.get(Vector3i(corners[i].x, y - 1, corners[i].y)) == AIR) {
			--y;
		}
		positions[i] = Vector3(corners[i].x, y, corners[i].y);
	}
	for (const float width : { 1.f, 2.f }) {
		s.settings.agent.width = width;
		s.settings.agent.max_step_up = 1;
		s.settings.agent.max_drop = 3;
		for (const bool has_way : { true, false }) {
			// Long enough for the processor to reach its full speed, and for the median to skip interruptions
			static constexpr uint64_t MIN_MICROSECONDS = 300000;
			static constexpr unsigned int MIN_ROUND_COUNT = 3;
			static constexpr unsigned int SEARCH_COUNT = 4;
			uint64_t cell_count = 0;
			uint64_t point_count = 0;
			StdVector<uint64_t> round_times;
			ProfilingClock total_clock;
			while (round_times.size() < MIN_ROUND_COUNT || total_clock.get_elapsed_microseconds() < MIN_MICROSECONDS) {
				cell_count = 0;
				point_count = 0;
				ProfilingClock clock;
				for (unsigned int j = 0; j < SEARCH_COUNT; ++j) {
					const Vector3 half(width / 2, 0, width / 2);
					const Vector3 from = positions[j] + half;
					// Nobody can get into the air
					const Vector3 to = positions[j ^ 1] + (has_way ? half : half + Vector3(0, 12, 0));
					const PathResult result = s.find(world, from, to);
					ZN_TEST_ASSERT(result.status == (has_way ? PathResult::STATUS_FOUND : PathResult::STATUS_PARTIAL));
					cell_count += result.visited_cell_count;
					point_count += result.points.size();
				}
				round_times.push_back(clock.get_elapsed_microseconds());
			}
			std::sort(round_times.begin(), round_times.end());
			const uint64_t time = round_times[round_times.size() / 2];
			print_line(
					format("Path search bench: {} wide, {}: {} cells, {} points, {} us per search, {} ns per cell",
						   static_cast<int>(width),
						   has_way ? "with a way" : "without a way",
						   cell_count / SEARCH_COUNT,
						   point_count / SEARCH_COUNT,
						   time / SEARCH_COUNT,
						   time * 1000 / cell_count)
			);
		}
	}
}

} // namespace zylann::voxel::tests
