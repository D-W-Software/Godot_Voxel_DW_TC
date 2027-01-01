#include "test_huge_areas.h"
#include "../../edition/funcs.h"
#include "../../edition/raycast.h"
#include "../../edition/voxel_raycast_result.h"
#include "../../edition/voxel_tool.h"
#include "../../edition/voxel_tool_buffer.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../terrain/variable_lod/voxel_lod_terrain.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/box3i_areas.h"
#include "../../util/testing/test_macros.h"
#include "../../util/voxel_raycast.h"
#include "../../util/voxel_raycast_box.h"
#include <algorithm>
#include <limits>

#ifdef VOXEL_ENABLE_MODIFIERS
#include "../../modifiers/godot/voxel_modifier_sphere_gd.h"
#endif

#ifdef VOXEL_ENABLE_MESH_SDF
#include "../../edition/voxel_mesh_sdf_gd.h"
#include "../../util/godot/core/packed_arrays.h"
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

	// Keys removed by the action are not visited
	for (const Box3i &box : { keys_box, everything }) {
		StdUnorderedMap<Vector3i, int> shrinking_map = map;
		StdVector<Vector3i> visited;
		for_each_key_in_box(shrinking_map, box, [&visited, &shrinking_map, &expected](const Vector3i pos) {
			visited.push_back(pos);
			shrinking_map.erase(pos);
			shrinking_map.erase(expected[1]);
			shrinking_map.erase(expected.back());
		});
		ZN_TEST_ASSERT(visited.size() == (box == keys_box ? expected.size() - 2 : map.size() - 2));
		ZN_TEST_ASSERT(std::find(visited.begin(), visited.end(), expected[1]) == visited.end());
		ZN_TEST_ASSERT(std::find(visited.begin(), visited.end(), expected.back()) == visited.end());
	}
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

void test_raycast_generic_world_huge_distances() {
	Ref<VoxelMesherCubes> mesher;
	mesher.instantiate();

	VoxelData data;
	data.set_bounds(Box3i(-100, -100, -100, 200, 200, 200));
	std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(data.get_block_size());
	const Vector3i voxel_position(5, 6, 7);
	voxels->set_voxel(1, voxel_position, VoxelBuffer::CHANNEL_COLOR);
	ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));

	const auto raycast = [&data, &mesher](const Transform3D &to_world, const Vector3 dir, const float max_distance) {
		return raycast_generic_world(
				data, mesher, to_world, to_world.xform(Vector3(5.5, 10, 7.5)), dir, max_distance, 0xffffffff, 0, true
		);
	};

	const Vector3 down(0, -1, 0);
	const float inf = std::numeric_limits<float>::infinity();

	for (const float scale : { 0.5f, 1.f, 2.f }) {
		const Transform3D to_world(Basis::from_scale(Vector3(scale, scale, scale)), Vector3(10, -20, 30));
		Ref<VoxelRaycastResult> usual_hit = raycast(to_world, down, 10.f);
		ZN_TEST_ASSERT(usual_hit.is_valid());
		for (const float max_distance : { 1e7f, 1e10f, 1e30f, std::numeric_limits<float>::max(), inf }) {
			Ref<VoxelRaycastResult> hit = raycast(to_world, down, max_distance);
			ZN_TEST_ASSERT(hit.is_valid());
			ZN_TEST_ASSERT(hit->position == voxel_position);
			ZN_TEST_ASSERT(Math::abs(hit->distance_along_ray - 3.f * scale) < 0.001f);
			ZN_TEST_ASSERT(hit->normal.is_equal_approx(usual_hit->normal));
		}
		ZN_TEST_ASSERT(raycast(to_world, down, 2.f * scale).is_null());
	}

	// Negative distances go backwards
	ZN_TEST_ASSERT(raycast(Transform3D(), -down, -10.f).is_valid());
	ZN_TEST_ASSERT(raycast(Transform3D(), -down, -inf).is_valid());
}

