#include "test_surface_heights.h"
#include "../../generators/simple/voxel_generator_flat.h"
#include "../../generators/simple/voxel_generator_image.h"
#include "../../generators/simple/voxel_generator_noise_2d.h"
#include "../../generators/simple/voxel_generator_waves.h"
#include "../../generators/voxel_generator_script.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../util/godot/classes/curve.h"
#include "../../util/godot/classes/fast_noise_lite.h"
#include "../../util/godot/classes/image.h"
#include "../../util/godot/classes/script.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include <cmath>
#include <limits>

namespace zylann::voxel::tests {

namespace {

const int BLOCK_SIZE = 16;
const unsigned int LOD_COUNT = 6;

enum HeightCheck {
	// Heights are those of the highest solid voxels, except where the ground happens to be within rounding errors of
	// the top of a voxel, which may depend on the platform
	CHECK_EXACT,
	// Heights can be up to one voxel too high
	CHECK_ROUNDING,
	// Heights are only checked not to be too low
	CHECK_NOT_LOWER
};

// Compares surface heights with voxels generated in every level of detail, in a few columns of blocks starting at
// `center` (in blocks of the largest size). The ground must be between `min_y` and `max_y`.
void check_generated_heights(
		VoxelGenerator &generator,
		int min_y,
		int max_y,
		HeightCheck check,
		Vector2i center = Vector2i()
) {
	const Vector2i column_positions[] = { Vector2i(0, 0), Vector2i(-1, -1), Vector2i(3, -2) };

	for (unsigned int lod_index = 0; lod_index < LOD_COUNT; ++lod_index) {
		const int step = 1 << lod_index;
		const int block_size_lod0 = BLOCK_SIZE << lod_index;
		const int min_block_y = math::floordiv(min_y, block_size_lod0) - 1;
		const int max_block_y = math::floordiv(max_y, block_size_lod0) + 1;

		for (const Vector2i column_position : column_positions) {
			const Vector2i origin = center * (BLOCK_SIZE << (LOD_COUNT - 1)) + column_position * block_size_lod0;

			StdVector<int32_t> heights;
			heights.resize(BLOCK_SIZE * BLOCK_SIZE);
			ZN_TEST_ASSERT(
					generator.get_surface_heights(origin, Vector2i(BLOCK_SIZE, BLOCK_SIZE), step, to_span(heights))
			);

			StdVector<int32_t> expected_heights;
			expected_heights.resize(heights.size(), std::numeric_limits<int32_t>::min());

			for (int block_y = min_block_y; block_y <= max_block_y; ++block_y) {
				VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
				voxels.create(Vector3iUtil::create(BLOCK_SIZE));
				const int origin_y = block_y * block_size_lod0;
				generator.generate_block(
						VoxelGenerator::VoxelQueryData{ voxels, Vector3i(origin.x, origin_y, origin.y), lod_index }
				);
				Box3i(Vector3i(), voxels.get_size()).for_each_cell([&](Vector3i pos) {
					if (voxels.get_voxel(pos, VoxelBuffer::CHANNEL_TYPE) != 0) {
						int32_t &expected_height = expected_heights[pos.x + pos.z * BLOCK_SIZE];
						expected_height = math::max(expected_height, int32_t(origin_y + pos.y * step));
					}
				});
			}

			unsigned int higher_count = 0;
			for (unsigned int i = 0; i < heights.size(); ++i) {
				ZN_TEST_ASSERT(expected_heights[i] != std::numeric_limits<int32_t>::min());
				ZN_TEST_ASSERT(heights[i] >= expected_heights[i]);
				ZN_TEST_ASSERT(math::wrap(heights[i], step) == 0);
				if (check != CHECK_NOT_LOWER) {
					ZN_TEST_ASSERT(heights[i] <= expected_heights[i] + step);
				}
				if (heights[i] != expected_heights[i]) {
					++higher_count;
				}
			}
			if (check == CHECK_EXACT) {
				ZN_TEST_ASSERT(higher_count <= heights.size() / 50);
			}
		}
	}
}

bool gives_heights(VoxelGenerator &generator) {
	int32_t height;
	return generator.get_surface_heights(Vector2i(), Vector2i(1, 1), 1, Span<int32_t>(&height, 1));
}

} // namespace

void test_surface_heights_flat() {
	Ref<VoxelGeneratorFlat> generator;
	generator.instantiate();
	generator->set_channel(VoxelBuffer::CHANNEL_TYPE);
	generator->set_voxel_type(3);

	for (const float height : { 0.f, 0.5f, -0.5f, 1.f, -1.f, 17.9f, -17.9f, 64.f, -64.f, 100.f, -100.25f, 511.75f }) {
		generator->set_height(height);
		check_generated_heights(**generator, std::floor(height), std::ceil(height), CHECK_EXACT);
	}

	// Just below the top of a voxel: the generator rounds up in some blocks
	for (const float top : { 0.f, 1.f, -1.f, 16.f, -16.f, 32.f, -512.f }) {
		generator->set_height(std::nextafter(top, -1000.f));
		check_generated_heights(**generator, top, top, CHECK_ROUNDING);
	}

	// Large heights, up to where floats cannot tell voxels apart
	for (const float height : { 1000000.3f, -1000000.3f, 1048575.94f, -1048576.06f }) {
		generator->set_height(height);
		check_generated_heights(**generator, std::floor(height), std::ceil(height), CHECK_ROUNDING);
	}
	for (const float height : { 16777217.f, -16777217.f, 100000003.f, -100000003.f }) {
		generator->set_height(height);
		check_generated_heights(**generator, height, height, CHECK_NOT_LOWER);
	}
}

void test_surface_heights_waves() {
	Ref<VoxelGeneratorWaves> generator;
	generator.instantiate();
	generator->set_channel(VoxelBuffer::CHANNEL_TYPE);
	generator->set_pattern_size(Vector2(23, 41));
	generator->set_height_start(-37.3f);
	generator->set_height_range(75.5f);
	check_generated_heights(**generator, -38, 39, CHECK_EXACT);

	generator->set_offset(Vector2i(-13, 7));
	check_generated_heights(**generator, -38, 39, CHECK_EXACT);

	// Far from the origin
	check_generated_heights(**generator, -38, 39, CHECK_EXACT, Vector2i(3000, -3000));
	check_generated_heights(**generator, -38, 39, CHECK_EXACT, Vector2i(-4000000, 4000000));

	// Ground entirely at negative heights
	generator->set_height_start(-300.f);
	check_generated_heights(**generator, -300, -224, CHECK_EXACT);

	generator->set_height_start(1000000.f);
	check_generated_heights(**generator, 1000000, 1000076, CHECK_ROUNDING);

	// Upside down: the ground goes below the start of the range, where whole blocks are solid
	generator->set_height_start(20.f);
	generator->set_height_range(-60.f);
	check_generated_heights(**generator, -40, 20, CHECK_NOT_LOWER);
}

void test_surface_heights_noise_2d() {
	Ref<FastNoiseLite> noise;
	noise.instantiate();
	noise->set_frequency(0.02f);

	Ref<VoxelGeneratorNoise2D> generator;
	generator.instantiate();
	generator->set_channel(VoxelBuffer::CHANNEL_TYPE);
	generator->set_noise(noise);
	generator->set_offset(Vector2i(5, -21));
	generator->set_height_start(-50.f);
	generator->set_height_range(200.f);
	check_generated_heights(**generator, -50, 150, CHECK_EXACT);

	Ref<Curve> curve;
	curve.instantiate();
	curve->add_point(Vector2(0, 1));
	curve->add_point(Vector2(1, 0));
	generator->set_curve(curve);
	check_generated_heights(**generator, -50, 150, CHECK_EXACT);
}

void test_surface_heights_image() {
	Ref<Image> image = zylann::godot::create_empty_image(37, 29, false, Image::FORMAT_RF);
	for (int y = 0; y < image->get_height(); ++y) {
		for (int x = 0; x < image->get_width(); ++x) {
			image->set_pixel(x, y, Color(math::wrap(x * 31 + y * 17, 101) / 100.f, 0, 0));
		}
	}

	Ref<VoxelGeneratorImage> generator;
	generator.instantiate();
	generator->set_channel(VoxelBuffer::CHANNEL_TYPE);
	generator->set_image(image);
	generator->set_offset(Vector2i(-100, 3));
	generator->set_height_start(-20.f);
	generator->set_height_range(77.7f);
	check_generated_heights(**generator, -20, 58, CHECK_EXACT);

	generator->set_blur_enabled(true);
	check_generated_heights(**generator, -20, 58, CHECK_EXACT);

	// Values out of range: blocks below the start of the range are solid whatever the image says
	generator->set_blur_enabled(false);
	image = image->duplicate();
	image->fill(Color(-2, 0, 0));
	generator->set_image(image);
	check_generated_heights(**generator, -176, -20, CHECK_NOT_LOWER);

	// Above the range, generators cut the ground at the first block above the end of the range, which depends on the
	// size of blocks. Heights don't, they are too high.
	image = image->duplicate();
	image->fill(Color(2, 0, 0));
	generator->set_image(image);
	generator->set_offset(Vector2i());
	generator->set_height_start(0.f);
	generator->set_height_range(20.f);
	check_generated_heights(**generator, 0, 40, CHECK_NOT_LOWER);
	int32_t height = 0;
	ZN_TEST_ASSERT(generator->get_surface_heights(Vector2i(), Vector2i(1, 1), 1, Span<int32_t>(&height, 1)));
	ZN_TEST_ASSERT(height == 39);
	ZN_TEST_ASSERT(generator->generate_single(Vector3i(0, 20, 0), VoxelBuffer::CHANNEL_TYPE).i != 0);
	ZN_TEST_ASSERT(generator->generate_single(Vector3i(0, 21, 0), VoxelBuffer::CHANNEL_TYPE).i == 0);
}

// Generators that don't generate voxel types give no heights
void test_surface_heights_none() {
	Ref<VoxelGeneratorFlat> flat;
	flat.instantiate();
	Ref<VoxelGeneratorWaves> waves;
	waves.instantiate();
	for (const VoxelBuffer::ChannelId channel :
		 { VoxelBuffer::CHANNEL_SDF, VoxelBuffer::CHANNEL_COLOR, VoxelBuffer::CHANNEL_DATA5 }) {
		flat->set_channel(channel);
		ZN_TEST_ASSERT(!gives_heights(**flat));
		waves->set_channel(channel);
		ZN_TEST_ASSERT(!gives_heights(**waves));
	}
	flat->set_channel(VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(gives_heights(**flat));
	waves->set_channel(VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(gives_heights(**waves));

	// Ground made of air
	flat->set_voxel_type(0);
	ZN_TEST_ASSERT(!gives_heights(**flat));

	// Nothing to generate from
	Ref<VoxelGeneratorNoise2D> noise;
	noise.instantiate();
	noise->set_channel(VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(!gives_heights(**noise));
	Ref<VoxelGeneratorImage> image;
	image.instantiate();
	image->set_channel(VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(!gives_heights(**image));
}

// With a built-in generator, a cave under ground that is not loaded is dark, and the ground itself is lit by the sky
void test_surface_heights_light() {
	struct L {
		// Lights one generated block with a cave up to its top, and returns the sky light in it
		static int get_sky_light(Ref<VoxelGenerator> generator, int block_y) {
			VoxelData data;
			data.set_generator(generator);
			ZN_TEST_ASSERT(data.get_block_size() == BLOCK_SIZE);

			std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels->create(Vector3iUtil::create(BLOCK_SIZE));
			const Vector3i origin(0, block_y * BLOCK_SIZE, 0);
			generator->generate_block(VoxelGenerator::VoxelQueryData{ *voxels, origin, 0 });
			voxels->fill_area(0, Vector3i(4, 4, 4), Vector3i(12, BLOCK_SIZE, 12), VoxelBuffer::CHANNEL_TYPE);
			VoxelDataBlock block(voxels, 0);
			ZN_TEST_ASSERT(data.try_set_block(Vector3i(0, block_y, 0), block));

			light::LightTable table;
			table.emission = { 0, 0 };
			table.opacity = { 0, light::MAX_LEVEL };
			StdVector<Vector3i> changed_blocks;
			light::relight_box(data, Box3i(origin, Vector3iUtil::create(BLOCK_SIZE)), table, block_y, changed_blocks);
			return light::get_sky(voxels->get_voxel(Vector3i(8, 6, 8), light::CHANNEL));
		}
	};

	Ref<VoxelGeneratorFlat> flat;
	flat.instantiate();
	flat->set_channel(VoxelBuffer::CHANNEL_TYPE);
	flat->set_height(41.f);
	// The ground is in block 2
	ZN_TEST_ASSERT(L::get_sky_light(flat, -1) == 0);
	ZN_TEST_ASSERT(L::get_sky_light(flat, 1) == 0);
	ZN_TEST_ASSERT(L::get_sky_light(flat, 2) == light::MAX_LEVEL);
	ZN_TEST_ASSERT(L::get_sky_light(flat, 3) == light::MAX_LEVEL);

	Ref<VoxelGeneratorWaves> waves;
	waves.instantiate();
	waves->set_channel(VoxelBuffer::CHANNEL_TYPE);
	waves->set_height_start(20.f);
	waves->set_height_range(10.f);
	ZN_TEST_ASSERT(L::get_sky_light(waves, 0) == 0);
	ZN_TEST_ASSERT(L::get_sky_light(waves, 1) == light::MAX_LEVEL);
}

// A shaft dug down from the ground is dark while the blocks at its top are not loaded, and lit once they are
void test_surface_heights_light_load_above() {
	Ref<VoxelGeneratorFlat> flat;
	flat.instantiate();
	flat->set_channel(VoxelBuffer::CHANNEL_TYPE);
	flat->set_height(41.f);

	VoxelData data;
	data.set_generator(flat);
	light::LightTable table;
	table.emission = { 0, 0 };
	table.opacity = { 0, light::MAX_LEVEL };

	std::shared_ptr<VoxelBuffer> bottom;
	// The ground is in block 2
	for (int block_y = 0; block_y < 3; ++block_y) {
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels->create(Vector3iUtil::create(BLOCK_SIZE));
		const Vector3i origin(0, block_y * BLOCK_SIZE, 0);
		flat->generate_block(VoxelGenerator::VoxelQueryData{ *voxels, origin, 0 });
		voxels->fill_area(0, Vector3i(4, 0, 4), Vector3i(8, BLOCK_SIZE, 8), VoxelBuffer::CHANNEL_TYPE);
		if (block_y == 0) {
			bottom = voxels;
		}
		VoxelDataBlock block(voxels, 0);
		ZN_TEST_ASSERT(data.try_set_block(Vector3i(0, block_y, 0), block));
		StdVector<Vector3i> changed_blocks;
		light::relight_box(data, Box3i(origin, Vector3iUtil::create(BLOCK_SIZE)), table, 0, changed_blocks);
		const int expected_light = block_y < 2 ? 0 : light::MAX_LEVEL;
		ZN_TEST_ASSERT(light::get_sky(bottom->get_voxel(Vector3i(5, 2, 5), light::CHANNEL)) == expected_light);
	}
}

// Only as an extension: the module runs the tests before scripts can be used
#ifdef ZN_GODOT_EXTENSION
void test_surface_heights_script() {
	Ref<Script> script = ClassDBSingleton::get_singleton()->instantiate("GDScript");
	ZN_TEST_ASSERT(script.is_valid());
	// The way scripts were written before heights at lower detail
	script->set_source_code(
			"extends VoxelGeneratorScript\n"
			"func _get_surface_heights(origin: Vector2i, size: Vector2i) -> PackedInt32Array:\n"
			"	var heights := PackedInt32Array()\n"
			"	for dz in size.y:\n"
			"		for dx in size.x:\n"
			"			heights.append(3 * (origin.x + dx) - 5 * (origin.y + dz))\n"
			"	return heights\n"
	);
	ZN_TEST_ASSERT(script->reload() == OK);

	Ref<VoxelGeneratorScript> generator;
	generator.instantiate();
	// Without a script
	ZN_TEST_ASSERT(!gives_heights(**generator));
	generator->set_script(script);

	const Vector2i size(5, 3);
	for (unsigned int lod_index = 0; lod_index < LOD_COUNT; ++lod_index) {
		const int step = 1 << lod_index;
		const Vector2i origin = Vector2i(-2, 1) * step;
		StdVector<int32_t> heights;
		heights.resize(size.x * size.y);
		ZN_TEST_ASSERT(generator->get_surface_heights(origin, size, step, to_span(heights)));
		for (int dz = 0; dz < size.y; ++dz) {
			for (int dx = 0; dx < size.x; ++dx) {
				const int height = 3 * (origin.x + dx * step) - 5 * (origin.y + dz * step);
				ZN_TEST_ASSERT(heights[dx + dz * size.x] == math::floordiv(height, step) * step);
			}
		}
	}
}
#endif

} // namespace zylann::voxel::tests
