#include "test_path_table.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../terrain/pathfinding/path_voxels_cache.h"
#include "../../terrain/pathfinding/voxel_path_table.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/resource_loader.h"
#include "../../util/godot/classes/resource_saver.h"
#include "../../util/math/conv.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <thread>

#ifdef VOXEL_ENABLE_SMOOTH_MESHING
#include "../../meshers/transvoxel/voxel_mesher_transvoxel.h"
#endif

namespace zylann::voxel::tests {

namespace {

typedef std::shared_ptr<const PathVoxels> PathVoxelsPtr;

constexpr uint32_t FULL = PathVoxels::VOXEL_SIZE;
constexpr uint32_t HALF = PathVoxels::VOXEL_SIZE / 2;

Ref<VoxelBlockyModel> make_model(std::initializer_list<AABB> boxes) {
	Ref<VoxelBlockyModelEmpty> model;
	model.instantiate();
	model->set_collision_aabbs(Span<const AABB>(boxes.begin(), boxes.size()));
	return model;
}

Ref<VoxelBlockyModel> make_box_model(const Vector3 position, const Vector3 size) {
	return make_model({ AABB(position, size) });
}

Ref<VoxelBlockyModel> make_cube() {
	Ref<VoxelBlockyModelCube> model;
	model.instantiate();
	return model;
}

Ref<VoxelBlockyModel> make_fluid(std::initializer_list<AABB> boxes) {
	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	Ref<VoxelBlockyModelFluid> model;
	model.instantiate();
	model->set_fluid(fluid);
	model->set_collision_aabbs(Span<const AABB>(boxes.begin(), boxes.size()));
	return model;
}

Ref<VoxelMesherBlocky> make_mesher(std::initializer_list<Ref<VoxelBlockyModel>> models) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	for (const Ref<VoxelBlockyModel> &model : models) {
		library->add_model(model);
	}
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

Ref<VoxelPathTable> make_table() {
	Ref<VoxelPathTable> table;
	table.instantiate();
	return table;
}

PathVoxelsPtr build(const Ref<VoxelMesher> &mesher, const Ref<VoxelPathTable> &table) {
	PathVoxelsCache cache;
	PathVoxelsPtr voxels = cache.get(mesher.ptr(), table.is_valid() ? table->get_shared_settings() : nullptr);
	ZN_TEST_ASSERT(voxels != nullptr);
	return voxels;
}

bool is_empty(const PathVoxels &voxels, const uint32_t id, const PathVoxels::Kind kind) {
	const PathVoxels::Voxel &voxel = voxels.get_voxel(id);
	return voxel.kind == kind && voxel.shape == PathVoxels::SHAPE_EMPTY && voxel.top == 0 &&
			voxels.get_boxes(voxel).size() == 0;
}

bool is_slab(const PathVoxels &voxels, const uint32_t id, const PathVoxels::Kind kind, const uint32_t height) {
	const PathVoxels::Voxel &voxel = voxels.get_voxel(id);
	return voxel.kind == kind && voxel.shape == PathVoxels::SHAPE_SLAB && voxel.top == height &&
			voxels.get_boxes(voxel).size() == 0;
}

struct IntBox {
	uint32_t min[3];
	uint32_t max[3];
};

bool has_boxes(
		const PathVoxels &voxels,
		const uint32_t id,
		const PathVoxels::Kind kind,
		const uint32_t top,
		std::initializer_list<IntBox> expected_boxes
) {
	const PathVoxels::Voxel &voxel = voxels.get_voxel(id);
	const Span<const PathVoxels::Box> boxes = voxels.get_boxes(voxel);
	if (voxel.kind != kind || voxel.shape != PathVoxels::SHAPE_BOXES || voxel.top != top ||
		boxes.size() != expected_boxes.size()) {
		return false;
	}
	unsigned int i = 0;
	for (const IntBox &expected : expected_boxes) {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			if (boxes[i].min[axis] != expected.min[axis] || boxes[i].max[axis] != expected.max[axis]) {
				return false;
			}
		}
		++i;
	}
	return true;
}

bool is_same(const PathVoxels::Voxel &a, const PathVoxels::Voxel &b) {
	return a.kind == b.kind && a.group == b.group && a.shape == b.shape && a.top == b.top &&
			a.box_count == b.box_count && a.first_box == b.first_box && a.cost == b.cost &&
			a.nearby_cost == b.nearby_cost;
}

bool is_same(const PathVoxels &a, const PathVoxels &b) {
	if (a.channel != b.channel || a.voxels.size() != b.voxels.size() || a.boxes.size() != b.boxes.size() ||
		!is_same(a.other_voxels, b.other_voxels) || a.has_nearby_costs != b.has_nearby_costs) {
		return false;
	}
	for (size_t i = 0; i < a.voxels.size(); ++i) {
		if (!is_same(a.voxels[i], b.voxels[i])) {
			return false;
		}
	}
	for (size_t i = 0; i < a.boxes.size(); ++i) {
		if (!(a.boxes[i].min == b.boxes[i].min) || !(a.boxes[i].max == b.boxes[i].max)) {
			return false;
		}
	}
	for (unsigned int kind = 0; kind < PathVoxels::KIND_COUNT; ++kind) {
		if (!(a.lowest_costs[kind] == b.lowest_costs[kind])) {
			return false;
		}
	}
	return true;
}

// IDs of the models of `make_common_mesher`
enum CommonID { //
	ID_AIR,
	ID_CUBE,
	ID_BOTTOM_HALF,
	ID_TOP_HALF,
	ID_STAIRS,
	ID_PLANT,
	ID_FLUID,
	ID_FLUID_WITH_BOX,
	ID_NULL_MODEL,
	ID_WITHOUT_MODEL
};

Ref<VoxelMesherBlocky> make_common_mesher() {
	return make_mesher(
			{ make_model({}),
			  make_cube(),
			  make_box_model(Vector3(), Vector3(1, 0.5, 1)),
			  make_box_model(Vector3(0, 0.5, 0), Vector3(1, 0.5, 1)),
			  make_model({ AABB(Vector3(), Vector3(1, 0.5, 1)), AABB(Vector3(0.5, 0.5, 0), Vector3(0.5, 0.5, 1)) }),
			  make_model({}),
			  make_fluid({}),
			  make_fluid({ AABB(Vector3(), Vector3(1, 0.25, 1)) }),
			  Ref<VoxelBlockyModel>() }
	);
}

const std::initializer_list<IntBox> g_top_half_boxes = { { { 0, HALF, 0 }, { FULL, FULL, FULL } } };
const std::initializer_list<IntBox> g_stairs_boxes = { { { 0, 0, 0 }, { FULL, HALF, FULL } },
													   { { HALF, HALF, 0 }, { FULL, FULL, FULL } } };

void check_auto_kinds(const PathVoxels &voxels) {
	ZN_TEST_ASSERT(voxels.channel == VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(is_empty(voxels, ID_AIR, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(is_slab(voxels, ID_CUBE, PathVoxels::KIND_SOLID, FULL));
	ZN_TEST_ASSERT(is_slab(voxels, ID_BOTTOM_HALF, PathVoxels::KIND_SOLID, HALF));
	ZN_TEST_ASSERT(has_boxes(voxels, ID_TOP_HALF, PathVoxels::KIND_SOLID, FULL, g_top_half_boxes));
	ZN_TEST_ASSERT(has_boxes(voxels, ID_STAIRS, PathVoxels::KIND_SOLID, FULL, g_stairs_boxes));
	ZN_TEST_ASSERT(is_empty(voxels, ID_PLANT, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(is_empty(voxels, ID_FLUID, PathVoxels::KIND_LIQUID));
	ZN_TEST_ASSERT(is_slab(voxels, ID_FLUID_WITH_BOX, PathVoxels::KIND_SOLID, FULL / 4));
	ZN_TEST_ASSERT(is_empty(voxels, ID_NULL_MODEL, PathVoxels::KIND_OPEN));
	for (const uint32_t id : { uint32_t(ID_WITHOUT_MODEL), 65535u, 65536u, std::numeric_limits<uint32_t>::max() }) {
		ZN_TEST_ASSERT(is_empty(voxels, id, PathVoxels::KIND_OPEN));
		ZN_TEST_ASSERT(voxels.get_voxel(id).cost == PathVoxels::COST_ONE);
	}
}

} // namespace

void test_path_table_auto_kind() {
	const Ref<VoxelMesherBlocky> mesher = make_common_mesher();
	check_auto_kinds(*build(mesher, make_table()));
	// Without a table, all voxels have the default settings
	check_auto_kinds(*build(mesher, Ref<VoxelPathTable>()));
}

void test_path_table_chosen_kinds() {
	const Ref<VoxelMesherBlocky> mesher = make_common_mesher();
	const auto build_with_kind = [&mesher](const VoxelPathTable::Kind kind) {
		Ref<VoxelPathTable> table = make_table();
		for (int id = 0; id <= ID_WITHOUT_MODEL; ++id) {
			table->set_voxel_kind(id, kind);
			ZN_TEST_ASSERT(table->get_voxel_kind(id) == kind);
		}
		PathVoxelsPtr voxels = build(mesher, table);
		// IDs without settings and without a model
		ZN_TEST_ASSERT(is_empty(*voxels, ID_WITHOUT_MODEL + 1, PathVoxels::KIND_OPEN));
		return voxels;
	};

	check_auto_kinds(*build_with_kind(VoxelPathTable::KIND_AUTO));

	{
		const PathVoxelsPtr voxels = build_with_kind(VoxelPathTable::KIND_OPEN);
		for (int id = 0; id <= ID_WITHOUT_MODEL; ++id) {
			ZN_TEST_ASSERT(is_empty(*voxels, id, PathVoxels::KIND_OPEN));
		}
	}
	{
		// Full cubes if there are no boxes
		const PathVoxels::Kind kind = PathVoxels::KIND_SOLID;
		const PathVoxelsPtr voxels = build_with_kind(VoxelPathTable::KIND_SOLID);
		ZN_TEST_ASSERT(is_slab(*voxels, ID_AIR, kind, FULL));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_CUBE, kind, FULL));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_BOTTOM_HALF, kind, HALF));
		ZN_TEST_ASSERT(has_boxes(*voxels, ID_TOP_HALF, kind, FULL, g_top_half_boxes));
		ZN_TEST_ASSERT(has_boxes(*voxels, ID_STAIRS, kind, FULL, g_stairs_boxes));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_PLANT, kind, FULL));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_FLUID, kind, FULL));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_FLUID_WITH_BOX, kind, FULL / 4));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_NULL_MODEL, kind, FULL));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_WITHOUT_MODEL, kind, FULL));
	}
	for (const PathVoxels::Kind kind : { PathVoxels::KIND_CLIMBABLE, PathVoxels::KIND_LIQUID }) {
		// Boxes still count, and nothing is added if there are none
		const PathVoxelsPtr voxels = build_with_kind(static_cast<VoxelPathTable::Kind>(kind));
		ZN_TEST_ASSERT(is_empty(*voxels, ID_AIR, kind));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_CUBE, kind, FULL));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_BOTTOM_HALF, kind, HALF));
		ZN_TEST_ASSERT(has_boxes(*voxels, ID_TOP_HALF, kind, FULL, g_top_half_boxes));
		ZN_TEST_ASSERT(has_boxes(*voxels, ID_STAIRS, kind, FULL, g_stairs_boxes));
		ZN_TEST_ASSERT(is_empty(*voxels, ID_PLANT, kind));
		ZN_TEST_ASSERT(is_empty(*voxels, ID_FLUID, kind));
		ZN_TEST_ASSERT(is_slab(*voxels, ID_FLUID_WITH_BOX, kind, FULL / 4));
		ZN_TEST_ASSERT(is_empty(*voxels, ID_WITHOUT_MODEL, kind));
	}
	for (const PathVoxels::Kind kind : { PathVoxels::KIND_CLOSED, PathVoxels::KIND_FORBIDDEN }) {
		const PathVoxelsPtr voxels = build_with_kind(static_cast<VoxelPathTable::Kind>(kind));
		for (int id = 0; id <= ID_WITHOUT_MODEL; ++id) {
			ZN_TEST_ASSERT(is_slab(*voxels, id, kind, FULL));
		}
		ZN_TEST_ASSERT(voxels->boxes.size() == 0);
	}
}