void test_voxel_raycast_until_exit() {
	struct Predicate {
		uint32_t steps = 0;

		// Hits nothing. Stops if it goes on for too long, so the test fails instead of being slow.
		bool operator()(const VoxelRaycastState &rs) {
			++steps;
			return steps > 1000;
		}
	};

	const Box3i box(-10, -20, -30, 40, 50, 60);

	struct Ray {
		Vector3 origin;
		Vector3 direction;
		// How many cells are visited before the ray is known to have left the box
		uint32_t max_steps;
	};

	const Ray rays[] = {
		// From inside
		{ Vector3(0.5, 0.5, 0.5), Vector3(1, 0, 0), 29 },
		{ Vector3(0.5, 0.5, 0.5), Vector3(-1, 0, 0), 10 },
		{ Vector3(0.5, 0.5, 0.5), Vector3(0, 1, 0), 29 },
		{ Vector3(0.5, 0.5, 0.5), Vector3(0, -1, 0), 20 },
		{ Vector3(0.5, 0.5, 0.5), Vector3(0, 0, 1), 29 },
		{ Vector3(0.5, 0.5, 0.5), Vector3(0, 0, -1), 30 },
		{ Vector3(0.5, 0.5, 0.5), Vector3(1, -2, 3).normalized(), 140 },
		// From outside, through the box
		{ Vector3(-20.5, 0.5, 0.5), Vector3(1, 0, 0), 50 },
		{ Vector3(50.5, 60.5, 70.5), Vector3(-1, -1, -1).normalized(), 300 },
		// From outside, going away, or next to the box
		{ Vector3(-20.5, 0.5, 0.5), Vector3(-1, 0, 0), 0 },
		{ Vector3(-20.5, 0.5, 0.5), Vector3(0, 1, 0), 0 },
		{ Vector3(0.5, 50.5, 0.5), Vector3(1, 1, 0).normalized(), 0 },
		// From outside, towards the box but missing it
		{ Vector3(-20.5, 25.5, 0.5), Vector3(1, 1, 0).normalized(), 10 },
	};

	for (const Ray &ray : rays) {
		Predicate predicate;
		Vector3i hit_pos;
		Vector3i prev_pos;
		float distance;
		float prev_distance;
		const bool hit = voxel_raycast_until_exit(
				ray.origin,
				ray.direction,
				predicate,
				REAL_INF,
				VoxelRaycastBoxExit(box, ray.direction),
				hit_pos,
				prev_pos,
				distance,
				prev_distance
		);
		ZN_TEST_ASSERT(!hit);
		ZN_TEST_ASSERT(predicate.steps <= ray.max_steps);
	}
}

