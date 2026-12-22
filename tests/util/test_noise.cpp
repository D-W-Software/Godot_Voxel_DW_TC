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