void test_path_table_boxes() {
	const real_t inf = std::numeric_limits<real_t>::infinity();
	const real_t nan = std::numeric_limits<real_t>::quiet_NaN();
	const PathVoxels::Kind solid = PathVoxels::KIND_SOLID;

	const auto build_boxes = [](std::initializer_list<AABB> boxes) {
		return build(make_mesher({ make_model({}), make_model(boxes) }), Ref<VoxelPathTable>());
	};
	const auto is_open = [&build_boxes](std::initializer_list<AABB> boxes) {
		return is_empty(*build_boxes(boxes), 1, PathVoxels::KIND_OPEN);
	};

	// Rounded to the nearest whole number: 0.1 is 409.6, 0.3 is 1228.8, and 0.4 is 1638.4
	ZN_TEST_ASSERT(has_boxes(
			*build_boxes({ AABB(Vector3(0.1, 0.3, 0.4), Vector3(0.2, 0.1, 0.5)) }),
			1,
			solid,
			1638,
			{ { { 410, 1229, 1638 }, { 1229, 1638, 3686 } } }
	));
	// Rounding does not turn cubes and slabs into boxes
	const real_t almost_one = 0.7 + 0.29999;
	ZN_TEST_ASSERT(is_slab(
			*build_boxes({ AABB(Vector3(0.00001, -0.00001, 0.00001), Vector3(almost_one, 0.50002, almost_one)) }),
			1,
			solid,
			HALF
	));
	// But something as thin as one unit does
	ZN_TEST_ASSERT(has_boxes(
			*build_boxes({ AABB(Vector3(1.0 / FULL, 0, 0), Vector3(1, 1, 1)) }),
			1,
			solid,
			FULL,
			{ { { 1, 0, 0 }, { FULL, FULL, FULL } } }
	));

	// Cut off at the voxel
	ZN_TEST_ASSERT(is_slab(*build_boxes({ AABB(Vector3(-1, -2, -3), Vector3(5, 3.5, 7)) }), 1, solid, FULL));
	ZN_TEST_ASSERT(is_slab(*build_boxes({ AABB(Vector3(0, 0, 0), Vector3(1, 1.5, 1)) }), 1, solid, FULL));
	ZN_TEST_ASSERT(has_boxes(
			*build_boxes({ AABB(Vector3(0.5, -1, -1), Vector3(9, 1.25, 1.5)) }),
			1,
			solid,
			FULL / 4,
			{ { { HALF, 0, 0 }, { FULL, FULL / 4, HALF } } }
	));
	ZN_TEST_ASSERT(
			is_slab(*build_boxes({ AABB(Vector3(-1e30, -1e30, -1e30), Vector3(2e30, 2e30, 2e30)) }), 1, solid, FULL)
	);
	ZN_TEST_ASSERT(is_slab(*build_boxes({ AABB(Vector3(), Vector3(inf, inf, inf)) }), 1, solid, FULL));

	// Outside, also when touching the voxel
	for (unsigned int axis = 0; axis < 3; ++axis) {
		for (const real_t position : { -2.0, -1.0, 1.0, 1.5 }) {
			Vector3 v;
			v[axis] = position;
			ZN_TEST_ASSERT(is_open({ AABB(v, Vector3(1, 1, 1)) }));
		}
		// Not valid
		for (const real_t position : { real_t(0), nan, inf, -inf }) {
			for (const real_t size : { real_t(-0.5), nan, -inf }) {
				AABB aabb(Vector3(), Vector3(1, 1, 1));
				aabb.position[axis] = position;
				aabb.size[axis] = size;
				ZN_TEST_ASSERT(is_open({ aabb }));
			}
		}
		AABB nan_aabb(Vector3(), Vector3(1, 1, 1));
		nan_aabb.position[axis] = nan;
		ZN_TEST_ASSERT(is_open({ nan_aabb }));
	}
	// A solid voxel without any box in it is a full cube
	{
		Ref<VoxelPathTable> table = make_table();
		table->set_voxel_kind(0, VoxelPathTable::KIND_SOLID);
		const Ref<VoxelMesherBlocky> mesher = make_mesher({ make_box_model(Vector3(0, 1, 0), Vector3(1, 1, 1)) });
		ZN_TEST_ASSERT(is_slab(*build(mesher, table), 0, solid, FULL));
	}

	// Flat boxes are obstacles for `VoxelBoxMover`. They get the smallest thickness.
	ZN_TEST_ASSERT(is_slab(*build_boxes({ AABB(Vector3(), Vector3(1, 0, 1)) }), 1, solid, 1));
	ZN_TEST_ASSERT(has_boxes(
			*build_boxes({ AABB(Vector3(0, 1, 0), Vector3(1, 0, 1)), AABB(Vector3(0.5, 0, 0), Vector3(0, 1, 1)) }),
			1,
			solid,
			FULL,
			{ { { 0, FULL - 1, 0 }, { FULL, FULL, FULL } }, { { HALF, 0, 0 }, { HALF + 1, FULL, FULL } } }
	));

	// Boxes inside of a slab are not needed, whatever the order
	const AABB slab(Vector3(), Vector3(1, 0.5, 1));
	const AABB low_box(Vector3(0.25, 0.25, 0.25), Vector3(0.5, 0.25, 0.5));
	const AABB outer_box(Vector3(0, 5, 0), Vector3(1, 1, 1));
	ZN_TEST_ASSERT(is_slab(*build_boxes({ slab, low_box, outer_box }), 1, solid, HALF));
	ZN_TEST_ASSERT(is_slab(*build_boxes({ outer_box, low_box, slab }), 1, solid, HALF));
	{
		// Boxes of other models stay where they are
		const PathVoxelsPtr voxels =
				build(make_mesher(
							  { make_box_model(Vector3(0, 0.5, 0), Vector3(1, 0.5, 1)),
								make_model({ low_box, slab }),
								make_box_model(Vector3(0, 0, 0), Vector3(0.5, 0.5, 1)) }
					  ),
					  Ref<VoxelPathTable>());
		ZN_TEST_ASSERT(has_boxes(*voxels, 0, solid, FULL, g_top_half_boxes));
		ZN_TEST_ASSERT(is_slab(*voxels, 1, solid, HALF));
		ZN_TEST_ASSERT(has_boxes(*voxels, 2, solid, HALF, { { { 0, 0, 0 }, { HALF, HALF, FULL } } }));
		ZN_TEST_ASSERT(voxels->boxes.size() == 2);
	}
	{
		// More boxes than a voxel can have
		StdVector<AABB> boxes;
		boxes.resize(65535, low_box);
		Ref<VoxelBlockyModel> model = make_model({});
		model->set_collision_aabbs(to_span(boxes));
		PathVoxelsPtr voxels = build(make_mesher({ model }), Ref<VoxelPathTable>());
		ZN_TEST_ASSERT(voxels->get_voxel(0).shape == PathVoxels::SHAPE_BOXES);
		ZN_TEST_ASSERT(voxels->get_boxes(voxels->get_voxel(0)).size() == 65535);

		boxes.push_back(low_box);
		model->set_collision_aabbs(to_span(boxes));
		voxels = build(make_mesher({ model }), Ref<VoxelPathTable>());
		ZN_TEST_ASSERT(is_slab(*voxels, 0, solid, FULL));
		ZN_TEST_ASSERT(voxels->boxes.size() == 0);
	}
}

