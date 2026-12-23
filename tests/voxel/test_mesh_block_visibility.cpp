#include "test_mesh_block_visibility.h"
#include "../../meshers/blocky/blocky_connectivity.h"
#include "../../terrain/fixed_lod/mesh_block_visibility.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/print_string.h"
#include "../../util/godot/core/string.h"
#include "../../util/math/box3i.h"
#include "../../util/profiling_clock.h"
#include "../../util/testing/test_macros.h"
#include <limits>

namespace zylann::voxel::tests {

using namespace blocky;

namespace {

uint16_t pair(ConnectivityFace a, ConnectivityFace b) {
	return 1 << get_connectivity_pair_bit_index(a, b);
}

// Mesh blocks from -2 to 2 on X and Z, -4 to 1 on Y. The camera is in block (0, 0, 0). Everything is open except
// the layer at Y = -1, which is solid ground: below it are closed caves.
struct TestWorld {
	StdUnorderedMap<Vector3i, uint16_t> masks;

	TestWorld() {
		Vector3i pos;
		for (pos.z = -2; pos.z <= 2; ++pos.z) {
			for (pos.x = -2; pos.x <= 2; ++pos.x) {
				for (pos.y = -4; pos.y <= 1; ++pos.y) {
					masks[pos] = pos.y == -1 ? CONNECTIVITY_NONE : CONNECTIVITY_ALL;
				}
			}
		}
	}

	MeshBlockVisibilityGrid grid;

	unsigned int flood(Vector3i seed_min, Vector3i seed_max) {
		grid.reset(Vector3i(-2, -4, -2), Vector3i(5, 6, 5));
		for (const auto &it : masks) {
			grid.set_block(it.first, it.second);
		}
		return grid.flood(seed_min, seed_max);
	}

