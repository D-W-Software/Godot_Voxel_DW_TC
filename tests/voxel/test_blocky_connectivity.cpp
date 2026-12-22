#include "test_blocky_connectivity.h"
#include "../../meshers/blocky/blocky_connectivity.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/mesh.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/print_string.h"
#include "../../util/memory/memory.h"
#include "../../util/profiling_clock.h"
#include "../../util/testing/test_macros.h"
#include <cmath>

namespace zylann::voxel::tests {

using namespace blocky;

namespace {

static constexpr int INNER_SIZE = 16;
static constexpr int PADDED_SIZE = INNER_SIZE + 2 * VoxelMesherBlocky::PADDING;
static constexpr int P = VoxelMesherBlocky::PADDING;

static constexpr uint32_t AIR = 0;
static constexpr uint32_t STONE = 1;
static constexpr uint32_t GLASS = 2;

Ref<VoxelMesherBlocky> make_mesher() {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	{
		Ref<VoxelBlockyModelEmpty> air;
		air.instantiate();
		library->add_model(air);
	}
	{
		Ref<VoxelBlockyModelCube> stone;
		stone.instantiate();
		library->add_model(stone);
	}
	{
		Ref<VoxelBlockyModelCube> glass;
		glass.instantiate();
		glass->set_transparency_index(1);
		library->add_model(glass);
	}
	library->bake();

	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

uint16_t mesh_connectivity(VoxelMesherBlocky &mesher, const VoxelBuffer &vb) {
	VoxelMesher::Output output;
	const VoxelMesher::Input input{ vb, nullptr, Vector3i(), 0, false };
	mesher.build(output, input);
	return output.connectivity_mask;
}

uint16_t pair(ConnectivityFace a, ConnectivityFace b) {
	return 1 << get_connectivity_pair_bit_index(a, b);
}

// A padded block filled with `id`, made non-uniform by a different voxel in a padding corner (padding is ignored
// by connectivity).
void create_block(VoxelBuffer &vb, uint32_t id) {
	vb.create(Vector3iUtil::create(PADDED_SIZE));
	vb.fill(id, VoxelBuffer::CHANNEL_TYPE);
	vb.set_voxel(id == AIR ? STONE : AIR, Vector3i(0, 0, 0), VoxelBuffer::CHANNEL_TYPE);
}

// Sets an inner voxel (0 to INNER_SIZE-1 on each axis)
void set_inner(VoxelBuffer &vb, int x, int y, int z, uint32_t id) {
	vb.set_voxel(id, Vector3i(x + P, y + P, z + P), VoxelBuffer::CHANNEL_TYPE);
}

} // namespace

void test_blocky_connectivity_pair_bits() {
	uint16_t seen = 0;
	for (unsigned int a = 0; a < CONNECTIVITY_FACE_COUNT; ++a) {
		for (unsigned int b = 0; b < CONNECTIVITY_FACE_COUNT; ++b) {
			if (a == b) {
				continue;
			}
			const unsigned int i = get_connectivity_pair_bit_index(a, b);
			ZN_TEST_ASSERT(i < CONNECTIVITY_PAIR_COUNT);
			ZN_TEST_ASSERT(i == get_connectivity_pair_bit_index(b, a));
			if (a < b) {
				ZN_TEST_ASSERT((seen & (1 << i)) == 0);
				seen |= (1 << i);
			}
		}
	}
	ZN_TEST_ASSERT(seen == CONNECTIVITY_ALL);
	ZN_TEST_ASSERT(get_connectivity_from_faces(0b111111) == CONNECTIVITY_ALL);
	ZN_TEST_ASSERT(get_connectivity_from_faces(0b000001) == CONNECTIVITY_NONE);
	ZN_TEST_ASSERT(
			get_connectivity_from_faces(0b001001) == pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_Y)
	);
}

void test_blocky_connectivity() {
	Ref<VoxelMesherBlocky> mesher = make_mesher();
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
	// The type channel is 16-bit by default: start with 8-bit, the cases below are repeated in 16-bit at the end
	vb.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::DEPTH_8_BIT);

