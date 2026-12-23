#include "test_noise.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/noise/fast_noise_lite/fast_noise_lite.h"
#include "../../util/noise/fast_noise_lite/fast_noise_lite_range.h"
#include "../../util/noise/spot_noise.h"
#include "../../util/noise/spot_noise_gd.h"
#include "../../util/testing/test_macros.h"
#include <limits>

namespace zylann::tests {

void test_fnl_range() {
	Ref<ZN_FastNoiseLite> noise;
	noise.instantiate();
	noise->set_noise_type(ZN_FastNoiseLite::TYPE_OPEN_SIMPLEX_2S);
	noise->set_fractal_type(ZN_FastNoiseLite::FRACTAL_NONE);
	// noise->set_fractal_type(ZN_FastNoiseLite::FRACTAL_FBM);
	noise->set_fractal_octaves(1);
	noise->set_fractal_lacunarity(2.0);
	noise->set_fractal_gain(0.5);
	noise->set_period(512);
	noise->set_seed(0);

	const Vector3i min_pos(-1074, 1838, 5587);
	// const Vector3i max_pos(-1073, 1839, 5588);
	const Vector3i max_pos(-1058, 1854, 5603);

	const math::Interval x_range(min_pos.x, max_pos.x - 1);
	const math::Interval y_range(min_pos.y, max_pos.y - 1);
	const math::Interval z_range(min_pos.z, max_pos.z - 1);

	const math::Interval analytic_range = get_fnl_range_3d(**noise, x_range, y_range, z_range);

	math::Interval empiric_range;
	bool first_value = true;
	for (int z = min_pos.z; z < max_pos.z; ++z) {
		for (int y = min_pos.y; y < max_pos.y; ++y) {
			for (int x = min_pos.x; x < max_pos.x; ++x) {
				const float n = noise->get_noise_3d(x, y, z);
				if (first_value) {
					empiric_range.min = n;
					empiric_range.max = n;
					first_value = false;
				} else {
					empiric_range.min = math::min<real_t>(empiric_range.min, n);
					empiric_range.max = math::max<real_t>(empiric_range.max, n);
				}
			}
		}
	}

	ZN_TEST_ASSERT(analytic_range.contains(empiric_range));
}

// Existing terrains depend on these values, so they must not change
void test_fnl_fixed_values() {
	struct TestCase {
		ZN_FastNoiseLite::NoiseType type;
		float expected_2d[2];
		float expected_3d[2];
	};
	const TestCase test_cases[] = {
		{ ZN_FastNoiseLite::TYPE_OPEN_SIMPLEX_2, { -0.569936f, 0.365723f }, { -0.059279f, 0.439449f } },
		{ ZN_FastNoiseLite::TYPE_OPEN_SIMPLEX_2S, { -0.441211f, 0.240473f }, { -0.068422f, 0.422872f } },
		{ ZN_FastNoiseLite::TYPE_CELLULAR, { -0.916147f, -0.782180f }, { -0.548340f, -0.572119f } },
		{ ZN_FastNoiseLite::TYPE_PERLIN, { 0.033921f, 0.392156f }, { -0.269675f, 0.171669f } },
		{ ZN_FastNoiseLite::TYPE_VALUE_CUBIC, { -0.092448f, -0.013333f }, { 0.110743f, -0.041631f } },
		{ ZN_FastNoiseLite::TYPE_VALUE, { -0.130566f, -0.044293f }, { 0.099625f, -0.161781f } },
	};
	const Vector3 positions[2] = { Vector3(-1074.5, 1838.25, 5587.75), Vector3(20.5, -30000.25, -333.5) };
	// Results vary a little with the compiler and the precision of coordinates
	const float tolerance = 0.001f;

	Ref<ZN_FastNoiseLite> noise;
	noise.instantiate();
	noise->set_seed(131);
	noise->set_period(64.f);
	noise->set_fractal_type(ZN_FastNoiseLite::FRACTAL_FBM);
	noise->set_fractal_octaves(3);

	for (const TestCase &test_case : test_cases) {
		noise->set_noise_type(test_case.type);
		for (unsigned int i = 0; i < 2; ++i) {
			const Vector3 pos = positions[i];
			const float n2 = noise->get_noise_2d(pos.x, pos.y);
			const float n3 = noise->get_noise_3d(pos.x, pos.y, pos.z);
			ZN_TEST_ASSERT(Math::abs(n2 - test_case.expected_2d[i]) < tolerance);
			ZN_TEST_ASSERT(Math::abs(n3 - test_case.expected_3d[i]) < tolerance);
		}
	}
}

void test_spot_noise() {
	Ref<ZN_SpotNoise> noise;
	noise.instantiate();
	const float cell_size = 42.f;
	noise->set_cell_size(cell_size);
	noise->set_jitter(0.6f);
	const Rect2 rect(200.f, -20.f, 100.f, 150.f);
	// This wasn't working outside of the (0,0) cell, reported on Discord by Phoenix
	const PackedVector2Array positions = noise->get_spot_positions_in_area_2d(rect);

	// Get cells that we know will generate in the rectangle
	const Vector2i cmin = Vector2i((rect.position / cell_size).ceil());
	const Vector2i cmax = Vector2i(((rect.position + rect.size) / cell_size).floor());
	const Vector2i csize = cmax - cmin;

	const int minimum_expected_spot_count = csize.x * csize.y;
	const int obtained_spot_count = positions.size();
	ZN_TEST_ASSERT(obtained_spot_count >= minimum_expected_spot_count);
}

// Existing terrains depend on these values, so they must not change
void test_spot_noise_fixed_values() {
	struct HashTestCase {
		Vector3i cell;
		int seed;
		int expected_hash_2d;
		int expected_hash_3d;
	};
	const HashTestCase hash_test_cases[] = {
		{ Vector3i(0, 0, 0), 0, 0, 0 },
		{ Vector3i(1, 2, 3), 0, -1467081833, -643727610 },
		{ Vector3i(-3, 5, -1), 131, -218018725, -1513372226 },
		{ Vector3i(1000, -2000, 3000), -7, -1501368499, -638141579 },
		{ Vector3i(-123456, 654321, -777777), 2147483647, -1889354086, 1099426503 },
	};
	for (const HashTestCase &test_case : hash_test_cases) {
		const Vector3i cell = test_case.cell;
		ZN_TEST_ASSERT(SpotNoise::hash2(Vector2i(cell.x, cell.y), test_case.seed) == test_case.expected_hash_2d);
		ZN_TEST_ASSERT(SpotNoise::hash3(cell, test_case.seed) == test_case.expected_hash_3d);
	}

	struct PositionTestCase {
		Vector3i cell;
		int seed;
		Vector2 expected_position_2d;
		Vector3 expected_position_3d;
	};
	const PositionTestCase position_test_cases[] = {
		{ Vector3i(1, 2, 3), 0, Vector2(13.03887, 25.79213), Vector3(16.27930, 22.96387, 34.50195) },
		{ Vector3i(-3, 5, -1), 131, Vector2(-26.00866, 57.24624), Vector3(-25.32227, 56.17676, -4.55078) },
	};
	const float cell_size = 10.f;
	const real_t tolerance = 0.001;

	Ref<ZN_SpotNoise> noise;
	noise.instantiate();
	noise->set_cell_size(cell_size);
	noise->set_spot_radius(1.f);
	noise->set_jitter(0.5f);

	for (const PositionTestCase &test_case : position_test_cases) {
		noise->set_seed(test_case.seed);
		const Vector3 origin = Vector3(test_case.cell) * cell_size;

		const Vector2 expected_2d = test_case.expected_position_2d;
		const PackedVector2Array positions_2d =
				noise->get_spot_positions_in_area_2d(Rect2(origin.x, origin.y, cell_size, cell_size));
		ZN_TEST_ASSERT(positions_2d.size() == 1);
		ZN_TEST_ASSERT(positions_2d[0].distance_to(expected_2d) < tolerance);
		ZN_TEST_ASSERT(noise->get_noise_2dv(expected_2d) == 1.f);
		ZN_TEST_ASSERT(noise->get_noise_2dv(expected_2d + Vector2(1.5, 0)) == 0.f);

		const Vector3 expected_3d = test_case.expected_position_3d;
		const PackedVector3Array positions_3d =
				noise->get_spot_positions_in_area_3d(AABB(origin, Vector3(cell_size, cell_size, cell_size)));
		ZN_TEST_ASSERT(positions_3d.size() == 1);
		ZN_TEST_ASSERT(positions_3d[0].distance_to(expected_3d) < tolerance);
		ZN_TEST_ASSERT(noise->get_noise_3dv(expected_3d) == 1.f);
		ZN_TEST_ASSERT(noise->get_noise_3dv(expected_3d + Vector3(1.5, 0, 0)) == 0.f);
	}
}

// Cells at these positions don't fit in integers
void test_spot_noise_far_away() {
	Ref<ZN_SpotNoise> noise;
	noise.instantiate();
	noise->set_cell_size(10.f);

	const real_t far_coords[] = { 3e10, -3e10, 1e30, -1e30 };
	for (const real_t c : far_coords) {
		// Floats are not precise enough there to tell if there is a spot
		const float n2 = noise->get_noise_2d(c, 5);
		const float n3 = noise->get_noise_3d(5, c, c);
		ZN_TEST_ASSERT(n2 == 0.f || n2 == 1.f);
		ZN_TEST_ASSERT(n3 == 0.f || n3 == 1.f);
	}

	const real_t infinity = std::numeric_limits<real_t>::infinity();
	const real_t non_finite_coords[] = { infinity, -infinity, std::numeric_limits<real_t>::quiet_NaN() };
	for (const real_t c : non_finite_coords) {
		ZN_TEST_ASSERT(noise->get_noise_2d(c, 5) == 0.f);
		ZN_TEST_ASSERT(noise->get_noise_3d(5, c, c) == 0.f);
	}
}

void test_spot_noise_positions_in_area() {
	Ref<ZN_SpotNoise> noise;
	noise.instantiate();
	const float cell_size = 4.f;
	const float jitter = 0.5f;
	const int seed = 131;
	noise->set_cell_size(cell_size);
	noise->set_jitter(jitter);
	noise->set_seed(seed);

	// The areas are aligned with cells, so there must be exactly one spot per cell, in the order of iteration
	{
		const Vector2i cmin(-3, 5);
		const Vector2i csize(7, 4);
		const PackedVector2Array positions =
				noise->get_spot_positions_in_area_2d(Rect2(Vector2(cmin) * cell_size, Vector2(csize) * cell_size));
		ZN_TEST_ASSERT(positions.size() == csize.x * csize.y);
		int i = 0;
		Vector2i cpos;
		for (cpos.y = cmin.y; cpos.y < cmin.y + csize.y; ++cpos.y) {
			for (cpos.x = cmin.x; cpos.x < cmin.x + csize.x; ++cpos.x) {
				const Vector2 expected_position =
						(Vector2(cpos) + to_vec2(SpotNoise::get_spot_position_2d_norm(cpos, jitter, seed))) * cell_size;
				ZN_TEST_ASSERT(positions[i].is_equal_approx(expected_position));
				++i;
			}
		}
	}
	{
		const Vector3i cmin(-3, 5, -1);
		const Vector3i csize(7, 4, 3);
		const PackedVector3Array positions =
				noise->get_spot_positions_in_area_3d(AABB(Vector3(cmin) * cell_size, Vector3(csize) * cell_size));
		ZN_TEST_ASSERT(positions.size() == csize.x * csize.y * csize.z);
		int i = 0;
		Vector3i cpos;
		for (cpos.z = cmin.z; cpos.z < cmin.z + csize.z; ++cpos.z) {
			for (cpos.y = cmin.y; cpos.y < cmin.y + csize.y; ++cpos.y) {
				for (cpos.x = cmin.x; cpos.x < cmin.x + csize.x; ++cpos.x) {
					const Vector3 expected_position =
							(Vector3(cpos) + to_vec3(SpotNoise::get_spot_position_3d_norm(cpos, jitter, seed))) *
							cell_size;
					ZN_TEST_ASSERT(positions[i].is_equal_approx(expected_position));
					++i;
				}
			}
		}
	}

	// Empty areas have no spots
	ZN_TEST_ASSERT(noise->get_spot_positions_in_area_2d(Rect2()).size() == 0);
	ZN_TEST_ASSERT(noise->get_spot_positions_in_area_3d(AABB()).size() == 0);
}

// Prints errors on purpose
void test_spot_noise_area_limit() {
	struct L {
		static void test_rejected(const ZN_SpotNoise &noise, const Vector3 position, const Vector3 size) {
			const Rect2 rect(position.x, position.y, size.x, size.y);
			ZN_TEST_ASSERT(noise.get_spot_positions_in_area_2d(rect).size() == 0);
			ZN_TEST_ASSERT(noise.get_spot_positions_in_area_3d(AABB(position, size)).size() == 0);
		}
	};

	Ref<ZN_SpotNoise> noise;
	noise.instantiate();
	noise->set_cell_size(1.f);

	// Exactly at the limit, then one more row of cells
	const int max_size_2d = 2048;
	ZN_TEST_ASSERT(max_size_2d * max_size_2d == ZN_SpotNoise::MAX_SEARCHED_CELL_COUNT);
	ZN_TEST_ASSERT(
			noise->get_spot_positions_in_area_2d(Rect2(0, 0, max_size_2d, max_size_2d)).size() ==
			ZN_SpotNoise::MAX_SEARCHED_CELL_COUNT
	);
	ZN_TEST_ASSERT(noise->get_spot_positions_in_area_2d(Rect2(0, 0, max_size_2d, max_size_2d + 1)).size() == 0);
	ZN_TEST_ASSERT(noise->get_spot_positions_in_area_3d(AABB(Vector3(), Vector3(162, 162, 162))).size() == 0);

	// Huge areas. The number of cells of some of them would wrap around in 32-bit or 64-bit integers.
	L::test_rejected(**noise, Vector3(), Vector3(65536, 65536, 65536));
	L::test_rejected(**noise, Vector3(-2e9, -2e9, -2e9), Vector3(4e9, 4e9, 4e9));
	L::test_rejected(**noise, Vector3(-1e30, -1e30, -1e30), Vector3(2e30, 2e30, 2e30));

	// Small area, but too far away
	L::test_rejected(**noise, Vector3(1e10, 1e10, 1e10), Vector3(1e5, 1e5, 1e5));

	// Non-finite values
	const real_t nan = std::numeric_limits<real_t>::quiet_NaN();
	const real_t inf = std::numeric_limits<real_t>::infinity();
	L::test_rejected(**noise, Vector3(nan, 0, 0), Vector3(1, 1, 1));
	L::test_rejected(**noise, Vector3(), Vector3(1, nan, 1));
	L::test_rejected(**noise, Vector3(-inf, 0, 0), Vector3(1, 1, 1));
	L::test_rejected(**noise, Vector3(), Vector3(1, inf, 1));

	// Tiny cells. The size gets clamped to a minimum.
	noise->set_cell_size(0.f);
	L::test_rejected(**noise, Vector3(), Vector3(1000, 1000, 1000));
}

} // namespace zylann::tests