	bool has(Vector3i pos) const {
		return grid.is_reached(pos);
	}
};

} // namespace

void test_mesh_block_visibility_flood() {
	// Everything open: every block is reached
	{
		TestWorld world;
		for (auto &it : world.masks) {
			it.second = CONNECTIVITY_ALL;
		}
		ZN_TEST_ASSERT(world.flood(Vector3i(), Vector3i()) == 1);
		ZN_TEST_ASSERT(world.grid.get_reached_count() == world.masks.size());
	}
	// Closed caves below solid ground: the ground is reached (its top can be seen), the caves are not
	{
		TestWorld world;
		ZN_TEST_ASSERT(world.flood(Vector3i(), Vector3i()) == 1);
		ZN_TEST_ASSERT(world.has(Vector3i(0, -1, 0)));
		ZN_TEST_ASSERT(world.has(Vector3i(2, -1, -2)));
		ZN_TEST_ASSERT(world.has(Vector3i(2, 1, 2)));
		ZN_TEST_ASSERT(!world.has(Vector3i(0, -2, 0)));
		ZN_TEST_ASSERT(!world.has(Vector3i(-2, -4, 2)));
		ZN_TEST_ASSERT(world.grid.get_reached_count() == 5 * 5 * 3);
		ZN_TEST_ASSERT(world.grid.get_entry_faces(Vector3i(0, 0, 0)) == 0b111111);
	}
	// A cave opening: a shaft through the ground at (1, -1, 0) shows the cave below it, moving away from the camera
	{
		TestWorld world;
		world.masks[Vector3i(1, -1, 0)] = pair(CONNECTIVITY_FACE_POSITIVE_Y, CONNECTIVITY_FACE_NEGATIVE_Y);
		world.flood(Vector3i(), Vector3i());
		ZN_TEST_ASSERT(world.has(Vector3i(1, -2, 0)));
		ZN_TEST_ASSERT(world.has(Vector3i(1, -4, 0)));
		ZN_TEST_ASSERT(world.has(Vector3i(2, -2, 0)));
		ZN_TEST_ASSERT(world.has(Vector3i(1, -3, 2)));
		ZN_TEST_ASSERT(world.has(Vector3i(2, -4, -2)));
		// Going back towards the camera on X is not allowed
		ZN_TEST_ASSERT(!world.has(Vector3i(0, -2, 0)));
		ZN_TEST_ASSERT(!world.has(Vector3i(-1, -2, 0)));
		// It was entered from above
		ZN_TEST_ASSERT(world.grid.get_entry_faces(Vector3i(1, -2, 0)) == (1 << CONNECTIVITY_FACE_POSITIVE_Y));
	}
	// The same opening, with the camera between blocks 0 and 1 on X: both are seeds, so below the opening the search
	// may go towards -X too, and reaches the whole cave
	{
		TestWorld world;
		world.masks[Vector3i(1, -1, 0)] = pair(CONNECTIVITY_FACE_POSITIVE_Y, CONNECTIVITY_FACE_NEGATIVE_Y);
		ZN_TEST_ASSERT(world.flood(Vector3i(0, 0, 0), Vector3i(1, 0, 0)) == 2);
		ZN_TEST_ASSERT(world.has(Vector3i(0, -2, 0)));
		ZN_TEST_ASSERT(world.has(Vector3i(-2, -4, -2)));
		ZN_TEST_ASSERT(world.grid.get_reached_count() == 5 * 5 * 6);
	}
	// A bent passage in the ground (top to +X) does not lead down
	{
		TestWorld world;
		world.masks[Vector3i(1, -1, 0)] = pair(CONNECTIVITY_FACE_POSITIVE_Y, CONNECTIVITY_FACE_POSITIVE_X);
		world.masks[Vector3i(2, -1, 0)] = pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_NEGATIVE_Y);
		world.flood(Vector3i(), Vector3i());
		ZN_TEST_ASSERT(!world.has(Vector3i(1, -2, 0)));
		// But following it does
		ZN_TEST_ASSERT(world.has(Vector3i(2, -2, 0)));
	}
	// A block entered through two faces: entered first from above (no way on from there), then from -X (which
	// leads down). Both entries count.
	{
		TestWorld world;
		world.masks[Vector3i(1, -1, 0)] = pair(CONNECTIVITY_FACE_NEGATIVE_X, CONNECTIVITY_FACE_NEGATIVE_Y);
		world.masks[Vector3i(0, -1, 0)] = pair(CONNECTIVITY_FACE_POSITIVE_Y, CONNECTIVITY_FACE_POSITIVE_X);
		world.flood(Vector3i(), Vector3i());
		ZN_TEST_ASSERT(
				world.grid.get_entry_faces(Vector3i(1, -1, 0)) ==
				((1 << CONNECTIVITY_FACE_POSITIVE_Y) | (1 << CONNECTIVITY_FACE_NEGATIVE_X))
		);
		ZN_TEST_ASSERT(world.has(Vector3i(1, -2, 0)));
		ZN_TEST_ASSERT(!world.has(Vector3i(0, -2, 0)));
	}
	// No block around the camera: nothing to start from
	{
		TestWorld world;
		ZN_TEST_ASSERT(world.flood(Vector3i(10, 0, 0), Vector3i(11, 1, 0)) == 0);
		ZN_TEST_ASSERT(world.grid.get_reached_count() == 0);
	}
}