	// Uniform blocks (the mesher returns early for them)
	vb.create(Vector3iUtil::create(PADDED_SIZE));
	vb.fill(STONE, VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_NONE);
	vb.fill(AIR, VoxelBuffer::CHANNEL_TYPE);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_ALL);

	// Solid block
	create_block(vb, STONE);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_NONE);

	// Empty block
	create_block(vb, AIR);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_ALL);

	// Block of transparent full cubes: they do not block the view
	create_block(vb, GLASS);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_ALL);

	// Tunnel from west to east
	create_block(vb, STONE);
	for (int x = 0; x < INNER_SIZE; ++x) {
		set_inner(vb, x, 8, 5, AIR);
	}
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_X));

	// Same tunnel with one glass voxel in it: still open
	set_inner(vb, 7, 8, 5, GLASS);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_X));

	// Blocked by stone: each half touches only one face
	set_inner(vb, 7, 8, 5, STONE);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_NONE);

	// L-shaped tunnel: from west to the middle, then up to the top
	create_block(vb, STONE);
	for (int x = 0; x <= 8; ++x) {
		set_inner(vb, x, 4, 10, AIR);
	}
	for (int y = 4; y < INNER_SIZE; ++y) {
		set_inner(vb, 8, y, 10, AIR);
	}
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_Y));

	// Two separate tunnels (west-east and north-south, at different heights) do not connect to each other
	create_block(vb, STONE);
	for (int i = 0; i < INNER_SIZE; ++i) {
		set_inner(vb, i, 3, 3, AIR);
		set_inner(vb, 12, 12, i, AIR);
	}
	ZN_TEST_ASSERT(
			mesh_connectivity(**mesher, vb) ==
			(pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_X) |
			 pair(CONNECTIVITY_FACE_NEGATIVE_Z, CONNECTIVITY_FACE_POSITIVE_Z))
	);

	// A cave touching no face, and voxels open only in the padding, connect nothing
	create_block(vb, STONE);
	for (int x = 4; x < 12; ++x) {
		set_inner(vb, x, 6, 6, AIR);
	}
	for (int y = 0; y < PADDED_SIZE; ++y) {
		vb.set_voxel(AIR, Vector3i(0, y, 5), VoxelBuffer::CHANNEL_TYPE);
	}
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_NONE);

	// A diagonal (edge-only) contact does not connect: open voxels connect through their faces
	create_block(vb, STONE);
	for (int x = 0; x < 8; ++x) {
		set_inner(vb, x, 8, 8, AIR);
	}
	for (int x = 8; x < INNER_SIZE; ++x) {
		set_inner(vb, x, 9, 8, AIR);
	}
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == CONNECTIVITY_NONE);
	set_inner(vb, 8, 8, 8, AIR);
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_X));

	// 16-bit type channel (the default)
	vb.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::DEPTH_16_BIT);
	create_block(vb, STONE);
	for (int x = 0; x <= 8; ++x) {
		set_inner(vb, x, 4, 10, AIR);
	}
	for (int y = 4; y < INNER_SIZE; ++y) {
		set_inner(vb, 8, y, 10, AIR);
	}
	ZN_TEST_ASSERT(mesh_connectivity(**mesher, vb) == pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_POSITIVE_Y));
}

// Buffers taller than what the connectivity supports are valid input: they get a mesh and the conservative mask. An
// error printed here makes the test run fail (see `.github/scripts/run_voxel_tests.sh`).
void test_blocky_connectivity_tall_buffer() {
	Ref<VoxelMesherBlocky> mesher = make_mesher();

	// 32 is the tallest supported inner height
	static constexpr int INNER_HEIGHTS[] = { 32, 33, 64 };

	for (const int inner_height : INNER_HEIGHTS) {
		VoxelBuffer vb(VoxelBuffer::ALLOCATOR_DEFAULT);
		vb.create(Vector3i(PADDED_SIZE, inner_height + 2 * P, PADDED_SIZE));
		// Closed floor in the middle: the bottom and top faces do not see each other
		const int floor_y = P + inner_height / 2;
		const Vector3i floor_min(0, floor_y, 0);
		const Vector3i floor_max(PADDED_SIZE, floor_y + 1, PADDED_SIZE);
		vb.fill_area(STONE, floor_min, floor_max, VoxelBuffer::CHANNEL_TYPE);

		const Ref<Mesh> mesh = mesher->build_mesh(vb, TypedArray<Material>(), Dictionary());
		ZN_TEST_ASSERT(mesh.is_valid());
		ZN_TEST_ASSERT(mesh->get_surface_count() == 1);

		const uint16_t mask = mesh_connectivity(**mesher, vb);
		if (inner_height <= 32) {
			ZN_TEST_ASSERT(!are_faces_connected(mask, CONNECTIVITY_FACE_NEGATIVE_Y, CONNECTIVITY_FACE_POSITIVE_Y));
		} else {
			ZN_TEST_ASSERT(mask == CONNECTIVITY_ALL);
		}
	}
}