void test_path_table_collision_mask() {
	Ref<VoxelBlockyModel> cube = make_cube();
	cube->set_collision_mask(1);
	Ref<VoxelBlockyModel> half = make_box_model(Vector3(), Vector3(1, 0.5, 1));
	half->set_collision_mask(2 | 4);
	Ref<VoxelBlockyModel> fluid = make_fluid({ AABB(Vector3(), Vector3(1, 1, 1)) });
	fluid->set_collision_mask(0x80000000);
	const Ref<VoxelMesherBlocky> mesher = make_mesher({ cube, half, fluid });

	Ref<VoxelPathTable> table = make_table();
	ZN_TEST_ASSERT(table->get_collision_mask() == 0xffffffff);
	PathVoxelsPtr voxels = build(mesher, table);
	ZN_TEST_ASSERT(is_slab(*voxels, 0, PathVoxels::KIND_SOLID, FULL));
	ZN_TEST_ASSERT(is_slab(*voxels, 1, PathVoxels::KIND_SOLID, HALF));
	ZN_TEST_ASSERT(is_slab(*voxels, 2, PathVoxels::KIND_SOLID, FULL));

	table->set_collision_mask(4 | 8);
	voxels = build(mesher, table);
	ZN_TEST_ASSERT(is_empty(*voxels, 0, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(is_slab(*voxels, 1, PathVoxels::KIND_SOLID, HALF));
	ZN_TEST_ASSERT(is_empty(*voxels, 2, PathVoxels::KIND_LIQUID));

	table->set_collision_mask(0x80000000);
	ZN_TEST_ASSERT(table->get_collision_mask() == 0x80000000);
	voxels = build(mesher, table);
	ZN_TEST_ASSERT(is_empty(*voxels, 0, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(is_empty(*voxels, 1, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(is_slab(*voxels, 2, PathVoxels::KIND_SOLID, FULL));

	// Chosen kinds: boxes that don't match are as if there were none
	table->set_voxel_kind(0, VoxelPathTable::KIND_CLIMBABLE);
	table->set_voxel_kind(1, VoxelPathTable::KIND_SOLID);
	voxels = build(mesher, table);
	ZN_TEST_ASSERT(is_empty(*voxels, 0, PathVoxels::KIND_CLIMBABLE));
	ZN_TEST_ASSERT(is_slab(*voxels, 1, PathVoxels::KIND_SOLID, FULL));
}

void test_path_table_costs_and_groups() {
	const Ref<VoxelMesherBlocky> mesher = make_common_mesher();
	Ref<VoxelPathTable> table = make_table();

	const auto count_lowest_costs = [](const PathVoxels &voxels) {
		unsigned int count = 0;
		for (const FixedArray<uint32_t, PathVoxels::GROUP_COUNT> &costs : voxels.lowest_costs) {
			for (const uint32_t cost : costs) {
				if (cost != PathVoxels::NO_COST) {
					++count;
				}
			}
		}
		return count;
	};

	PathVoxelsPtr voxels = build(mesher, table);
	for (int id = 0; id <= ID_WITHOUT_MODEL; ++id) {
		ZN_TEST_ASSERT(table->get_voxel_cost(id) == 1.0);
		ZN_TEST_ASSERT(table->get_voxel_group(id) == 0);
		ZN_TEST_ASSERT(table->get_voxel_nearby_cost(id) == 0.0);
		const PathVoxels::Voxel &voxel = voxels->get_voxel(id);
		ZN_TEST_ASSERT(voxel.cost == 1000 && voxel.group == 0 && voxel.nearby_cost == 0);
	}
	ZN_TEST_ASSERT(!voxels->has_nearby_costs);
	ZN_TEST_ASSERT(count_lowest_costs(*voxels) == 3);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_OPEN][0] == 1000);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_SOLID][0] == 1000);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_LIQUID][0] == 1000);

	// Costs are rounded to thousandths
	struct Cost {
		double value;
		uint32_t converted;
	};
	for (const Cost cost : { Cost{ 0.1, 100 },
							 Cost{ 0.1f, 100 },
							 Cost{ 100.0, 100000 },
							 Cost{ 0.3, 300 },
							 Cost{ 0.7, 700 },
							 Cost{ 1.0 / 3.0, 333 },
							 Cost{ 1.9999, 2000 },
							 Cost{ 64.123, 64123 } }) {
		table->set_voxel_cost(ID_CUBE, cost.value);
		table->set_voxel_nearby_cost(ID_STAIRS, cost.value);
		ZN_TEST_ASSERT(table->get_voxel_cost(ID_CUBE) == cost.converted / 1000.0);
		ZN_TEST_ASSERT(table->get_voxel_nearby_cost(ID_STAIRS) == cost.converted / 1000.0);
		voxels = build(mesher, table);
		ZN_TEST_ASSERT(voxels->get_voxel(ID_CUBE).cost == cost.converted);
		ZN_TEST_ASSERT(voxels->get_voxel(ID_CUBE).nearby_cost == 0);
		ZN_TEST_ASSERT(voxels->get_voxel(ID_STAIRS).nearby_cost == cost.converted);
		ZN_TEST_ASSERT(voxels->get_voxel(ID_STAIRS).cost == 1000);
		ZN_TEST_ASSERT(voxels->has_nearby_costs);
		ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_SOLID][0] == math::min(cost.converted, 1000u));
	}
	table->set_voxel_nearby_cost(ID_STAIRS, 0.0);
	ZN_TEST_ASSERT(!build(mesher, table)->has_nearby_costs);
	table->clear();

	// Lowest costs are for each kind and group
	table->set_voxel_group(ID_CUBE, 31);
	table->set_voxel_cost(ID_CUBE, 0.5);
	table->set_voxel_group(ID_BOTTOM_HALF, 31);
	table->set_voxel_cost(ID_BOTTOM_HALF, 0.4);
	table->set_voxel_group(ID_TOP_HALF, 31);
	table->set_voxel_cost(ID_TOP_HALF, 7.0);
	table->set_voxel_group(ID_FLUID, 31);
	table->set_voxel_cost(ID_FLUID, 5.0);
	// Settings without a model count too
	table->set_voxel_group(65535, 7);
	table->set_voxel_cost(65535, 0.2);
	table->set_voxel_kind(65535, VoxelPathTable::KIND_CLOSED);
	table->set_voxel_nearby_cost(65535, 0.001);
	ZN_TEST_ASSERT(table->get_voxel_group(ID_CUBE) == 31);
	ZN_TEST_ASSERT(table->get_voxel_group(65535) == 7);
	voxels = build(mesher, table);
	ZN_TEST_ASSERT(voxels->get_voxel(ID_CUBE).group == 31);
	ZN_TEST_ASSERT(voxels->get_voxel(65535).group == 7);
	ZN_TEST_ASSERT(is_slab(*voxels, 65535, PathVoxels::KIND_CLOSED, FULL));
	ZN_TEST_ASSERT(is_empty(*voxels, 65534, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(is_empty(*voxels, 65536, PathVoxels::KIND_OPEN));
	ZN_TEST_ASSERT(voxels->has_nearby_costs);
	ZN_TEST_ASSERT(count_lowest_costs(*voxels) == 5);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_OPEN][0] == 1000);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_SOLID][0] == 1000);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_SOLID][31] == 400);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_LIQUID][31] == 5000);
	ZN_TEST_ASSERT(voxels->lowest_costs[PathVoxels::KIND_CLOSED][7] == 200);

	table->set_collision_mask(1);
	table->clear();
	ZN_TEST_ASSERT(table->get_voxel_kind(65535) == VoxelPathTable::KIND_AUTO);
	ZN_TEST_ASSERT(table->get_voxel_cost(ID_CUBE) == 1.0);
	ZN_TEST_ASSERT(table->get_collision_mask() == 1);
	table->set_collision_mask(0xffffffff);
	voxels = build(mesher, table);
	ZN_TEST_ASSERT(is_same(*voxels, *build(mesher, Ref<VoxelPathTable>())));
}