void test_mesh_block_visibility_missing_blocks() {
	// Blocks across a gap: the flood goes through cells without a block, without counting them
	{
		MeshBlockVisibilityGrid grid;
		grid.reset(Vector3i(0, 0, 0), Vector3i(6, 1, 1));
		grid.set_block(Vector3i(0, 0, 0), CONNECTIVITY_ALL);
		grid.set_block(Vector3i(4, 0, 0), CONNECTIVITY_ALL);
		grid.set_block(Vector3i(5, 0, 0), CONNECTIVITY_ALL);
		ZN_TEST_ASSERT(grid.flood(Vector3i(), Vector3i()) == 1);
		grid.update_culling(false);
		ZN_TEST_ASSERT(grid.is_reached(Vector3i(4, 0, 0)));
		ZN_TEST_ASSERT(grid.is_reached(Vector3i(5, 0, 0)));
		ZN_TEST_ASSERT(!grid.is_reached(Vector3i(2, 0, 0)));
		ZN_TEST_ASSERT(!grid.has_block(Vector3i(2, 0, 0)));
		ZN_TEST_ASSERT(grid.get_entry_faces(Vector3i(2, 0, 0)) == 0);
		ZN_TEST_ASSERT(grid.get_reached_count() == 3);
		ZN_TEST_ASSERT(grid.get_culled_count() == 0);

		// An open block in the gap changes nothing behind it
		grid.update_block(Vector3i(3, 0, 0), CONNECTIVITY_ALL);
		ZN_TEST_ASSERT(!grid.is_stale());
		ZN_TEST_ASSERT(grid.get_reached_count() == 4);

		// A closed one hides what is behind it, from the next flood
		grid.update_block(Vector3i(2, 0, 0), CONNECTIVITY_NONE);
		ZN_TEST_ASSERT(grid.is_stale());
		ZN_TEST_ASSERT(grid.get_culled_count() == 0);
		grid.flood(Vector3i(), Vector3i());
		grid.update_culling(false);
		ZN_TEST_ASSERT(grid.get_reached_count() == 2);
		ZN_TEST_ASSERT(grid.get_culled_count() == 3);

		// Removing it shows them right away
		grid.clear_changes();
		grid.remove_block(Vector3i(2, 0, 0));
		ZN_TEST_ASSERT(!grid.is_stale());
		ZN_TEST_ASSERT(grid.get_reached_count() == 4);
		ZN_TEST_ASSERT(grid.get_culled_count() == 0);
		ZN_TEST_ASSERT(grid.get_changes().size() == 3);
	}
	// Behind the notch between two boxes: the blocks only touch along an edge
	{
		MeshBlockVisibilityGrid grid;
		grid.reset(Vector3i(0, 0, 0), Vector3i(2, 2, 1));
		grid.set_block(Vector3i(0, 0, 0), CONNECTIVITY_ALL);
		grid.set_block(Vector3i(1, 1, 0), CONNECTIVITY_ALL);
		grid.flood(Vector3i(), Vector3i());
		ZN_TEST_ASSERT(grid.is_reached(Vector3i(1, 1, 0)));
		ZN_TEST_ASSERT(grid.get_reached_count() == 2);
	}
	// Seed cells without a block are flooded from too
	{
		MeshBlockVisibilityGrid grid;
		grid.reset(Vector3i(0, 0, 0), Vector3i(4, 1, 1));
		grid.set_block(Vector3i(3, 0, 0), CONNECTIVITY_ALL);
		ZN_TEST_ASSERT(grid.flood(Vector3i(), Vector3i()) == 0);
		ZN_TEST_ASSERT(grid.is_reached(Vector3i(3, 0, 0)));
	}
}

void test_mesh_block_visibility_flood_far_seeds() {
	const int int_min = std::numeric_limits<int32_t>::min();
	const int int_max = std::numeric_limits<int32_t>::max();
	const Vector3i origin(-2, -2, -2);
	const int size = 4;
	const unsigned int volume = size * size * size;

	MeshBlockVisibilityGrid grid;
	grid.reset(origin, Vector3iUtil::create(size));
	Box3i(origin, Vector3iUtil::create(size)).for_each_cell([&grid](const Vector3i pos) {
		grid.set_block(pos, CONNECTIVITY_ALL);
	});

	// These must end, and find no seed
	const Vector3i far_min = Vector3iUtil::create(int_min);
	const Vector3i far_max = Vector3iUtil::create(int_max);
	ZN_TEST_ASSERT(grid.flood(far_max, far_max) == 0);
	ZN_TEST_ASSERT(grid.get_reached_count() == 0);
	ZN_TEST_ASSERT(grid.flood(far_min, far_min) == 0);
	ZN_TEST_ASSERT(grid.get_reached_count() == 0);
	ZN_TEST_ASSERT(grid.flood(Vector3i(0, int_max, 0), Vector3i(0, int_max, 0)) == 0);
	ZN_TEST_ASSERT(grid.flood(Vector3i(int_min, 0, 0), Vector3i(int_min, 0, 0)) == 0);

	// Seeds next to the grid are not in it
	ZN_TEST_ASSERT(grid.flood(Vector3i(2, 0, 0), Vector3i(3, 0, 0)) == 0);
	ZN_TEST_ASSERT(grid.flood(Vector3i(-4, 0, 0), Vector3i(-3, 0, 0)) == 0);

	// Seeds that cover more than the grid
	ZN_TEST_ASSERT(grid.flood(far_min, far_max) == volume);
	ZN_TEST_ASSERT(grid.get_reached_count() == volume);

	// Seeds partially in the grid reach the rest of it
	ZN_TEST_ASSERT(grid.flood(Vector3i(1, 0, 0), Vector3i(int_max, 0, 0)) == 1);
	ZN_TEST_ASSERT(grid.get_reached_count() == volume);
}

