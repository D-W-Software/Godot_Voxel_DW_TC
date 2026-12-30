#include "test_voxel_a_star_grid_3d.h"
#include "../../terrain/voxel_a_star_grid_3d.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

// Searches in random worlds must read each chunk once, and find the same paths as a search without a cache.
void test_voxel_a_star_grid_3d_reads_chunks_once() {
	static const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_TYPE;
	static const int CHUNK_SIZE = 4;

	// Remembers which chunks the search needed
	class CountingPathFinder : public VoxelAStarGrid3DInternal {
	public:
		StdUnorderedSet<Vector3i> needed_chunks;

	protected:
		bool is_solid(Vector3i pos) override {
			needed_chunks.insert(math::floordiv(pos - get_region().position, CHUNK_SIZE));
			return VoxelAStarGrid3DInternal::is_solid(pos);
		}
	};

	class PathFinderWithoutCache : public AStarGrid3D {
	public:
		std::shared_ptr<VoxelData> data;

	protected:
		bool is_solid(Vector3i pos) override {
			VoxelSingleValue defval;
			defval.i = 0;
			return data->get_voxel(pos, CHANNEL, defval).i != 0;
		}
	};

	// Solid below 0. There are only obstacles where X is negative, so other blocks above the ground are uniform.
	const Box3i region(Vector3i(-10, -8, -14), Vector3i(24, 20, 28));
	const Vector3i from_position(-9, 0, -13);
	const Vector3i to_position(12, 0, 12);

	unsigned int found_path_count = 0;

	for (unsigned int seed = 0; seed < 20; ++seed) {
		RandomPCG rng;
		rng.seed(seed);

		std::shared_ptr<VoxelData> data = make_shared_instance<VoxelData>();
		data->set_bounds(region.padded(32));
		region.downscaled(data->get_block_size()).for_each_cell([&data](const Vector3i block_pos) {
			std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels->create(Vector3iUtil::create(data->get_block_size()));
			ZN_TEST_ASSERT(data->try_set_block(block_pos, VoxelDataBlock(voxels, 0)));
		});
		region.for_each_cell([&data, &rng, from_position, to_position](const Vector3i pos) {
			const bool is_free = pos.x == from_position.x || pos.z == to_position.z;
			const bool is_solid = pos.y < 0 || (pos.x < 0 && pos.y < 3 && !is_free && rng.randf() < 0.3f);
			ZN_TEST_ASSERT(data->try_set_voxel(is_solid ? 1 : 0, pos, CHANNEL));
		});
		if ((seed & 1) != 0) {
			// A wall up to the top of the region, so that these worlds have no path
			for (int z = region.position.z; z < region.position.z + region.size.z; ++z) {
				for (int y = 0; y < region.position.y + region.size.y; ++y) {
					ZN_TEST_ASSERT(data->try_set_voxel(1, Vector3i(-3, y, z), CHANNEL));
				}
			}
		}

		CountingPathFinder path_finder;
		path_finder.data = data;
		path_finder.set_region(region);

		PathFinderWithoutCache expected_path_finder;
		expected_path_finder.data = data;
		expected_path_finder.set_region(region);
		expected_path_finder.start(from_position, to_position);
		while (expected_path_finder.is_running()) {
			expected_path_finder.step();
		}
		Span<const Vector3i> expected_path = expected_path_finder.get_path();

		// The second search must not use what the first one has read
		for (unsigned int search_index = 0; search_index < 2; ++search_index) {
			path_finder.needed_chunks.clear();
			path_finder.start(from_position, to_position);
			path_finder.init_cache();
			while (path_finder.is_running()) {
				path_finder.step();
			}

			ZN_TEST_ASSERT(path_finder.needed_chunks.size() > 0);
			ZN_TEST_ASSERT(path_finder.get_read_chunk_count() == path_finder.needed_chunks.size());

			Span<const Vector3i> path = path_finder.get_path();
			ZN_TEST_ASSERT(path.size() == expected_path.size());
			for (unsigned int i = 0; i < path.size(); ++i) {
				ZN_TEST_ASSERT(path[i] == expected_path[i]);
			}
		}

		if (expected_path.size() > 0) {
			++found_path_count;
		}
	}

	ZN_TEST_ASSERT(found_path_count == 10);
}

} // namespace zylann::voxel::tests