// Prints errors
void test_path_table_invalid_arguments() {
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const double inf = std::numeric_limits<double>::infinity();

	Ref<VoxelPathTable> table = make_table();
	table->set_voxel_kind(0, VoxelPathTable::KIND_LIQUID);
	table->set_voxel_cost(0, 2.0);
	table->set_voxel_group(0, 3);
	table->set_voxel_nearby_cost(0, 4.0);

	// Changing anything would replace the settings that were given out
	const std::shared_ptr<const PathTableSettings> settings = table->get_shared_settings();

	for (const int64_t id : { int64_t(-1),
							  int64_t(65536),
							  int64_t(1) << 32,
							  std::numeric_limits<int64_t>::min(),
							  std::numeric_limits<int64_t>::max() }) {
		table->set_voxel_kind(id, VoxelPathTable::KIND_SOLID);
		table->set_voxel_cost(id, 5.0);
		table->set_voxel_group(id, 5);
		table->set_voxel_nearby_cost(id, 5.0);
		ZN_TEST_ASSERT(table->get_voxel_kind(id) == VoxelPathTable::KIND_AUTO);
		ZN_TEST_ASSERT(table->get_voxel_cost(id) == 1.0);
		ZN_TEST_ASSERT(table->get_voxel_group(id) == 0);
		ZN_TEST_ASSERT(table->get_voxel_nearby_cost(id) == 0.0);
	}
	for (const int kind : { -1, 7, 1000 }) {
		table->set_voxel_kind(0, static_cast<VoxelPathTable::Kind>(kind));
	}
	for (const double cost : { -1.0, 0.0, 0.099, 100.001, 1e30, inf, -inf, nan }) {
		table->set_voxel_cost(0, cost);
	}
	for (const double cost : { -1.0, -0.001, 100.001, 1e30, inf, -inf, nan }) {
		table->set_voxel_nearby_cost(0, cost);
	}
	for (const int64_t group : { int64_t(-1), int64_t(32), int64_t(256), int64_t(1) << 32 }) {
		table->set_voxel_group(0, group);
	}

	ZN_TEST_ASSERT(table->get_shared_settings() == settings);
	ZN_TEST_ASSERT(table->get_voxel_kind(0) == VoxelPathTable::KIND_LIQUID);
	ZN_TEST_ASSERT(table->get_voxel_cost(0) == 2.0);
	ZN_TEST_ASSERT(table->get_voxel_group(0) == 3);
	ZN_TEST_ASSERT(table->get_voxel_nearby_cost(0) == 4.0);
}