void test_raycast_bounds() {
	// The same voxels, in a volume with small bounds, and in one so large that rays of this test never leave it
	const Box3i small_bounds(-16, -16, -16, 32, 32, 32);
	const Box3i large_bounds(-4096, -4096, -4096, 8192, 8192, 8192);

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	library->add_model(air);
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	library->add_model(cube);
	library->bake();

	Ref<VoxelMesherBlocky> mesher_blocky;
	mesher_blocky.instantiate();
	mesher_blocky->set_library(library);
	Ref<VoxelMesherCubes> mesher_cubes;
	mesher_cubes.instantiate();
	// Meshers other than those above use the SDF
	Ref<VoxelMesher> mesher_sdf;

	const Ref<VoxelMesher> meshers[] = { mesher_blocky, mesher_cubes, mesher_sdf };

	const Basis rotation(Vector3(1, 2, 3).normalized(), 0.7);
	const Transform3D transforms[] = {
		Transform3D(),
		Transform3D(Basis::from_scale(Vector3(0.5, 0.5, 0.5)), Vector3(10, -20, 30)),
		Transform3D(rotation, Vector3(10, -20, 30)),
		Transform3D(rotation * Basis::from_scale(Vector3(0.5, 2, 3)), Vector3(10, -20, 30)),
		// Mirrored
		Transform3D(rotation * Basis::from_scale(Vector3(2, -2, 2)), Vector3(10, -20, 30)),
	};

	VoxelData small_data;
	VoxelData large_data;
	small_data.set_bounds(small_bounds);
	large_data.set_bounds(large_bounds);

	const int block_size = small_data.get_block_size();
	small_bounds.downscaled(block_size).for_each_cell([&small_data, &large_data, block_size](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
		voxels->fill_f(1.f, VoxelBuffer::CHANNEL_SDF);
		Vector3i pos;
		for (pos.z = 0; pos.z < block_size; ++pos.z) {
			for (pos.x = 0; pos.x < block_size; ++pos.x) {
				for (pos.y = 0; pos.y < block_size; ++pos.y) {
					// Scattered voxels, and some in the corners of the bounds
					const Vector3i vpos = bpos * block_size + pos;
					const bool is_corner = (vpos.x == -16 || vpos.x == 15) && (vpos.y == -16 || vpos.y == 15) &&
							(vpos.z == -16 || vpos.z == 15);
					if (is_corner || (vpos.x * 7 + vpos.y * 31 + vpos.z * 57) % 101 == 0) {
						voxels->set_voxel(1, pos, VoxelBuffer::CHANNEL_TYPE);
						voxels->set_voxel(1, pos, VoxelBuffer::CHANNEL_COLOR);
						voxels->set_voxel_f(-1.f, pos, VoxelBuffer::CHANNEL_SDF);
					}
				}
			}
		}
		ZN_TEST_ASSERT(small_data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
		ZN_TEST_ASSERT(large_data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});

	RandomPCG rng;
	rng.seed(131183);
	const auto random_position = [&rng](const float extent) {
		const float x = extent * (2.f * rng.randf() - 1.f);
		const float y = extent * (2.f * rng.randf() - 1.f);
		const float z = extent * (2.f * rng.randf() - 1.f);
		return Vector3(x, y, z);
	};

	for (const Ref<VoxelMesher> &mesher : meshers) {
		for (const Transform3D &to_world : transforms) {
			unsigned int hit_count = 0;
			unsigned int miss_count = 0;

			const auto check_ray = [&](const Vector3 origin_local, const Vector3 target_local) {
				const Vector3 origin = to_world.xform(origin_local);
				const Vector3 direction = (to_world.xform(target_local) - origin).normalized();
				const float max_distance = 300.f;
				const uint32_t mask = 0xffffffff;

				Ref<VoxelRaycastResult> expected = raycast_generic_world(
						large_data, mesher, to_world, origin, direction, max_distance, mask, 4, true
				);
				Ref<VoxelRaycastResult> hit = raycast_generic_world(
						small_data, mesher, to_world, origin, direction, max_distance, mask, 4, true
				);

				ZN_TEST_ASSERT(hit.is_valid() == expected.is_valid());
				if (hit.is_null()) {
					++miss_count;
					return;
				}
				++hit_count;
				// Exactly the same, as the ray goes through the same cells
				ZN_TEST_ASSERT(hit->position == expected->position);
				ZN_TEST_ASSERT(hit->previous_position == expected->previous_position);
				ZN_TEST_ASSERT(hit->distance_along_ray == expected->distance_along_ray);
				ZN_TEST_ASSERT(hit->normal == expected->normal);
			};

			for (unsigned int i = 0; i < 100; ++i) {
				// From inside of the bounds
				check_ray(random_position(16), random_position(16));
				// From anywhere around, through the bounds
				check_ray(random_position(60), random_position(16));
				// From anywhere around, often missing the bounds
				check_ray(random_position(60), random_position(60));
			}

			// Along the axes of the terrain, to voxels in the corners of the bounds, from both sides
			for (unsigned int axis = 0; axis < 3; ++axis) {
				for (const float side : { -1.f, 1.f }) {
					for (const float corner : { -15.5f, 15.5f }) {
						const Vector3 target(corner, corner, corner);
						Vector3 origin = target;
						origin[axis] = 40.f * side;
						check_ray(origin, target);
						// Just outside of the bounds
						Vector3 outside_offset;
						outside_offset[(axis + 1) % 3] = corner > 0.f ? 1.f : -1.f;
						check_ray(origin + outside_offset, target + outside_offset);
					}
				}
			}

			// Make sure the test covers both
			ZN_TEST_ASSERT(hit_count > 50);
			ZN_TEST_ASSERT(miss_count > 50);
		}
	}
}

void test_raycast_blocky_solid_outside_bounds() {
	// Voxels outside of the bounds have the value 0, which is solid with this library
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	library->add_model(cube);
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	library->add_model(air);
	library->bake();

	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);

	VoxelData data;
	const int block_size = data.get_block_size();
	data.set_bounds(Box3i(Vector3i(), Vector3iUtil::create(block_size)));
	std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
	voxels->fill(1, VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));

	Ref<VoxelRaycastResult> hit = raycast_generic_world(
			data, mesher, Transform3D(), Vector3(5.5, 5.5, 5.5), Vector3(1, 0, 0), 100.f, 0xffffffff, 0, true
	);
	ZN_TEST_ASSERT(hit.is_valid());
	ZN_TEST_ASSERT(hit->position == Vector3i(block_size, 5, 5));
}

