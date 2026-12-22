#include "test_huge_areas.h"
#include "../../edition/funcs.h"
#include "../../edition/voxel_tool.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/box3i_areas.h"
#include "../../util/testing/test_macros.h"
#include "../../util/voxel_raycast.h"
#include <limits>

#ifdef VOXEL_ENABLE_MODIFIERS
#include "../../modifiers/godot/voxel_modifier_sphere_gd.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#endif

// Areas and positions far beyond the limits of volumes must not overflow, nor loop over every cell they contain.

namespace zylann::voxel::tests {

namespace {

const real_t REAL_INF = std::numeric_limits<real_t>::infinity();
const real_t REAL_NAN = std::numeric_limits<real_t>::quiet_NaN();
const int INT_LOWEST = std::numeric_limits<int32_t>::min();
const int INT_HIGHEST = std::numeric_limits<int32_t>::max();

AABB make_cube_aabb(const real_t position, const real_t size) {
	return AABB(Vector3(position, position, position), Vector3(size, size, size));
}

std::shared_ptr<VoxelBuffer> make_block_voxels(const int block_size) {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(block_size));
	return voxels;
}

} // namespace

void test_box3i_huge() {
	const Box3i bounds(-100, -100, -100, 200, 200, 200);

	// Usual areas are converted by flooring the position and the size
	ZN_TEST_ASSERT(
			aabb_to_box3i_clamped(AABB(Vector3(-1.5, 2.5, 3), Vector3(4.5, 5, 0.5))) == Box3i(-2, 2, 3, 4, 5, 0)
	);

	ZN_TEST_ASSERT(aabb_to_box3i_clamped(make_cube_aabb(-REAL_INF, REAL_INF)).clipped(bounds) == bounds);
	ZN_TEST_ASSERT(aabb_to_box3i_clamped(make_cube_aabb(-1e10, 2e10)).clipped(bounds) == bounds);
	ZN_TEST_ASSERT(
			aabb_to_box3i_clamped(make_cube_aabb(10, REAL_INF)).clipped(bounds) == Box3i(10, 10, 10, 90, 90, 90)
	);
	ZN_TEST_ASSERT(aabb_to_box3i_clamped(make_cube_aabb(1e10, 1e10)).clipped(bounds).is_empty());
	ZN_TEST_ASSERT(aabb_to_box3i_clamped(make_cube_aabb(REAL_NAN, 10)).is_empty());
	ZN_TEST_ASSERT(aabb_to_box3i_clamped(make_cube_aabb(0, REAL_NAN)).is_empty());

	// Clipping, when the end of the box does not fit in an integer
	ZN_TEST_ASSERT(
			Box3i(Vector3i(10, 10, 10), Vector3iUtil::create(INT_HIGHEST)).clipped(bounds) ==
			Box3i(10, 10, 10, 90, 90, 90)
	);

	const Box3i everything = Box3i::from_min_max_clamped(
			Vector3iUtil::create(INT_LOWEST), //
			Vector3iUtil::create(INT_HIGHEST)
	);
	ZN_TEST_ASSERT(everything.padded(2).clipped(bounds) == bounds);
	ZN_TEST_ASSERT(has_more_cells_than(everything, std::numeric_limits<uint64_t>::max()));

	const Box3i small_box(0, 0, 0, 2, 3, 4);
	ZN_TEST_ASSERT(has_more_cells_than(small_box, 23));
	ZN_TEST_ASSERT(!has_more_cells_than(small_box, 24));
	ZN_TEST_ASSERT(!has_more_cells_than(Box3i(0, 0, 0, 0, 3, 4), 0));

	// Small and huge boxes visit keys in the same order
	StdUnorderedMap<Vector3i, int> map;
	const Box3i keys_box(-2, -2, -2, 4, 4, 4);
	StdVector<Vector3i> expected;
	keys_box.for_each_cell([&map, &expected](const Vector3i pos) {
		map[pos] = 0;
		expected.push_back(pos);
	});
	map[Vector3i(50, 0, 0)] = 0;
	for (const Box3i &box : { keys_box, Box3i(-10, -10, -10, 20, 20, 20) }) {
		StdVector<Vector3i> visited;
		for_each_key_in_box(map, box, [&visited](const Vector3i pos) { visited.push_back(pos); });
		ZN_TEST_ASSERT(visited == expected);
	}
	unsigned int count = 0;
	for_each_key_in_box(map, everything, [&count](const Vector3i pos) { ++count; });
	ZN_TEST_ASSERT(count == map.size());
}

