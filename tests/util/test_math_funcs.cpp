#include "test_math_funcs.h"
#include "../../util/math/color8.h"
#include "../../util/math/conv.h"
#include "../../util/math/funcs.h"
#include "../../util/math/vector3i.h"
#include "../../util/noise/spot_noise.h"
#include "../../util/testing/test_macros.h"
#include <limits>

namespace zylann::tests {

void test_wrap() {
	struct L {
		static void test(int d) {
			int expected = 0;

			const int range_min = -d * 10;
			const int range_max = d * 10;

			for (int x = range_min; x < range_max; ++x) {
				const int result = math::wrap(x, d);

				ZN_TEST_ASSERT(result == expected);

				++expected;
				if (expected == d) {
					expected = 0;
				}
			}
		}
	};

	for (int d = 1; d < 10; ++d) {
		L::test(d);
	}
}

namespace {

template <typename T>
void test_to_int32_saturated_t() {
	const int32_t int_min = std::numeric_limits<int32_t>::min();
	const int32_t int_max = std::numeric_limits<int32_t>::max();
	const T infinity = std::numeric_limits<T>::infinity();

	// Same as a cast when the number fits
	const T valid_numbers[] = { 0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 1.99, -1.99, 123456.7, -123456.7, 1e9, -1e9 };
	for (const T x : valid_numbers) {
		ZN_TEST_ASSERT(math::to_int32_saturated(x) == static_cast<int32_t>(x));
	}

	// Limits
	const T limit = 2147483648.0;
	const T below_limit = std::nextafter(limit, T(0));
	ZN_TEST_ASSERT(math::to_int32_saturated(below_limit) == static_cast<int32_t>(below_limit));
	ZN_TEST_ASSERT(math::to_int32_saturated(limit) == int_max);
	ZN_TEST_ASSERT(math::to_int32_saturated(-below_limit) == static_cast<int32_t>(-below_limit));
	ZN_TEST_ASSERT(math::to_int32_saturated(-limit) == int_min);
	ZN_TEST_ASSERT(math::to_int32_saturated(std::nextafter(-limit, -infinity)) == int_min);

	// Too large or not finite
	ZN_TEST_ASSERT(math::to_int32_saturated(T(1e30)) == int_max);
	ZN_TEST_ASSERT(math::to_int32_saturated(T(-1e30)) == int_min);
	ZN_TEST_ASSERT(math::to_int32_saturated(infinity) == int_max);
	ZN_TEST_ASSERT(math::to_int32_saturated(-infinity) == int_min);
	ZN_TEST_ASSERT(math::to_int32_saturated(std::numeric_limits<T>::quiet_NaN()) == 0);
}

} // namespace

void test_to_int32_saturated() {
	test_to_int32_saturated_t<float>();
	test_to_int32_saturated_t<double>();
}

void test_float_vector_to_int_conversions() {
	const int32_t int_min = std::numeric_limits<int32_t>::min();
	const int32_t int_max = std::numeric_limits<int32_t>::max();
	const float nan = std::numeric_limits<float>::quiet_NaN();

	const Vector3 v(1.5, -1.5, -0.25);
	const Vector3f vf(1.5f, -1.5f, -0.25f);
	ZN_TEST_ASSERT(to_vec3i(v) == Vector3i(1, -1, 0));
	ZN_TEST_ASSERT(to_vec3i(vf) == Vector3i(1, -1, 0));
	ZN_TEST_ASSERT(to_vec2i(Vector2(1.5, -1.5)) == Vector2i(1, -1));
	ZN_TEST_ASSERT(to_vec2i(Vector2f(1.5f, -1.5f)) == Vector2i(1, -1));
	ZN_TEST_ASSERT(math::floor_to_int(v) == Vector3i(1, -2, -1));
	ZN_TEST_ASSERT(math::floor_to_int(vf) == Vector3i(1, -2, -1));
	ZN_TEST_ASSERT(math::ceil_to_int(v) == Vector3i(2, -1, 0));
	ZN_TEST_ASSERT(math::ceil_to_int(vf) == Vector3i(2, -1, 0));
	ZN_TEST_ASSERT(math::round_to_int(v) == Vector3i(2, -2, 0));

	const Vector3 invalid(1e20, -1e20, nan);
	const Vector3f invalid_f(1e20f, -1e20f, nan);
	const Vector3i expected(int_max, int_min, 0);
	ZN_TEST_ASSERT(to_vec3i(invalid) == expected);
	ZN_TEST_ASSERT(to_vec3i(invalid_f) == expected);
	ZN_TEST_ASSERT(to_vec2i(Vector2(1e20, nan)) == Vector2i(int_max, 0));
	ZN_TEST_ASSERT(to_vec2i(Vector2f(-1e20f, nan)) == Vector2i(int_min, 0));
	ZN_TEST_ASSERT(math::floor_to_int(invalid) == expected);
	ZN_TEST_ASSERT(math::floor_to_int(invalid_f) == expected);
	ZN_TEST_ASSERT(math::ceil_to_int(invalid) == expected);
	ZN_TEST_ASSERT(math::ceil_to_int(invalid_f) == expected);
	ZN_TEST_ASSERT(math::round_to_int(invalid) == expected);
}

void test_spot_noise_range_far_away() {
	using namespace math;
	const float infinity = std::numeric_limits<float>::infinity();
	const Interval size = Interval::from_single_value(1.f);
	const Interval close(1.f, 2.f);
	// Cells that don't fit in integers: these must end, and the result is unknown
	const Interval far_intervals[] = {
		Interval(1e12f, 2e12f),
		Interval::from_single_value(1e12f),
		Interval::from_single_value(-1e12f),
		Interval(infinity, infinity),
		Interval(-infinity, infinity),
		Interval(-1e12f, 1e12f),
		// Cells that fit in integers, but are too many to check. Some counts don't fit in 32 bits.
		Interval(0.f, 1e10f),
		Interval(-2e10f, 2e10f)
	};
	for (const Interval &a : far_intervals) {
		const Interval results[] = {
			SpotNoise::spot_noise_2d_range(Interval2{ a, close }, 10.f, size, 0.5f, 131),
			SpotNoise::spot_noise_2d_range(Interval2{ a, a }, 10.f, size, 0.5f, 131),
			SpotNoise::spot_noise_3d_range(Interval3{ close, a, close }, 10.f, size, 0.5f, 131),
			SpotNoise::spot_noise_3d_range(Interval3{ a, a, a }, 10.f, size, 0.5f, 131),
		};
		for (const Interval &r : results) {
			ZN_TEST_ASSERT(r.min == 0.f && r.max == 1.f);
		}
	}
	// Without jitter, spots are at the center of cells, so the corner of a cell has none
	const Interval corner(0.f, 0.5f);
	const Interval r2 = SpotNoise::spot_noise_2d_range(Interval2{ corner, corner }, 10.f, size, 0.f, 131);
	const Interval r3 = SpotNoise::spot_noise_3d_range(Interval3{ corner, corner, corner }, 10.f, size, 0.f, 131);
	ZN_TEST_ASSERT(r2.min == 0.f && r2.max == 0.f);
	ZN_TEST_ASSERT(r3.min == 0.f && r3.max == 0.f);
}

void test_vector2i_get_area() {
	ZN_TEST_ASSERT(Vector2iUtil::get_area(Vector2i(3, 5)) == 15);
	ZN_TEST_ASSERT(Vector2iUtil::get_area(Vector2i(0, 5)) == 0);
	// Areas that don't fit in 32 bits
	ZN_TEST_ASSERT(Vector2iUtil::get_area(Vector2i(65536, 65536)) == 4294967296);
	const int64_t int_max = std::numeric_limits<int32_t>::max();
	ZN_TEST_ASSERT(Vector2iUtil::get_area(Vector2i(int_max, int_max)) == int_max * int_max);
}

void test_arithmetic_lshift() {
	for (int x = -20; x <= 20; ++x) {
		for (unsigned int shift = 0; shift < 26; ++shift) {
			ZN_TEST_ASSERT(math::arithmetic_lshift(x, shift) == x * (1 << shift));
		}
	}
	ZN_TEST_ASSERT(math::arithmetic_lshift(-1, 31) == std::numeric_limits<int32_t>::min());
	ZN_TEST_ASSERT((Vector3i(3, -3, 0) << 4) == Vector3i(48, -48, 0));
}

void test_color8_from_color() {
	for (int i = 0; i < 256; ++i) {
		const float f = i / 255.f;
		const Color8 c(Color(f, 0.f, 1.f, f));
		// Same as a cast when the component is in 0..1
		const uint8_t expected = static_cast<uint8_t>(f * 255);
		ZN_TEST_ASSERT(c == Color8(expected, 0, 255, expected));
	}

	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float infinity = std::numeric_limits<float>::infinity();
	ZN_TEST_ASSERT(Color8(Color(-0.5f, 1.5f, nan, 0.5f)) == Color8(0, 255, 0, 127));
	ZN_TEST_ASSERT(Color8(Color(-infinity, infinity, -1e30f, 1e30f)) == Color8(0, 255, 0, 255));
}

} // namespace zylann::tests
