#include "test_blocky_meshing_bench.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_light.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/mesh.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/print_string.h"
#include "../../util/memory/memory.h"
#include "../../util/profiling_clock.h"
#include <algorithm>
#include <cmath>

namespace zylann::voxel::tests {

namespace {

constexpr int INNER_SIZE = 16;
constexpr int PADDED_SIZE = INNER_SIZE + 2 * VoxelMesherBlocky::PADDING;
// The benchmarked area is made of this many blocks along X and Z
constexpr int AREA_SIZE_IN_BLOCKS = 4;
constexpr int AREA_SIZE = AREA_SIZE_IN_BLOCKS * INNER_SIZE;

constexpr unsigned int MIN_SAMPLES = 5;
constexpr unsigned int MAX_SAMPLES = 101;
constexpr uint64_t MAX_CASE_TIME_US = 200'000;

enum BenchModelID { //
	AIR = 0,
	CUBE_1,
	CUBE_2,
	CUBE_3,
	GROUPED_CUBE
};

typedef StdVector<std::shared_ptr<VoxelBuffer>> Blocks;

Ref<VoxelBlockyModelCube> make_cube(const Vector2i tile) {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(16, 16));
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		cube->set_tile(static_cast<VoxelBlockyModel::Side>(side), tile);
	}
	return cube;
}

Ref<VoxelBlockyLibrary> make_library() {
	Ref<VoxelBlockyModelCube> grouped_cube = make_cube(Vector2i(0, 1));
	PackedVector2Array uv_offsets;
	for (unsigned int i = 1; i < 5; ++i) {
		uv_offsets.push_back(Vector2(i / 16.f, 0.f));
	}
	// Set by name, so this file also compiles with versions that don't have these properties yet, to compare them.
	// There they are ignored.
	grouped_cube->set("connect_group", 1);
	grouped_cube->set("connect_uv_offsets", uv_offsets);

	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->add_model(air);
	library->add_model(make_cube(Vector2i(0, 0)));
	library->add_model(make_cube(Vector2i(1, 0)));
	library->add_model(make_cube(Vector2i(2, 0)));
	library->add_model(grouped_cube);
	library->bake();
	return library;
}

// Rolling hills made of three layers, with a few holes
uint32_t get_terrain_voxel(const Vector3i pos, const uint32_t cube_id) {
	const float height = 8.f + 3.f * std::sin(pos.x * 0.21f) + 3.f * std::sin(pos.z * 0.17f + pos.x * 0.05f);
	const float depth = height - pos.y;
	if (depth < 0.f) {
		return AIR;
	}
	if (std::sin(pos.x * 0.41f) + std::sin(pos.y * 0.37f) + std::sin(pos.z * 0.33f) > 2.2f) {
		return AIR;
	}
	return depth < 1.f ? CUBE_1 : (depth < 4.f ? CUBE_2 : CUBE_3);
}

// Flat ground with one large area of the given cube, surrounded by another cube
uint32_t get_flat_voxel(const Vector3i pos, const uint32_t cube_id) {
	if (pos.y >= INNER_SIZE / 2) {
		return AIR;
	}
	const bool in_area = pos.x > 0 && pos.z > 0 && pos.x < AREA_SIZE - 1 && pos.z < AREA_SIZE - 1;
	return in_area ? cube_id : static_cast<uint32_t>(CUBE_1);
}

// Separate clusters of 2x2x2 cubes. Each visible side has neighbors of the cluster on two of its edges only, so its
// quarters all have different tiles if the cube is grouped.
uint32_t get_clusters_voxel(const Vector3i pos, const uint32_t cube_id) {
	// Positions start at -1 in the padding
	const bool solid = (pos.x + 3) % 3 != 2 && (pos.y + 3) % 3 != 2 && (pos.z + 3) % 3 != 2;
	return solid ? cube_id : static_cast<uint32_t>(AIR);
}

typedef uint32_t (*GetVoxelFunc)(const Vector3i pos, const uint32_t cube_id);

Blocks make_blocks(const GetVoxelFunc get_voxel, const uint32_t cube_id, const VoxelBuffer::Depth light_depth) {
	Blocks blocks;
	for (int bz = 0; bz < AREA_SIZE_IN_BLOCKS; ++bz) {
		for (int bx = 0; bx < AREA_SIZE_IN_BLOCKS; ++bx) {
			std::shared_ptr<VoxelBuffer> vb = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			vb->set_channel_depth(light::CHANNEL, light_depth);
			vb->create(Vector3iUtil::create(PADDED_SIZE));
			const Vector3i origin =
					Vector3i(bx * INNER_SIZE, 0, bz * INNER_SIZE) - Vector3iUtil::create(VoxelMesherBlocky::PADDING);
			Vector3i pos;
			for (pos.z = 0; pos.z < PADDED_SIZE; ++pos.z) {
				for (pos.x = 0; pos.x < PADDED_SIZE; ++pos.x) {
					for (pos.y = 0; pos.y < PADDED_SIZE; ++pos.y) {
						vb->set_voxel(get_voxel(origin + pos, cube_id), pos, VoxelBuffer::CHANNEL_TYPE);
						const uint8_t sky = pos.y % 16;
						const uint8_t block = (pos.x + pos.z) % 16;
						const uint32_t light = light_depth == light::COLORED_DEPTH
								? light::pack_colored(sky, light::pack_rgb(block, 15 - block, block / 2))
								: light::pack(sky, block);
						vb->set_voxel(light, pos, light::CHANNEL);
					}
				}
			}
			blocks.push_back(vb);
		}
	}
	return blocks;
}