void test_get_sdf_interpolated_huge_positions() {
	for (const real_t coordinate : { real_t(3e9), real_t(-3e9), REAL_INF, -REAL_INF, REAL_NAN }) {
		Vector3i min_pos = Vector3iUtil::create(INT_HIGHEST);
		Vector3i max_pos = Vector3iUtil::create(INT_LOWEST);
		get_sdf_interpolated(
				[&min_pos, &max_pos](const Vector3i pos) {
					min_pos = math::min(min_pos, pos);
					max_pos = math::max(max_pos, pos);
					return 1.f;
				},
				Vector3(coordinate, coordinate, coordinate)
		);
		// Overflowing would make these far apart
		for (unsigned int axis = 0; axis < 3; ++axis) {
			ZN_TEST_ASSERT(int64_t(max_pos[axis]) - int64_t(min_pos[axis]) == 1);
		}
	}

	const float sd = get_sdf_interpolated([](const Vector3i pos) { return float(pos.x); }, Vector3(-2.75, 1, 5.5));
	ZN_TEST_ASSERT(Math::is_equal_approx(sd, -2.75f));
}

void test_voxel_raycast_huge_distances() {
	struct Predicate {
		uint32_t &steps;
		int target_x;

		bool operator()(const VoxelRaycastState &rs) const {
			++steps;
			// Stop if it goes on for too long, so the test fails instead of hanging
			return rs.hit_position.x == target_x || steps > 20'000'000;
		}
	};

	struct L {
		static bool raycast(const Vector3 origin, const real_t max_distance, const int target_x, uint32_t &out_steps) {
			Vector3i hit_pos;
			Vector3i prev_pos;
			float distance;
			float prev_distance;
			out_steps = 0;
			return voxel_raycast(
					origin,
					Vector3(1, 0, 0),
					Predicate{ out_steps, target_x },
					max_distance,
					hit_pos,
					prev_pos,
					distance,
					prev_distance
			);
		}
	};

	uint32_t steps;

	// Never hits
	ZN_TEST_ASSERT(!L::raycast(Vector3(0.5, 0.5, 0.5), REAL_INF, -1, steps));
	ZN_TEST_ASSERT(!L::raycast(Vector3(0.5, 0.5, 0.5), 1e30, -1, steps));

	// Starts where the next position would not fit in an integer
	for (const real_t x : { real_t(3e9), real_t(-3e9), REAL_INF, -REAL_INF }) {
		ZN_TEST_ASSERT(!L::raycast(Vector3(x, 0.5, 0.5), 10, 0, steps));
		ZN_TEST_ASSERT(steps == 0);
	}

	// Still hits when the distance is huge
	ZN_TEST_ASSERT(L::raycast(Vector3(0.5, 0.5, 0.5), REAL_INF, 1000, steps));
	ZN_TEST_ASSERT(steps == 1000);
}

void test_voxel_metadata_in_huge_area() {
	VoxelTerrain *terrain = memnew(VoxelTerrain);
	VoxelData &data = terrain->get_storage();
	// All the volume counts as loaded
	data.set_streaming_enabled(false);
	data.set_full_load_completed(true);

	const int block_size = data.get_block_size();
	for (const Vector3i block_pos : { Vector3i(0, 0, 0), Vector3i(1, 2, 0) }) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
		ZN_TEST_ASSERT(data.try_set_block(block_pos, VoxelDataBlock(voxels, 0)));
	}
	const Vector3i pos0(1, 2, 3);
	const Vector3i pos1 = Vector3i(1, 2, 0) * block_size + Vector3i(4, 5, 6);

	{
		Ref<VoxelTool> tool = terrain->get_voxel_tool();
		tool->set_voxel_metadata(pos0, 10);
		tool->set_voxel_metadata(pos1, 11);

		const auto check = [&tool, pos0, pos1](const AABB aabb, const bool expect0, const bool expect1) {
			Ref<godot::VoxelBuffer> found;
			found.instantiate();
			found->create(64, 64, 64);
			// This method takes the same arguments as the callback
			tool->call("for_each_voxel_metadata_in_area", aabb, Callable(found.ptr(), "set_voxel_metadata"));
			ZN_TEST_ASSERT(found->get_voxel_metadata(pos0) == (expect0 ? Variant(10) : Variant()));
			ZN_TEST_ASSERT(found->get_voxel_metadata(pos1) == (expect1 ? Variant(11) : Variant()));
		};

		check(make_cube_aabb(-REAL_INF, REAL_INF), true, true);
		check(make_cube_aabb(-1e10, 2e10), true, true);
		check(make_cube_aabb(0, REAL_INF), true, true);
		check(AABB(Vector3(0, 10, 0), Vector3(1e10, 1e10, 1e10)), false, true);
		check(make_cube_aabb(1e10, 1e10), false, false);
		check(make_cube_aabb(REAL_NAN, 10), false, false);

		// Usual areas
		check(make_cube_aabb(0, 16), true, false);
		check(AABB(Vector3(pos1), Vector3(1, 1, 1)), false, true);
		check(AABB(Vector3(pos1), Vector3(0, 0, 0)), false, false);
	}

	memdelete(terrain);
}