void test_voxel_tool_do_box_huge() {
	const Vector3i lowest = Vector3iUtil::create(INT_LOWEST);
	const Vector3i highest = Vector3iUtil::create(INT_HIGHEST);

	// Usual corners
	{
		ops::SdfAxisAlignedBox box;
		box.set_corners(Vector3i(-3, 2, 5), Vector3i(4, 8, 5));
		ZN_TEST_ASSERT(box.center == Vector3f(0.5f, 5.f, 5.f));
		ZN_TEST_ASSERT(box.half_size == Vector3f(3.5f, 3.f, 0.f));
	}

	for (const VoxelBuffer::ChannelId channel : { VoxelBuffer::CHANNEL_SDF, VoxelBuffer::CHANNEL_TYPE }) {
		const auto is_inside = [channel](const VoxelBuffer &voxels, const Vector3i pos) {
			return channel == VoxelBuffer::CHANNEL_SDF ? voxels.get_voxel_f(pos, channel) < 0.f
													   : voxels.get_voxel(pos, channel) == 1;
		};

		// Buffer
		{
			const int size = 8;
			const auto do_box = [channel, size](const Vector3i begin, const Vector3i end) {
				Ref<godot::VoxelBuffer> buffer;
				buffer.instantiate();
				buffer->create(size, size, size);
				Ref<VoxelToolBuffer> tool(memnew(VoxelToolBuffer(buffer)));
				tool->set_channel(channel);
				tool->set_value(1);
				tool->do_box(begin, end);
				return buffer;
			};
			const Vector3i last = Vector3iUtil::create(size - 1);

			Ref<godot::VoxelBuffer> everything = do_box(lowest, highest);
			ZN_TEST_ASSERT(is_inside(everything->get_buffer(), Vector3i()));
			ZN_TEST_ASSERT(is_inside(everything->get_buffer(), last));

			// SDF boxes use 32-bit floats, which are too imprecise to have one side here and the other that far
			if (channel != VoxelBuffer::CHANNEL_SDF) {
				Ref<godot::VoxelBuffer> upper = do_box(Vector3iUtil::create(4), highest);
				ZN_TEST_ASSERT(!is_inside(upper->get_buffer(), Vector3iUtil::create(2)));
				ZN_TEST_ASSERT(is_inside(upper->get_buffer(), last));
			}

			Ref<godot::VoxelBuffer> outside = do_box(highest - Vector3i(5, 5, 5), highest);
			ZN_TEST_ASSERT(!is_inside(outside->get_buffer(), last));

			Ref<godot::VoxelBuffer> usual = do_box(Vector3iUtil::create(2), Vector3iUtil::create(5));
			ZN_TEST_ASSERT(!is_inside(usual->get_buffer(), Vector3iUtil::create(1)));
			ZN_TEST_ASSERT(is_inside(usual->get_buffer(), Vector3iUtil::create(3)));
			ZN_TEST_ASSERT(!is_inside(usual->get_buffer(), Vector3iUtil::create(6)));
		}

		// Terrain
		{
			VoxelTerrain *terrain = memnew(VoxelTerrain);
			VoxelData &data = terrain->get_storage();
			const int block_size = data.get_block_size();
			data.set_bounds(Box3i(Vector3i(), Vector3iUtil::create(block_size)));
			data.set_streaming_enabled(false);
			data.set_full_load_completed(true);
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));
			{
				Ref<VoxelTool> tool = terrain->get_voxel_tool();
				tool->set_channel(channel);
				tool->set_value(1);
				tool->do_box(lowest, highest);
			}
			ZN_TEST_ASSERT(is_inside(*voxels, Vector3i()));
			ZN_TEST_ASSERT(is_inside(*voxels, Vector3iUtil::create(block_size - 1)));
			memdelete(terrain);
		}
	}
}