unsigned int mesh_blocks(VoxelMesherBlocky &mesher, const Blocks &blocks, StdVector<VoxelMesher::Output> &outputs) {
	outputs.clear();
	outputs.resize(blocks.size());
	ProfilingClock clock;
	for (unsigned int i = 0; i < blocks.size(); ++i) {
		const VoxelMesher::Input input{ *blocks[i], nullptr, Vector3i(), 0, false };
		mesher.build(outputs[i], input);
	}
	return clock.get_elapsed_microseconds();
}

unsigned int get_vertex_count(const StdVector<VoxelMesher::Output> &outputs) {
	unsigned int count = 0;
	for (const VoxelMesher::Output &output : outputs) {
		for (const VoxelMesher::Output::Surface &surface : output.surfaces) {
			if (surface.arrays.size() > 0) {
				const PackedVector3Array positions = surface.arrays[Mesh::ARRAY_VERTEX];
				count += positions.size();
			}
		}
	}
	return count;
}

void run_case(const char *name, const char *light_name, VoxelMesherBlocky &mesher, const Blocks &blocks) {
	StdVector<VoxelMesher::Output> outputs;
	// Warm up caches
	mesh_blocks(mesher, blocks, outputs);
	const unsigned int vertex_count = get_vertex_count(outputs);

	StdVector<unsigned int> samples;
	uint64_t total_us = 0;
	while (samples.size() < MIN_SAMPLES || (samples.size() < MAX_SAMPLES && total_us < MAX_CASE_TIME_US)) {
		const unsigned int us = mesh_blocks(mesher, blocks, outputs);
		samples.push_back(us);
		total_us += us;
	}
	std::sort(samples.begin(), samples.end());
	const float median_us = static_cast<float>(samples[samples.size() / 2]) / blocks.size();

	print_line(String("Blocky meshing bench: {0}, occlusion {1}, light {2}: {3} us/block, {4} vertices")
					   .format(
							   varray(name,
									  mesher.get_occlusion_enabled() ? "on" : "off",
									  light_name,
									  String::num(median_us, 2),
									  vertex_count)
					   ));
}

struct BenchCase {
	const char *name;
	Blocks blocks;
	Blocks colored_blocks;
};

BenchCase make_case(const char *name, const GetVoxelFunc get_voxel, const uint32_t cube_id) {
	return { name,
			 make_blocks(get_voxel, cube_id, light::UNCOLORED_DEPTH),
			 make_blocks(get_voxel, cube_id, light::COLORED_DEPTH) };
}

void run_cases(const StdVector<BenchCase> &cases) {
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(make_library());

	for (const bool occlusion : { false, true }) {
		mesher->set_occlusion_enabled(occlusion);
		for (const BenchCase &bench_case : cases) {
			mesher->set_light_enabled(false);
			run_case(bench_case.name, "off", **mesher, bench_case.blocks);
			mesher->set_light_enabled(true);
			run_case(bench_case.name, "on", **mesher, bench_case.blocks);
			// By name, like the properties of the grouped cube. Versions without it write the strongest color.
			mesher->set("colored_light_enabled", true);
			run_case(bench_case.name, "colored", **mesher, bench_case.colored_blocks);
			mesher->set("colored_light_enabled", false);
		}
	}
}

} // namespace

// These benchmarks assert nothing: they print the median time to mesh a block, and the vertices of all blocks (see
// FORK.md).

// Kept apart from the grouped cubes, so it does exactly the same work in versions without connected textures.
void test_blocky_meshing_bench_ungrouped() {
	StdVector<BenchCase> cases;
	cases.push_back(make_case("terrain", get_terrain_voxel, CUBE_1));
	cases.push_back(make_case("flat area", get_flat_voxel, CUBE_1));
	cases.push_back(make_case("clusters", get_clusters_voxel, CUBE_1));
	run_cases(cases);
}

void test_blocky_meshing_bench_grouped() {
	StdVector<BenchCase> cases;
	cases.push_back(make_case("flat area", get_flat_voxel, CUBE_1));
	cases.push_back(make_case("flat area grouped", get_flat_voxel, GROUPED_CUBE));
	cases.push_back(make_case("clusters", get_clusters_voxel, CUBE_1));
	cases.push_back(make_case("clusters grouped", get_clusters_voxel, GROUPED_CUBE));
	run_cases(cases);
}

} // namespace zylann::voxel::tests