void test_blocky_random_tick_huge_area() {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	{
		Ref<VoxelBlockyModelCube> cube;
		cube.instantiate();
		cube->set_random_tickable(true);
		library->add_model(cube);
	}
	library->bake();

	VoxelData data;
	const int block_size = data.get_block_size();
	data.set_bounds(Box3i(Vector3i(), Vector3iUtil::create(block_size)));
	std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
	ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));

	Ref<godot::VoxelBuffer> receiver;
	receiver.instantiate();
	receiver->create(block_size, block_size, block_size);
	const Callable callback(receiver.ptr(), "set_voxel_metadata");

	RandomPCG random;
	for (const AABB &aabb : {
				 make_cube_aabb(-REAL_INF, REAL_INF),
				 make_cube_aabb(10, 1e10),
				 make_cube_aabb(1e10, 1e10),
				 make_cube_aabb(REAL_NAN, 10),
				 make_cube_aabb(0, 0),
		 }) {
		run_blocky_random_tick(data, aabb, **library, random, 100, 10, 0xffffffff, callback);
	}
	ZN_TEST_ASSERT(receiver->get_buffer().get_voxel_metadata().size() == 0);

	run_blocky_random_tick(data, make_cube_aabb(0, block_size), **library, random, 100, 10, 0xffffffff, callback);
	ZN_TEST_ASSERT(receiver->get_buffer().get_voxel_metadata().size() > 0);
}

#ifdef VOXEL_ENABLE_MODIFIERS

void test_voxel_modifier_huge_area() {
	VoxelLodTerrain *terrain = memnew(VoxelLodTerrain);
	VoxelData &data = terrain->get_storage();
	const int block_size = data.get_block_size();

	const Vector3i near_pos(0, 0, 0);
	const Vector3i far_pos(-1000, 20, 3000);

	const auto set_cached_blocks = [&data, block_size, near_pos, far_pos]() {
		for (const Vector3i block_pos : { near_pos, far_pos }) {
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
			data.try_set_block(
					block_pos,
					VoxelDataBlock(voxels, 0),
					[&voxels](VoxelDataBlock &existing, const VoxelDataBlock &incoming) { existing.set_voxels(voxels); }
			);
		}
	};
	const auto is_cached = [&data](const Vector3i block_pos) { //
		return data.try_get_block_voxels(block_pos) != nullptr;
	};

	godot::VoxelModifierSphere *sphere = memnew(godot::VoxelModifierSphere);
	sphere->set_radius(1.f);
	terrain->add_child(sphere);

	for (const float radius : { 1e10f, std::numeric_limits<float>::infinity() }) {
		set_cached_blocks();
		sphere->set_radius(radius);
		ZN_TEST_ASSERT(!is_cached(near_pos));
		ZN_TEST_ASSERT(!is_cached(far_pos));

		set_cached_blocks();
		sphere->set_radius(1.f);
		ZN_TEST_ASSERT(!is_cached(near_pos));
		ZN_TEST_ASSERT(!is_cached(far_pos));
	}

	// Only has to return
	sphere->set_radius(std::numeric_limits<float>::quiet_NaN());
	sphere->set_radius(1.f);

	// Usual modifiers only affect blocks around them
	set_cached_blocks();
	sphere->set_radius(2.f);
	ZN_TEST_ASSERT(!is_cached(near_pos));
	ZN_TEST_ASSERT(is_cached(far_pos));

	memdelete(terrain);
}

#endif

} // namespace zylann::voxel::tests