// Not an assertion: prints how much of the blocky meshing time the connectivity takes, on cave-like blocks.
void test_blocky_connectivity_bench() {
	Ref<VoxelMesherBlocky> mesher = make_mesher();

	static constexpr unsigned int BLOCK_COUNT = 64;
	static constexpr unsigned int PASSES = 10;

	StdVector<std::shared_ptr<VoxelBuffer>> blocks;
	for (unsigned int bi = 0; bi < BLOCK_COUNT; ++bi) {
		std::shared_ptr<VoxelBuffer> vb = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		vb->create(Vector3iUtil::create(PADDED_SIZE));
		const Vector3i origin(bi % 4, (bi / 4) % 4, bi / 16);
		for (int z = 0; z < PADDED_SIZE; ++z) {
			for (int x = 0; x < PADDED_SIZE; ++x) {
				for (int y = 0; y < PADDED_SIZE; ++y) {
					const float gx = origin.x * INNER_SIZE + x;
					const float gy = origin.y * INNER_SIZE + y;
					const float gz = origin.z * INNER_SIZE + z;
					// Rough caves: open where a few waves cross a threshold, solid elsewhere
					const float d = std::sin(gx * 0.31f) + std::sin(gy * 0.23f + gx * 0.1f) +
							std::sin(gz * 0.27f - gy * 0.07f) + 0.5f * std::sin((gx + gz) * 0.53f);
					vb->set_voxel(d > 0.9f ? AIR : STONE, Vector3i(x, y, z), VoxelBuffer::CHANNEL_TYPE);
				}
			}
		}
		blocks.push_back(vb);
	}

	// Warm up caches
	uint32_t checksum = 0;
	for (const std::shared_ptr<VoxelBuffer> &vb : blocks) {
		checksum += mesh_connectivity(**mesher, *vb);
	}

	ProfilingClock clock;
	for (unsigned int pass = 0; pass < PASSES; ++pass) {
		for (const std::shared_ptr<VoxelBuffer> &vb : blocks) {
			checksum += mesh_connectivity(**mesher, *vb);
		}
	}
	const uint64_t meshing_us = clock.restart();

	{
		Ref<VoxelBlockyLibraryBase> library = mesher->get_library();
		const BakedLibrary &baked = library->get_baked_data();
		for (unsigned int pass = 0; pass < PASSES; ++pass) {
			for (const std::shared_ptr<VoxelBuffer> &vb : blocks) {
				Span<const uint8_t> raw;
				vb->get_channel_as_bytes_read_only(VoxelBuffer::CHANNEL_TYPE, raw);
				checksum += compute_connectivity(
						raw,
						vb->get_channel_depth(VoxelBuffer::CHANNEL_TYPE),
						vb->get_size(),
						VoxelMesherBlocky::PADDING,
						baked
				);
			}
		}
	}
	const uint64_t connectivity_us = clock.restart();

	const unsigned int count = BLOCK_COUNT * PASSES;
	const float without_us = static_cast<float>(meshing_us - connectivity_us);
	print_line(String("Blocky connectivity bench: {0} blocks of {1}^3, meshing with connectivity {2} us/block, "
					  "connectivity alone {3} us/block, +{4}% over meshing without it (checksum {5})")
					   .format(
							   varray(count,
									  INNER_SIZE,
									  static_cast<float>(meshing_us) / count,
									  static_cast<float>(connectivity_us) / count,
									  without_us > 0.f ? 100.f * connectivity_us / without_us : 0.f,
									  checksum)
					   ));
}

} // namespace zylann::voxel::tests