namespace {
// Floods a view distance of 256 voxels with 16-voxel blocks, all open, with blocks in the layers from `min_y` to
// `max_y` only. Includes filling the grid.
void bench_flood(const int min_y, const int max_y) {
	const int r = 17;
	const Vector3i grid_origin(-r, -r, -r);
	const Vector3i grid_size = Vector3iUtil::create(2 * r + 1);
	MeshBlockVisibilityGrid grid;
	ProfilingClock clock;
	const int iterations = 10;
	for (int i = 0; i < iterations; ++i) {
		grid.reset(grid_origin, grid_size);
		Vector3i pos;
		for (pos.z = -r; pos.z <= r; ++pos.z) {
			for (pos.x = -r; pos.x <= r; ++pos.x) {
				for (pos.y = min_y; pos.y <= max_y; ++pos.y) {
					grid.set_block(pos, CONNECTIVITY_ALL);
				}
			}
		}
		grid.flood(Vector3i(), Vector3i());
	}
	const uint64_t usec = clock.restart();
	const int64_t block_count = static_cast<int64_t>(grid_size.x) * (max_y - min_y + 1) * grid_size.z;
	ZN_TEST_ASSERT(grid.get_reached_count() == block_count);
	print_line(String("Mesh block visibility flood of {0} blocks in {1} cells: {2} us")
					   .format(
							   varray(block_count,
									  Vector3iUtil::get_volume_u64(grid_size),
									  static_cast<int64_t>(usec / iterations))
					   ));
}
} // namespace

void test_mesh_block_visibility_flood_bench() {
	// Every cell has a block
	bench_flood(-17, 17);
	// Mostly empty grid
	bench_flood(0, 0);
}