void test_path_table_saving() {
	const Ref<VoxelMesherBlocky> mesher = make_common_mesher();
	Ref<VoxelPathTable> table = make_table();
	table->set_voxel_kind(ID_CUBE, VoxelPathTable::KIND_CLOSED);
	table->set_voxel_cost(ID_BOTTOM_HALF, 0.1);
	table->set_voxel_nearby_cost(ID_STAIRS, 99.999);
	table->set_voxel_group(ID_FLUID, 31);
	table->set_voxel_kind(65535, VoxelPathTable::KIND_FORBIDDEN);
	table->set_voxel_cost(65535, 100.0);
	table->set_voxel_nearby_cost(65535, 0.001);
	table->set_voxel_group(65535, 1);
	table->set_collision_mask(0xf0000001);
	const PathVoxelsPtr voxels = build(mesher, table);

	// The format must stay the same, or old files can't be loaded: version, then ID, kind, group and costs
	PackedInt32Array expected_data;
	for (const int32_t v :
		 { 1, 1, 5, 0, 1000, 0, 2, 0, 0, 100, 0, 4, 0, 0, 1000, 99999, 6, 0, 31, 1000, 0, 65535, 6, 1, 100000, 1 }) {
		expected_data.push_back(v);
	}
	ZN_TEST_ASSERT(PackedInt32Array(table->get("_voxel_data")) == expected_data);

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	for (const char *file_name : { "table.tres", "table.res" }) {
		const String path = test_dir.get_path().path_join(file_name);
		ZN_TEST_ASSERT(zylann::godot::save_resource(table, path) == OK);
		Ref<VoxelPathTable> loaded_table = zylann::godot::load_resource(path);
		ZN_TEST_ASSERT(loaded_table.is_valid());
		ZN_TEST_ASSERT(loaded_table != table);
		ZN_TEST_ASSERT(loaded_table->get_collision_mask() == 0xf0000001);
		ZN_TEST_ASSERT(loaded_table->get_voxel_nearby_cost(ID_STAIRS) == 99.999);
		ZN_TEST_ASSERT(is_same(*build(mesher, loaded_table), *voxels));
	}

	Ref<VoxelPathTable> duplicate = table->duplicate();
	ZN_TEST_ASSERT(is_same(*build(mesher, duplicate), *voxels));
	duplicate->set_voxel_kind(ID_CUBE, VoxelPathTable::KIND_OPEN);
	ZN_TEST_ASSERT(table->get_voxel_kind(ID_CUBE) == VoxelPathTable::KIND_CLOSED);

	// Nothing is saved for default settings, also if they were changed before
	table->set_voxel_kind(ID_CUBE, VoxelPathTable::KIND_AUTO);
	table->set_voxel_cost(ID_BOTTOM_HALF, 1.0);
	table->set_voxel_nearby_cost(ID_STAIRS, 0.0);
	table->set_voxel_group(ID_FLUID, 0);
	table->set_voxel_kind(65535, VoxelPathTable::KIND_AUTO);
	table->set_voxel_cost(65535, 1.0);
	table->set_voxel_nearby_cost(65535, 0.0);
	table->set_voxel_group(65535, 0);
	ZN_TEST_ASSERT(PackedInt32Array(table->get("_voxel_data")).size() == 0);
	ZN_TEST_ASSERT(table->get_shared_settings()->voxels.size() == 0);
}