#ifdef VOXEL_ENABLE_MESH_SDF

void test_stamp_sdf_huge() {
	Ref<VoxelMeshSDF> mesh_sdf;
	mesh_sdf.instantiate();
	{
		const int res = 4;
		PackedFloat32Array sdf;
		for (int i = 0; i < res * res * res; ++i) {
			// Not all the same, otherwise the buffer could count as uniform
			sdf.push_back(i == 0 ? -2.f : -1.f);
		}
		Dictionary d;
		d["res"] = Vector3i(res, res, res);
		d["sdf_f32"] = sdf;
		d["min_pos"] = Vector3(-1, -1, -1);
		d["max_pos"] = Vector3(1, 1, 1);
		mesh_sdf->call("_set_data", d);
		ZN_TEST_ASSERT(mesh_sdf->is_baked());
	}

	VoxelLodTerrain *terrain = memnew(VoxelLodTerrain);
	VoxelData &data = terrain->get_storage();
	const int block_size = data.get_block_size();
	data.set_bounds(Box3i(Vector3i(), Vector3iUtil::create(block_size)));
	data.set_streaming_enabled(false);
	data.set_full_load_completed(true);
	std::shared_ptr<VoxelBuffer> voxels = make_block_voxels(block_size);
	ZN_TEST_ASSERT(data.try_set_block(Vector3i(), VoxelDataBlock(voxels, 0)));

	const Vector3i center = Vector3iUtil::create(block_size / 2);
	const Vector3i corner = Vector3iUtil::create(1);
	const auto stamp = [&terrain, &mesh_sdf](const Vector3 origin, const real_t scale) {
		Ref<VoxelTool> tool = terrain->get_voxel_tool();
		tool->call(
				"stamp_sdf", mesh_sdf, Transform3D(Basis::from_scale(Vector3(scale, scale, scale)), origin), 0.f, 1.f
		);
	};
	const auto is_inside = [&voxels](const Vector3i pos) {
		return voxels->get_voxel_f(pos, VoxelBuffer::CHANNEL_SDF) < 0.f;
	};

	// Outside of the bounds
	stamp(Vector3(1000, 1000, 1000), 4.f);
	ZN_TEST_ASSERT(!is_inside(center));

	// Usual size
	stamp(to_vec3(center), 4.f);
	ZN_TEST_ASSERT(is_inside(center));
	ZN_TEST_ASSERT(!is_inside(corner));

	// Much larger than the volume. This has to return in a reasonable time
	stamp(to_vec3(center), 1e6f);
	ZN_TEST_ASSERT(is_inside(corner));

	memdelete(terrain);
}

#endif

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