void test_mesh_block_visibility_incremental() {
	// Random worlds changed block by block: the grid kept up to date with `update_block` / `remove_block` must reach
	// at least what a new flood reaches (exactly that while not stale), and cull exactly the blocks it does not reach.
	uint32_t rng_state = 12345;
	auto rng = [&rng_state]() {
		rng_state = rng_state * 1664525u + 1013904223u;
		return rng_state >> 8;
	};
	auto random_mask = [&rng]() -> uint16_t {
		switch (rng() % 4) {
			case 0:
				return CONNECTIVITY_NONE;
			case 1:
				return CONNECTIVITY_ALL;
			default:
				return rng() & CONNECTIVITY_ALL;
		}
	};

	const Vector3i origin(-4, -3, -4);
	const Vector3i size(8, 6, 8);
	const Vector3i seed_min(0, 0, 0);
	const Vector3i seed_max(1, 0, 0);

	for (int world_index = 0; world_index < 20; ++world_index) {
		StdUnorderedMap<Vector3i, uint16_t> masks;
		// Every other world is mostly empty
		const bool sparse = (world_index & 1) != 0;
		Vector3i pos;
		for (pos.z = origin.z; pos.z < origin.z + size.z; ++pos.z) {
			for (pos.x = origin.x; pos.x < origin.x + size.x; ++pos.x) {
				for (pos.y = origin.y; pos.y < origin.y + size.y; ++pos.y) {
					// Seed blocks always exist, so something is reached
					if ((rng() % 5 != 0) != sparse || (pos.y == 0 && pos.z == 0 && (pos.x == 0 || pos.x == 1))) {
						masks[pos] = random_mask();
					}
				}
			}
		}

		MeshBlockVisibilityGrid grid;
		grid.reset(origin, size);
		for (const auto &it : masks) {
			grid.set_block(it.first, it.second);
		}
		grid.update_culling(grid.flood(seed_min, seed_max) == 0);

		for (int change_index = 0; change_index < 200; ++change_index) {
			const Vector3i bpos = origin + Vector3i(rng() % size.x, rng() % size.y, rng() % size.z);
			auto it = masks.find(bpos);
			const bool is_seed = bpos.y == 0 && bpos.z == 0 && (bpos.x == 0 || bpos.x == 1);
			if (it != masks.end() && !is_seed && rng() % 4 < (sparse ? 3u : 1u)) {
				masks.erase(it);
				grid.remove_block(bpos);
			} else {
				const uint16_t mask = random_mask();
				masks[bpos] = mask;
				grid.update_block(bpos, mask);
			}

			MeshBlockVisibilityGrid fresh;
			fresh.reset(origin, size);
			for (const auto &it2 : masks) {
				fresh.set_block(it2.first, it2.second);
			}
			fresh.flood(seed_min, seed_max);
			if (!grid.is_stale()) {
				ZN_TEST_ASSERT(grid.get_reached_count() == fresh.get_reached_count());
			}

			for (pos.z = origin.z; pos.z < origin.z + size.z; ++pos.z) {
				for (pos.x = origin.x; pos.x < origin.x + size.x; ++pos.x) {
					for (pos.y = origin.y; pos.y < origin.y + size.y; ++pos.y) {
						const bool present = masks.find(pos) != masks.end();
						if (fresh.is_reached(pos)) {
							ZN_TEST_ASSERT(grid.is_reached(pos));
						} else if (!grid.is_stale()) {
							ZN_TEST_ASSERT(!grid.is_reached(pos));
						}
						ZN_TEST_ASSERT(grid.is_culled(pos) == (present && !grid.is_reached(pos)));
					}
				}
			}

			if (grid.is_stale() && rng() % 8 == 0) {
				grid.update_culling(grid.flood(seed_min, seed_max) == 0);
			}
		}
	}

	// Moving the grid keeps blocks and culled states, and reports culled blocks that leave it
	{
		MeshBlockVisibilityGrid grid;
		grid.reset(Vector3i(0, 0, 0), Vector3i(4, 1, 1));
		for (int x = 0; x < 4; ++x) {
			grid.set_block(Vector3i(x, 0, 0), x == 1 ? CONNECTIVITY_NONE : CONNECTIVITY_ALL);
		}
		grid.update_culling(grid.flood(Vector3i(0, 0, 0), Vector3i(0, 0, 0)) == 0);
		ZN_TEST_ASSERT(grid.get_culled_count() == 2);
		ZN_TEST_ASSERT(grid.is_culled(Vector3i(2, 0, 0)) && grid.is_culled(Vector3i(3, 0, 0)));
		grid.clear_changes();
		grid.reframe(Vector3i(3, 0, 0), Vector3i(4, 1, 1));
		ZN_TEST_ASSERT(grid.get_changes().size() == 1 && grid.get_changes()[0] == Vector3i(2, 0, 0));
		ZN_TEST_ASSERT(grid.is_culled(Vector3i(3, 0, 0)));
		ZN_TEST_ASSERT(!grid.is_flooded());

		// Showing everything needs no flood, and stays so when blocks change
		grid.clear_changes();
		grid.update_culling(true);
		ZN_TEST_ASSERT(grid.get_culled_count() == 0);
		ZN_TEST_ASSERT(grid.get_changes().size() == 1 && grid.get_changes()[0] == Vector3i(3, 0, 0));
		grid.update_block(Vector3i(4, 0, 0), CONNECTIVITY_NONE);
		grid.update_block(Vector3i(5, 0, 0), CONNECTIVITY_ALL);
		grid.update_culling(true);
		ZN_TEST_ASSERT(grid.get_culled_count() == 0);
		grid.flood(Vector3i(3, 0, 0), Vector3i(3, 0, 0));
		grid.update_culling(false);
		ZN_TEST_ASSERT(grid.is_culled(Vector3i(5, 0, 0)));
	}
}

} // namespace zylann::voxel::tests