// Prints errors
void test_path_table_damaged_data() {
	const StdVector<StdVector<int32_t>> damaged_data = {
		{ 0 }, // Unknown versions
		{ 2, 1, 2, 0, 1000, 0 },
		{ -1 },
		{ 1, 1, 2, 0, 1000 }, // Missing and additional numbers
		{ 1, 1, 2, 0, 1000, 0, 5 },
		{ 1, -1, 2, 0, 1000, 0 }, // IDs
		{ 1, 65536, 2, 0, 1000, 0 },
		{ 1, 1, 2, 0, 1000, 0, 1, 2, 0, 1000, 0 },
		{ 1, 2, 2, 0, 1000, 0, 1, 2, 0, 1000, 0 },
		{ 1, 1, -1, 0, 1000, 0 }, // Kinds
		{ 1, 1, 7, 0, 1000, 0 },
		{ 1, 1, 258, 0, 1000, 0 },
		{ 1, 1, 2, -1, 1000, 0 }, // Groups
		{ 1, 1, 2, 32, 1000, 0 },
		{ 1, 1, 2, 0, 99, 0 }, // Costs
		{ 1, 1, 2, 0, 100001, 0 },
		{ 1, 1, 2, 0, -1000, 0 },
		{ 1, 1, 2, 0, 1000, -1 },
		{ 1, 1, 2, 0, 1000, 100001 },
		{ 1, 1, 2, 0, 1000, 0, 2, 9, 0, 1000, 0 }, // Only the second voxel is wrong
	};
	for (const StdVector<int32_t> &values : damaged_data) {
		PackedInt32Array packed_data;
		for (const int32_t v : values) {
			packed_data.push_back(v);
		}
		Ref<VoxelPathTable> table = make_table();
		table->set_voxel_kind(3, VoxelPathTable::KIND_SOLID);
		table->set_collision_mask(5);
		table->set("_voxel_data", packed_data);
		ZN_TEST_ASSERT(table->get_shared_settings()->voxels.size() == 0);
		ZN_TEST_ASSERT(table->get_collision_mask() == 5);
		// It still works
		table->set_voxel_kind(1, VoxelPathTable::KIND_CLOSED);
		ZN_TEST_ASSERT(table->get_voxel_kind(1) == VoxelPathTable::KIND_CLOSED);
	}
}

void test_path_voxels_cache_updates() {
	Ref<VoxelBlockyModel> model = make_box_model(Vector3(), Vector3(1, 0.5, 1));
	Ref<VoxelMesherBlocky> mesher = make_mesher({ make_model({}), model });
	Ref<VoxelBlockyLibraryBase> library = mesher->get_library();
	Ref<VoxelPathTable> table = make_table();
	PathVoxelsCache cache;

	const auto get = [&cache, &mesher, &table]() {
		return cache.get(mesher.ptr(), table.is_valid() ? table->get_shared_settings() : nullptr);
	};

	const PathVoxelsPtr first = get();
	const PathVoxels first_copy = *first;
	ZN_TEST_ASSERT(is_slab(*first, 1, PathVoxels::KIND_SOLID, HALF));
	ZN_TEST_ASSERT(get() == first);

	// Setting the same again is no change
	table->set_voxel_kind(1, VoxelPathTable::KIND_AUTO);
	table->set_voxel_cost(1, 1.0);
	table->set_voxel_group(1, 0);
	table->set_voxel_nearby_cost(1, 0.0);
	table->set_collision_mask(0xffffffff);
	table->clear();
	ZN_TEST_ASSERT(get() == first);

	// Models only count after baking
	model->set_collision_aabb(0, AABB(Vector3(), Vector3(1, 0.25, 1)));
	ZN_TEST_ASSERT(get() == first);
	library->bake();
	const PathVoxelsPtr second = get();
	const PathVoxels second_copy = *second;
	ZN_TEST_ASSERT(is_slab(*second, 1, PathVoxels::KIND_SOLID, FULL / 4));
	ZN_TEST_ASSERT(get() == second);

	// Each setting
	table->set_voxel_kind(1, VoxelPathTable::KIND_LIQUID);
	ZN_TEST_ASSERT(is_slab(*get(), 1, PathVoxels::KIND_LIQUID, FULL / 4));
	table->set_voxel_cost(1, 3.0);
	ZN_TEST_ASSERT(get()->get_voxel(1).cost == 3000);
	table->set_voxel_group(1, 9);
	ZN_TEST_ASSERT(get()->get_voxel(1).group == 9);
	table->set_voxel_nearby_cost(1, 4.0);
	ZN_TEST_ASSERT(get()->get_voxel(1).nearby_cost == 4000);
	table->set_collision_mask(0);
	ZN_TEST_ASSERT(is_empty(*get(), 1, PathVoxels::KIND_LIQUID));
	table->clear();
	ZN_TEST_ASSERT(is_empty(*get(), 1, PathVoxels::KIND_OPEN));

	// Another table, and none
	const PathVoxelsPtr with_mask = get();
	const Ref<VoxelPathTable> old_table = table;
	table = make_table();
	ZN_TEST_ASSERT(is_slab(*get(), 1, PathVoxels::KIND_SOLID, FULL / 4));
	table = old_table;
	ZN_TEST_ASSERT(is_same(*get(), *with_mask));
	table = Ref<VoxelPathTable>();
	ZN_TEST_ASSERT(is_slab(*get(), 1, PathVoxels::KIND_SOLID, FULL / 4));

	// Another library
	mesher->set_library(make_mesher({ make_cube() })->get_library());
	ZN_TEST_ASSERT(is_slab(*get(), 0, PathVoxels::KIND_SOLID, FULL));
	// One that was never baked has no models yet
	Ref<VoxelBlockyLibrary> unbaked_library;
	unbaked_library.instantiate();
	unbaked_library->add_model(make_cube());
	mesher->set_library(unbaked_library);
	ZN_TEST_ASSERT(is_empty(*get(), 0, PathVoxels::KIND_OPEN));
	unbaked_library->bake();
	ZN_TEST_ASSERT(is_slab(*get(), 0, PathVoxels::KIND_SOLID, FULL));

	// Who holds the old ones still reads the same
	ZN_TEST_ASSERT(is_same(*first, first_copy));
	ZN_TEST_ASSERT(is_same(*second, second_copy));

	// The cache does not keep libraries alive
	library = Ref<VoxelBlockyLibraryBase>();
	const ObjectID library_id = ObjectID(unbaked_library->get_instance_id());
	ZN_TEST_ASSERT(ObjectDB::get_instance(library_id) != nullptr);
	unbaked_library = Ref<VoxelBlockyLibrary>();
	mesher->set_library(Ref<VoxelBlockyLibraryBase>());
	ZN_TEST_ASSERT(ObjectDB::get_instance(library_id) == nullptr);
}

// A model must not get anything from the one that had its ID when the library was baked before
void test_path_voxels_cache_replaced_models() {
	const AABB full_box(Vector3(), Vector3(1, 1, 1));
	const Ref<VoxelBlockyModel> no_model;
	const Ref<VoxelMesherBlocky> mesher =
			make_mesher({ make_fluid({}), make_fluid({}), make_fluid({ full_box }), make_cube(), make_model({}) });
	const Ref<VoxelBlockyLibraryBase> library = mesher->get_library();
	PathVoxelsCache cache;
	PathVoxelsPtr voxels = cache.get(mesher.ptr(), nullptr);
	ZN_TEST_ASSERT(is_empty(*voxels, 0, PathVoxels::KIND_LIQUID));
	ZN_TEST_ASSERT(is_slab(*voxels, 2, PathVoxels::KIND_SOLID, FULL));

	TypedArray<VoxelBlockyModel> models;
	models.append(make_model({}));
	models.append(no_model);
	models.append(no_model);
	models.append(no_model);
	models.append(make_fluid({}));
	library->set("models", models);
	library->bake();

	voxels = cache.get(mesher.ptr(), nullptr);
	for (unsigned int id = 0; id < 4; ++id) {
		ZN_TEST_ASSERT(is_empty(*voxels, id, PathVoxels::KIND_OPEN));
	}
	ZN_TEST_ASSERT(is_empty(*voxels, 4, PathVoxels::KIND_LIQUID));
}

// Prints errors
void test_path_voxels_cache_meshers() {
	Ref<VoxelMesherCubes> cubes;
	cubes.instantiate();
	const Ref<VoxelMesherBlocky> blocky = make_common_mesher();
	Ref<VoxelMesherBlocky> blocky_without_library;
	blocky_without_library.instantiate();

	// Settings are not used with cubes
	Ref<VoxelPathTable> table = make_table();
	table->set_voxel_kind(0, VoxelPathTable::KIND_SOLID);
	table->set_voxel_kind(1, VoxelPathTable::KIND_OPEN);
	table->set_voxel_cost(1, 5.0);
	table->set_voxel_group(1, 5);
	table->set_voxel_nearby_cost(1, 5.0);
	table->set_collision_mask(0);

	const auto check_cubes = [](const PathVoxels &voxels) {
		ZN_TEST_ASSERT(voxels.channel == VoxelBuffer::CHANNEL_COLOR);
		ZN_TEST_ASSERT(is_empty(voxels, 0, PathVoxels::KIND_OPEN));
		for (const uint32_t color : { 1u, 255u, 65535u, 65536u, 0xff000000u, 0xffffffffu }) {
			ZN_TEST_ASSERT(is_slab(voxels, color, PathVoxels::KIND_SOLID, FULL));
			const PathVoxels::Voxel &voxel = voxels.get_voxel(color);
			ZN_TEST_ASSERT(voxel.cost == 1000 && voxel.nearby_cost == 0 && voxel.group == 0);
		}
		ZN_TEST_ASSERT(!voxels.has_nearby_costs);
		ZN_TEST_ASSERT(voxels.lowest_costs[PathVoxels::KIND_OPEN][0] == 1000);
		ZN_TEST_ASSERT(voxels.lowest_costs[PathVoxels::KIND_SOLID][0] == 1000);
		ZN_TEST_ASSERT(voxels.lowest_costs[PathVoxels::KIND_SOLID][5] == PathVoxels::NO_COST);
	};

	PathVoxelsCache cache;
	const PathVoxelsPtr cubes_voxels = cache.get(cubes.ptr(), table->get_shared_settings());
	check_cubes(*cubes_voxels);
	ZN_TEST_ASSERT(cache.get(cubes.ptr(), nullptr) == cubes_voxels);

	// Errors
	ZN_TEST_ASSERT(cache.get(nullptr, table->get_shared_settings()) == nullptr);
	ZN_TEST_ASSERT(cache.get(blocky_without_library.ptr(), nullptr) == nullptr);
#ifdef VOXEL_ENABLE_SMOOTH_MESHING
	Ref<VoxelMesherTransvoxel> transvoxel;
	transvoxel.instantiate();
	ZN_TEST_ASSERT(cache.get(transvoxel.ptr(), nullptr) == nullptr);
#endif

	// Going from one mesher to the other
	const PathVoxelsPtr blocky_voxels = cache.get(blocky.ptr(), nullptr);
	check_auto_kinds(*blocky_voxels);
	check_cubes(*cache.get(cubes.ptr(), nullptr));
	check_auto_kinds(*cache.get(blocky.ptr(), nullptr));

	// Also to a library that was never baked, which has no ID of a bake like cubes
	Ref<VoxelBlockyLibrary> unbaked_library;
	unbaked_library.instantiate();
	Ref<VoxelMesherBlocky> unbaked_blocky;
	unbaked_blocky.instantiate();
	unbaked_blocky->set_library(unbaked_library);
	check_cubes(*cache.get(cubes.ptr(), nullptr));
	const PathVoxelsPtr unbaked_voxels = cache.get(unbaked_blocky.ptr(), nullptr);
	ZN_TEST_ASSERT(unbaked_voxels->channel == VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(is_empty(*unbaked_voxels, 1, PathVoxels::KIND_OPEN));
}

// Threads ask while the main thread bakes and changes the table
void test_path_voxels_cache_threads() {
	static const unsigned int THREAD_COUNT = 3;
	static const unsigned int REQUEST_COUNT = 3000;
	// Every so many requests, a thread waits until the library was baked again
	static const unsigned int REQUESTS_PER_WAIT = 20;
	// Besides that, there is a bake for every so many requests
	static const unsigned int REQUESTS_PER_BAKE = 4;
	static const unsigned int MAX_MODELS = 40;
	// Bakes have to fit in the height of a box
	static_assert(
			1 + THREAD_COUNT * REQUEST_COUNT / REQUESTS_PER_BAKE + THREAD_COUNT * REQUEST_COUNT / REQUESTS_PER_WAIT <
			FULL
	);

	// The bake with number `i` has a number of models that depends on `i`, all with boxes of height `i`
	const auto get_model_count = [](const uint32_t bake) { return 1 + bake % MAX_MODELS; };

	struct Context {
		Ref<VoxelMesherBlocky> mesher;
		Ref<VoxelPathTable> table;
		PathVoxelsCache cache;
		std::atomic_uint32_t finished_bakes = { 0 };
		std::atomic_uint32_t requests = { 0 };
		std::atomic_uint32_t waits = { 0 };
		std::atomic_uint32_t running_threads = { THREAD_COUNT };
		std::atomic_uint32_t wrong_answers = { 0 };
	};
	Context context;
	context.table = make_table();

	StdVector<Ref<VoxelBlockyModel>> models;
	for (unsigned int i = 0; i < MAX_MODELS; ++i) {
		models.push_back(make_model({ AABB(), AABB() }));
	}
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();

	const auto bake = [&](const uint32_t number) {
		const real_t height = static_cast<real_t>(number) / FULL;
		TypedArray<VoxelBlockyModel> used_models;
		for (unsigned int i = 0; i < get_model_count(number); ++i) {
			// Two boxes, so that lists of boxes are used too
			models[i]->set_collision_aabb(0, AABB(Vector3(), Vector3(1, height, 0.5)));
			models[i]->set_collision_aabb(1, AABB(Vector3(), Vector3(0.5, height, 1)));
			used_models.append(models[i]);
		}
		library->set("models", used_models);
		library->bake();
		context.finished_bakes = number;
	};
	bake(1);
	context.mesher.instantiate();
	context.mesher->set_library(library);

	Thread threads[THREAD_COUNT];
	for (Thread &thread : threads) {
		thread.start(
				[](void *userdata) {
					Context &ctx = *static_cast<Context *>(userdata);
					uint32_t previous_bake = 0;
					uint32_t previous_cost = 0;
					PathVoxelsPtr held_voxels;
					uint32_t held_bake = 0;

					// Gets the number of the bake, or 0 if the answer is a mix of several ones
					const auto get_bake = [](const PathVoxels &voxels) -> uint32_t {
						const uint32_t number = voxels.get_voxel(0).top;
						const unsigned int count = 1 + number % MAX_MODELS;
						bool valid = voxels.voxels.size() >= count && voxels.boxes.size() == count * 2;
						for (unsigned int id = 0; valid && id < voxels.voxels.size(); ++id) {
							if (id >= count) {
								valid = is_empty(voxels, id, PathVoxels::KIND_OPEN);
								continue;
							}
							valid = has_boxes(
									voxels,
									id,
									PathVoxels::KIND_SOLID,
									number,
									{ { { 0, 0, 0 }, { FULL, number, HALF } }, { { 0, 0, 0 }, { HALF, number, FULL } } }
							);
						}
						return valid ? number : 0;
					};

					for (unsigned int i = 0; i < REQUEST_COUNT; ++i) {
						++ctx.requests;
						if (i % REQUESTS_PER_WAIT == 0) {
							const uint32_t seen_bakes = ctx.finished_bakes;
							++ctx.waits;
							while (ctx.finished_bakes == seen_bakes) {
								std::this_thread::yield();
							}
						}
						const uint32_t min_bake = ctx.finished_bakes;
						const std::shared_ptr<const PathTableSettings> settings = ctx.table->get_shared_settings();
						const uint32_t expected_cost =
								settings->voxels.size() > 0 ? settings->voxels[0].cost : PathVoxels::COST_ONE;
						const PathVoxelsPtr voxels = ctx.cache.get(ctx.mesher.ptr(), settings);
						if (voxels == nullptr) {
							++ctx.wrong_answers;
							continue;
						}
						const uint32_t number = get_bake(*voxels);
						const uint32_t cost = voxels->get_voxel(0).cost;
						// Never older than what was finished before asking
						if (number == 0 || number < min_bake || number < previous_bake || cost != expected_cost ||
							cost < previous_cost) {
							++ctx.wrong_answers;
						}
						previous_bake = number;
						previous_cost = cost;
						if (i % 100 == 0) {
							// What was held for a while did not change
							if (held_voxels != nullptr && get_bake(*held_voxels) != held_bake) {
								++ctx.wrong_answers;
							}
							held_voxels = voxels;
							held_bake = number;
						}
					}
					--ctx.running_threads;
				},
				&context
		);
	}

	// Goes on until all threads have their answers
	uint32_t number = 1;
	while (context.running_threads > 0) {
		if (number >= 1 + context.requests / REQUESTS_PER_BAKE + context.waits) {
			std::this_thread::yield();
			continue;
		}
		++number;
		context.table->set_voxel_cost(0, 1.0 + number * 0.001);
		bake(number);
	}
	for (Thread &thread : threads) {
		thread.wait_to_finish();
	}
	ZN_TEST_ASSERT(context.wrong_answers == 0);
	ZN_TEST_ASSERT(number >= REQUEST_COUNT / REQUESTS_PER_WAIT);
}

} // namespace zylann::voxel::tests
