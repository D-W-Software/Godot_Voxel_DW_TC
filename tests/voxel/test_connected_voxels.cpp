#include "test_connected_voxels.h"
#include "../../constants/voxel_constants.h"
#include "../../generators/voxel_generator.h"
#include "../../storage/connected_voxels.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>
#include <thread>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr unsigned int CHANNEL = VoxelBuffer::CHANNEL_TYPE;

using Status = ConnectedVoxels::Status;

int rand_range(RandomPCG &rng, const int min_value, const int max_value) {
	return min_value + static_cast<int>(rng.rand(max_value - min_value + 1));
}

Vector3i rand_position(RandomPCG &rng, const Box3i &box) {
	const int x = rand_range(rng, 0, box.size.x - 1);
	const int y = rand_range(rng, 0, box.size.y - 1);
	const int z = rand_range(rng, 0, box.size.z - 1);
	return box.position + Vector3i(x, y, z);
}

std::shared_ptr<VoxelBuffer> make_block_voxels(const VoxelBuffer::Depth depth, const uint64_t value) {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(BLOCK_SIZE));
	voxels->set_channel_depth(CHANNEL, depth);
	voxels->fill(value, CHANNEL);
	return voxels;
}

void add_block(VoxelData &data, const Vector3i bpos, std::shared_ptr<VoxelBuffer> voxels) {
	ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
}

void add_blocks(VoxelData &data, const Box3i &blocks_box, const uint64_t value) {
	blocks_box.for_each_cell([&data, value](const Vector3i bpos) { //
		add_block(data, bpos, make_block_voxels(VoxelBuffer::DEPTH_16_BIT, value));
	});
}

void set_voxel(VoxelData &data, const Vector3i position, const uint64_t value) {
	ZN_TEST_ASSERT(data.try_set_voxel(value, position, CHANNEL));
}

void set_box(VoxelData &data, const Box3i &box, const uint64_t value) {
	box.for_each_cell([&data, value](const Vector3i position) { //
		set_voxel(data, position, value);
	});
}

uint32_t get_voxel(VoxelData &data, const Vector3i position) {
	VoxelSingleValue defval;
	defval.i = 0;
	return static_cast<uint32_t>(data.get_voxel(position, CHANNEL, defval).i);
}

bool is_voxel_loaded(VoxelData &data, const Vector3i position) {
	const Vector3i bpos = data.voxel_to_block(position);
	SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i::from_position(bpos));
	return data.try_get_block_voxels(bpos) != nullptr;
}

StdVector<uint32_t> get_all_voxels(VoxelData &data) {
	StdVector<uint32_t> ids;
	data.get_bounds().for_each_cell([&data, &ids](const Vector3i position) { //
		ids.push_back(is_voxel_loaded(data, position) ? get_voxel(data, position) : 0xffffffff);
	});
	return ids;
}

void set_rule(
		VoxelConnectionTable &table,
		const uint32_t id,
		const uint8_t sides = VoxelConnectionTable::ALL_SIDES,
		const uint8_t group = 0
) {
	if (id >= table.voxels.size()) {
		table.voxels.resize(id + 1);
	}
	table.voxels[id].belongs = true;
	table.voxels[id].sides = sides;
	table.voxels[id].group = group;
}

ConnectedVoxels find(
		VoxelData &data,
		const Vector3i start,
		const VoxelConnectionTable &table,
		const ConnectedVoxelsLimits &limits = ConnectedVoxelsLimits(),
		ConnectedVoxelsFilter *filter = nullptr
) {
	ConnectedVoxels result;
	// Something that must not be there afterwards
	result.status = ConnectedVoxels::STATUS_CALLBACK_FAILED;
	result.positions.push_back(Vector3i(1, 2, 3));
	find_connected_voxels(data, CHANNEL, start, table, limits, filter, result);
	ZN_TEST_ASSERT(result.channel == CHANNEL);
	ZN_TEST_ASSERT(result.positions.size() == result.distances.size());
	ZN_TEST_ASSERT(result.positions.size() == result.ids.size());
	return result;
}

// Refuses some connections, in a way that only depends on the voxels. It matters which one is found first.
class RandomFilter : public ConnectedVoxelsFilter {
public:
	RandomFilter(const unsigned int p_seed) : seed(p_seed) {}

	static bool is_connected(
			const Vector3i from_position,
			const uint32_t from_id,
			const Vector3i to_position,
			const uint32_t to_id,
			const unsigned int seed
	) {
		const size_t h = std::hash<Vector3i>()(from_position) * 31 + std::hash<Vector3i>()(to_position);
		return (h + from_id * 7 + to_id * 13 + seed) % 8 != 0;
	}

	Answer can_connect(
			const Vector3i from_position,
			const uint32_t from_id,
			const Vector3i to_position,
			const uint32_t to_id
	) override {
		const Vector3i low = math::min(from_position, to_position);
		const Vector3i difference = math::max(from_position, to_position) - low;
		ZN_TEST_ASSERT(difference.x + difference.y + difference.z == 1);
		// Each pair only comes up once
		const int axis = difference.x != 0 ? 0 : (difference.y != 0 ? 1 : 2);
		uint8_t &asked_axes = pairs[low];
		ZN_TEST_ASSERT((asked_axes & (1 << axis)) == 0);
		asked_axes |= 1 << axis;
		return is_connected(from_position, from_id, to_position, to_id, seed) ? ANSWER_CONNECT : ANSWER_REFUSE;
	}

	const unsigned int seed;
	StdUnorderedMap<Vector3i, uint8_t> pairs;
};

// Everything that hangs together, without limits
struct SimpleResult {
	StdUnorderedMap<Vector3i, int32_t> distances;
	// Distance of the nearest voxel that connects towards one that is not loaded, or -1
	int32_t not_loaded_distance = -1;
};

// The simplest search, to compare with. It goes through the whole world once per step of distance.
SimpleResult find_simple(
		VoxelData &data,
		const Vector3i start,
		const VoxelConnectionTable &table,
		const unsigned int *filter_seed
) {
	static const Vector3i directions[6] = { Vector3i(-1, 0, 0), Vector3i(1, 0, 0),	Vector3i(0, -1, 0),
											Vector3i(0, 1, 0),	Vector3i(0, 0, -1), Vector3i(0, 0, 1) };
	static const int opposite_sides[6] = { 1, 0, 3, 2, 5, 4 };

	SimpleResult result;
	const Box3i bounds = data.get_bounds();
	StdVector<Vector3i> current;
	current.push_back(start);
	result.distances[start] = 0;
	for (int32_t distance = 0; current.size() > 0; ++distance) {
		StdVector<Vector3i> next;
		for (const Vector3i position : current) {
			const uint32_t id = get_voxel(data, position);
			const VoxelConnectionTable::Voxel voxel = table.voxels[id];
			for (int side = 0; side < 6; ++side) {
				const Vector3i neighbor_position = position + directions[side];
				if ((voxel.sides & (1 << side)) == 0 || !bounds.contains(neighbor_position)) {
					continue;
				}
				if (!is_voxel_loaded(data, neighbor_position)) {
					if (result.not_loaded_distance == -1) {
						result.not_loaded_distance = distance;
					}
					continue;
				}
				const uint32_t neighbor_id = get_voxel(data, neighbor_position);
				if (neighbor_id >= table.voxels.size() || !table.voxels[neighbor_id].belongs) {
					continue;
				}
				const VoxelConnectionTable::Voxel neighbor = table.voxels[neighbor_id];
				if ((neighbor.sides & (1 << opposite_sides[side])) == 0 ||
					(table.connected_groups[voxel.group] & (uint32_t(1) << neighbor.group)) == 0 ||
					result.distances.find(neighbor_position) != result.distances.end()) {
					continue;
				}
				if (filter_seed != nullptr &&
					!RandomFilter::is_connected(position, id, neighbor_position, neighbor_id, *filter_seed)) {
					continue;
				}
				result.distances[neighbor_position] = distance + 1;
				next.push_back(neighbor_position);
			}
		}
		current = next;
	}
	return result;
}

// Compares with the simple search
void check_result(
		VoxelData &data,
		const ConnectedVoxels &result,
		const SimpleResult &simple,
		const ConnectedVoxelsLimits &limits,
		const Vector3i start
) {
	// What is there within the limit of distance
	size_t expected_count = 0;
	Vector3i min_position = start;
	Vector3i max_position = start;
	for (const auto &it : simple.distances) {
		if (limits.max_distance < 0 || it.second <= limits.max_distance) {
			++expected_count;
			min_position = math::min(min_position, it.first);
			max_position = math::max(max_position, it.first);
		}
	}
	const Box3i expected_box = Box3i::from_min_max(min_position, max_position + Vector3i(1, 1, 1));
	const bool touches_not_loaded = simple.not_loaded_distance != -1 &&
			(limits.max_distance < 0 || simple.not_loaded_distance < limits.max_distance);
	const bool is_too_many =
			limits.max_voxel_count >= 0 && expected_count > static_cast<size_t>(limits.max_voxel_count);
	const bool is_too_large = (limits.max_size.x >= 0 && expected_box.size.x > limits.max_size.x) ||
			(limits.max_size.y >= 0 && expected_box.size.y > limits.max_size.y) ||
			(limits.max_size.z >= 0 && expected_box.size.z > limits.max_size.z);

	switch (result.status) {
		case ConnectedVoxels::STATUS_FINISHED:
			ZN_TEST_ASSERT(!touches_not_loaded && !is_too_many && !is_too_large);
			ZN_TEST_ASSERT(result.positions.size() == expected_count);
			ZN_TEST_ASSERT(result.box == expected_box);
			break;
		case ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT:
			ZN_TEST_ASSERT(is_too_many);
			ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(limits.max_voxel_count));
			break;
		case ConnectedVoxels::STATUS_LIMIT_SIZE:
			ZN_TEST_ASSERT(is_too_large);
			break;
		case ConnectedVoxels::STATUS_NOT_LOADED:
			ZN_TEST_ASSERT(touches_not_loaded);
			ZN_TEST_ASSERT(result.distances.back() <= simple.not_loaded_distance + 1);
			break;
		default:
			ZN_TEST_ASSERT_MSG(false, "Unexpected status");
			break;
	}

	// Also if the search was stopped
	ZN_TEST_ASSERT(result.positions.size() > 0 && result.positions[0] == start);
	StdUnorderedMap<Vector3i, bool> found;
	min_position = start;
	max_position = start;
	for (size_t i = 0; i < result.positions.size(); ++i) {
		const Vector3i position = result.positions[i];
		ZN_TEST_ASSERT(found.insert({ position, true }).second);
		const auto it = simple.distances.find(position);
		ZN_TEST_ASSERT(it != simple.distances.end() && it->second == result.distances[i]);
		ZN_TEST_ASSERT(i == 0 || result.distances[i] >= result.distances[i - 1]);
		ZN_TEST_ASSERT(result.ids[i] == get_voxel(data, position));
		min_position = math::min(min_position, position);
		max_position = math::max(max_position, position);
	}
	ZN_TEST_ASSERT(result.box == Box3i::from_min_max(min_position, max_position + Vector3i(1, 1, 1)));
	ZN_TEST_ASSERT(limits.max_size.x < 0 || result.box.size.x <= limits.max_size.x);
	ZN_TEST_ASSERT(limits.max_size.y < 0 || result.box.size.y <= limits.max_size.y);
	ZN_TEST_ASSERT(limits.max_size.z < 0 || result.box.size.z <= limits.max_size.z);
	// Nothing that is nearer than the last one is missing
	size_t nearer_count = 0;
	for (const auto &it : simple.distances) {
		if (it.second < result.distances.back()) {
			++nearer_count;
			ZN_TEST_ASSERT(found.find(it.first) != found.end());
		}
	}
	ZN_TEST_ASSERT(nearer_count <= result.positions.size());
}

// IDs that only differ in their higher byte, and the highest one
const uint32_t g_test_ids[] = { 1, 2, 3, 257, 258, 300, 65535 };

VoxelConnectionTable make_random_table(RandomPCG &rng) {
	VoxelConnectionTable table;
	for (const uint32_t id : g_test_ids) {
		if (rng.rand(6) == 0) {
			continue;
		}
		uint8_t sides = VoxelConnectionTable::ALL_SIDES;
		for (unsigned int side = 0; side < 6; ++side) {
			if (rng.rand(8) == 0) {
				sides &= ~(1 << side);
			}
		}
		const unsigned int group = rng.rand(3);
		set_rule(table, id, sides, group == 2 ? 31 : group);
	}
	for (const unsigned int a : { 0, 1, 31 }) {
		for (const unsigned int b : { 0, 1, 31 }) {
			if (a <= b && rng.rand(2) == 0) {
				table.connected_groups[a] ^= uint32_t(1) << b;
				if (a != b) {
					table.connected_groups[b] ^= uint32_t(1) << a;
				}
			}
		}
	}
	return table;
}

} // namespace

void test_connected_voxels_random_worlds() {
	RandomPCG rng;
	rng.seed(350);

	FixedArray<unsigned int, 6> status_counts;
	fill(status_counts, 0u);
	unsigned int large_count = 0;
	unsigned int filtered_count = 0;

	for (unsigned int world_index = 0; world_index < 40; ++world_index) {
		VoxelData data;
		// Around the origin, so there are negative positions. Not aligned with blocks in half of the worlds.
		Box3i bounds(Vector3i(-16, -32, -16), Vector3i(32, 48, 32));
		if (world_index % 2 == 1) {
			bounds = Box3i(Vector3i(-15, -29, -11), Vector3i(29, 41, 25));
		}
		data.set_bounds(bounds);
		const int missing_percentage = world_index % 3 == 0 ? 15 : 0;
		const int air_percentage = rand_range(rng, 5, 60);

		bounds.downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
			if (rand_range(rng, 0, 99) < missing_percentage) {
				if (rng.rand(2) == 0) {
					ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(0)));
				}
				return;
			}
			const bool has_bytes = rng.rand(3) == 0;
			const auto rand_id = [&]() -> uint32_t {
				if (rand_range(rng, 0, 99) < air_percentage) {
					return 0;
				}
				return g_test_ids[rng.rand(has_bytes ? 3 : 7)];
			};
			std::shared_ptr<VoxelBuffer> voxels =
					make_block_voxels(has_bytes ? VoxelBuffer::DEPTH_8_BIT : VoxelBuffer::DEPTH_16_BIT, rand_id());
			if (rng.rand(5) != 0) {
				Box3i(Vector3i(), voxels->get_size()).for_each_cell([&](const Vector3i rpos) { //
					voxels->set_voxel(rand_id(), rpos, CHANNEL);
				});
			}
			add_block(data, bpos, voxels);
		});
		const StdVector<uint32_t> voxels_before = get_all_voxels(data);

		for (unsigned int search_index = 0; search_index < 12; ++search_index) {
			const VoxelConnectionTable table = make_random_table(rng);
			const Vector3i start = rand_position(rng, bounds.padded(1));

			ConnectedVoxelsLimits limits;
			if (rng.rand(3) == 0) {
				limits.max_voxel_count = rand_range(rng, 1, rng.rand(2) == 0 ? 20 : 4000);
			}
			if (rng.rand(3) == 0) {
				limits.max_distance = rand_range(rng, 0, 20);
			}
			for (unsigned int axis = 0; axis < 3; ++axis) {
				if (rng.rand(4) == 0) {
					limits.max_size[axis] = rand_range(rng, 1, 30);
				}
			}
			const unsigned int filter_seed = rng.rand(1000);
			RandomFilter filter(filter_seed);
			const bool has_filter = rng.rand(3) == 0;

			const ConnectedVoxels result = find(data, start, table, limits, has_filter ? &filter : nullptr);
			++status_counts[result.status];

			const bool is_start_within_bounds = bounds.contains(start);
			if (is_start_within_bounds && !is_voxel_loaded(data, start)) {
				ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_NOT_LOADED);
				ZN_TEST_ASSERT(result.positions.size() == 0 && result.box.is_empty());
				continue;
			}
			if (!is_start_within_bounds || !table.get_voxel(get_voxel(data, start)).belongs) {
				ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_START_DOES_NOT_BELONG);
				ZN_TEST_ASSERT(result.positions.size() == 0 && result.box.is_empty());
				continue;
			}
			const SimpleResult simple = find_simple(data, start, table, has_filter ? &filter_seed : nullptr);
			check_result(data, result, simple, limits, start);
			if (result.positions.size() > 2000) {
				++large_count;
			}
			if (filter.pairs.size() > 0) {
				++filtered_count;
			}
		}
		// Searching changes nothing
		ZN_TEST_ASSERT(get_all_voxels(data) == voxels_before);
	}

	// All kinds of results were compared
	ZN_TEST_ASSERT(status_counts[ConnectedVoxels::STATUS_FINISHED] > 50);
	ZN_TEST_ASSERT(status_counts[ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT] > 10);
	ZN_TEST_ASSERT(status_counts[ConnectedVoxels::STATUS_LIMIT_SIZE] > 10);
	ZN_TEST_ASSERT(status_counts[ConnectedVoxels::STATUS_NOT_LOADED] > 20);
	ZN_TEST_ASSERT(status_counts[ConnectedVoxels::STATUS_START_DOES_NOT_BELONG] > 20);
	ZN_TEST_ASSERT(large_count > 20);
	ZN_TEST_ASSERT(filtered_count > 20);
}

void test_connected_voxels_random_shapes_moved() {
	// The same voxels at different places relative to the borders of blocks give the same result, in the same order
	RandomPCG rng;
	rng.seed(351);
	const Vector3i shape_size(18, 21, 19);

	for (unsigned int shape_index = 0; shape_index < 6; ++shape_index) {
		const VoxelConnectionTable table = make_random_table(rng);
		StdVector<uint32_t> shape;
		for (int64_t i = Vector3iUtil::get_volume_u64(shape_size); i > 0; --i) {
			shape.push_back(rng.rand(3) == 0 ? 0 : g_test_ids[rng.rand(7)]);
		}
		Vector3i start = shape_size / 2;
		// A start that belongs
		for (const uint32_t id : g_test_ids) {
			if (table.get_voxel(id).belongs) {
				shape[Vector3iUtil::get_zxy_index(start, shape_size)] = id;
				break;
			}
		}
		ConnectedVoxelsLimits limits;
		if (shape_index % 3 == 1) {
			limits.max_voxel_count = 500;
		} else if (shape_index % 3 == 2) {
			limits.max_size = Vector3i(11, 9, 10);
		}

		ConnectedVoxels first_result;
		for (unsigned int move_index = 0; move_index < 20; ++move_index) {
			Vector3i offset(-9, -5, -7);
			if (move_index > 0 && move_index <= 16) {
				// Everywhere in a block
				offset = Vector3iUtil::create(move_index);
			} else if (move_index > 16) {
				offset = rand_position(rng, Box3i(Vector3i(-24, -24, -24), Vector3i(25, 25, 25)));
			}
			VoxelData data;
			data.set_bounds(Box3i(-32, -32, -32, 96, 96, 96));
			add_blocks(data, Box3i(-2, -2, -2, 6, 6, 6), 0);
			Box3i(Vector3i(), shape_size).for_each_cell([&](const Vector3i position) {
				const uint32_t id = shape[Vector3iUtil::get_zxy_index(position, shape_size)];
				if (id != 0) {
					set_voxel(data, position + offset, id);
				}
			});

			ConnectedVoxels result = find(data, start + offset, table, limits);
			for (Vector3i &position : result.positions) {
				position -= offset;
			}
			result.box.position -= offset;
			if (move_index == 0) {
				first_result = result;
				continue;
			}
			ZN_TEST_ASSERT(result.status == first_result.status);
			ZN_TEST_ASSERT(result.positions == first_result.positions);
			ZN_TEST_ASSERT(result.distances == first_result.distances);
			ZN_TEST_ASSERT(result.ids == first_result.ids);
			ZN_TEST_ASSERT(result.box == first_result.box);
		}
	}
}

void test_connected_voxels_limits() {
	VoxelData data;
	data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	add_blocks(data, Box3i(-2, -2, -2, 4, 4, 4), 0);
	// 7 x 5 x 3, over the borders of blocks
	const Box3i box(-4, -3, -1, 7, 5, 3);
	set_box(data, box, 9);
	VoxelConnectionTable table;
	set_rule(table, 9);
	const Vector3i start(-4, -3, -1);
	const int32_t volume = 7 * 5 * 3;

	ConnectedVoxels result = find(data, start, table);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
	ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(volume) && result.box == box);

	// As many as there are is not too many
	ConnectedVoxelsLimits limits;
	limits.max_voxel_count = volume;
	ZN_TEST_ASSERT(find(data, start, table, limits).status == ConnectedVoxels::STATUS_FINISHED);
	limits.max_voxel_count = volume - 1;
	result = find(data, start, table, limits);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT);
	ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(volume - 1));
	limits.max_voxel_count = 1;
	result = find(data, start, table, limits);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT && result.positions.size() == 1);
	limits.max_voxel_count = 0;
	result = find(data, start, table, limits);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT && result.positions.size() == 0);

	// Each axis has its own limit of size
	limits = ConnectedVoxelsLimits();
	limits.max_size = box.size;
	ZN_TEST_ASSERT(find(data, start, table, limits).status == ConnectedVoxels::STATUS_FINISHED);
	for (unsigned int axis = 0; axis < 3; ++axis) {
		for (const Vector3i from : { start, box.position + box.size - Vector3i(1, 1, 1) }) {
			limits = ConnectedVoxelsLimits();
			limits.max_size[axis] = box.size[axis] - 1;
			result = find(data, from, table, limits);
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_LIMIT_SIZE);
			ZN_TEST_ASSERT(result.box.size[axis] == box.size[axis] - 1);
		}
	}

	// A single voxel reaches no limit
	set_voxel(data, Vector3i(20, 20, 20), 9);
	limits.max_voxel_count = 1;
	limits.max_size = Vector3i(1, 1, 1);
	limits.max_distance = 0;
	result = find(data, Vector3i(20, 20, 20), table, limits);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && result.positions.size() == 1);
	ZN_TEST_ASSERT(result.distances[0] == 0 && result.ids[0] == 9);
	ZN_TEST_ASSERT(result.box == Box3i(20, 20, 20, 1, 1, 1));
}

void test_connected_voxels_limit_of_distance() {
	VoxelData data;
	data.set_bounds(Box3i(-32, -32, -32, 64, 64, 64));
	// Only the half with negative X
	add_blocks(data, Box3i(-2, -2, -2, 2, 4, 4), 0);
	VoxelConnectionTable table;
	set_rule(table, 1);
	// Two ways around a hole to the same voxels, one is longer. Distances follow the voxels, not the air.
	set_box(data, Box3i(-20, 0, 0, 20, 1, 1), 1);
	set_box(data, Box3i(-20, 0, 1, 1, 1, 3), 1);
	set_box(data, Box3i(-20, 0, 4, 20, 1, 1), 1);
	const Vector3i start(-10, 0, 0);

	for (int max_distance = 0; max_distance < 40; ++max_distance) {
		ConnectedVoxelsLimits limits;
		limits.max_distance = max_distance;
		// Farther voxels don't count for the other limits
		limits.max_voxel_count = 1 + 2 * max_distance;
		const ConnectedVoxels result = find(data, start, table, limits);
		if (max_distance <= 9) {
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
			ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(1 + 2 * max_distance));
			ZN_TEST_ASSERT(result.distances.back() == max_distance);
			ZN_TEST_ASSERT(result.box == Box3i(-10 - max_distance, 0, 0, 1 + 2 * max_distance, 1, 1));
		} else {
			// The voxel after the last one on the right is not loaded, which matters as soon as it is within the
			// distance
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_NOT_LOADED);
		}
	}
	// With more of the world loaded, the longer way is followed to its end
	add_blocks(data, Box3i(0, -2, -2, 1, 4, 4), 0);
	set_voxel(data, Vector3i(0, 0, 4), 1);
	ConnectedVoxelsLimits limits;
	limits.max_distance = 34;
	ConnectedVoxels result = find(data, start, table, limits);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
	ZN_TEST_ASSERT(result.positions.back() == Vector3i(0, 0, 4) && result.distances.back() == 34);
	limits.max_distance = 33;
	result = find(data, start, table, limits);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
	ZN_TEST_ASSERT(result.positions.back() == Vector3i(-1, 0, 4) && result.distances.back() == 33);
}

namespace {

class CountingGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		++call_count;
		input.voxel_buffer.fill(1, CHANNEL);
		return Result();
	}

	VoxelSingleValue generate_single(Vector3i pos, unsigned int channel) override {
		++call_count;
		VoxelSingleValue v;
		v.i = 1;
		return v;
	}

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}

	std::atomic_uint32_t call_count = { 0 };
};

} // namespace

void test_connected_voxels_not_loaded() {
	for (const bool has_block_without_voxels : { false, true }) {
		for (unsigned int side = 0; side < 6; ++side) {
			Ref<CountingGenerator> generator(memnew(CountingGenerator));
			VoxelData data;
			data.set_bounds(Box3i(-16, -16, -16, 48, 48, 48));
			data.set_generator(generator);
			// Only the block in the middle is loaded
			add_blocks(data, Box3i(0, 0, 0, 1, 1, 1), 0);
			if (has_block_without_voxels) {
				Box3i(-1, -1, -1, 3, 3, 3).for_each_cell([&data](const Vector3i bpos) {
					if (bpos != Vector3i()) {
						ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(0)));
					}
				});
			}
			VoxelConnectionTable table;
			set_rule(table, 1);
			set_rule(table, 2, VoxelConnectionTable::ALL_SIDES & ~(1 << side));

			// A line from the middle to the border
			const unsigned int axis = side / 2;
			const int step = side % 2 == 0 ? -1 : 1;
			Vector3i position(7, 7, 7);
			const Vector3i start = position;
			int32_t count = 0;
			for (; position[axis] >= 0 && position[axis] < BLOCK_SIZE; position[axis] += step) {
				set_voxel(data, position, 1);
				++count;
			}
			Vector3i last_position = position;
			last_position[axis] -= step;

			ConnectedVoxels result = find(data, start, table);
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_NOT_LOADED);
			ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(count));
			ZN_TEST_ASSERT(result.positions.back() == last_position);

			// It doesn't matter if it is too far, or if the last voxel doesn't connect to that side
			ConnectedVoxelsLimits limits;
			limits.max_distance = count - 1;
			result = find(data, start, table, limits);
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
			ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(count));
			limits.max_distance = count;
			ZN_TEST_ASSERT(find(data, start, table, limits).status == ConnectedVoxels::STATUS_NOT_LOADED);
			set_voxel(data, last_position, 2);
			result = find(data, start, table);
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
			ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(count));

			// The start itself
			result = find(data, position, table);
			ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_NOT_LOADED && result.positions.size() == 0);

			ZN_TEST_ASSERT(generator->call_count == 0);
		}
	}
}

void test_connected_voxels_bounds() {
	// Not aligned with blocks, and everything is loaded
	VoxelData data;
	const Box3i bounds(-5, -6, -7, 15, 16, 17);
	data.set_bounds(bounds);
	add_blocks(data, Box3i(-1, -1, -1, 2, 2, 2), 1);
	VoxelConnectionTable table;
	// Air too, which is what there is outside
	set_rule(table, 0);
	set_rule(table, 1);
	ConnectedVoxels result = find(data, Vector3i(), table);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
	ZN_TEST_ASSERT(result.box == bounds);
	ZN_TEST_ASSERT(result.positions.size() == static_cast<size_t>(Vector3iUtil::get_volume_u64(bounds.size)));

	const int int_max = std::numeric_limits<int>::max();
	const int int_min = std::numeric_limits<int>::min();
	for (const Vector3i start : { Vector3i(-6, 0, 0),
								  Vector3i(0, 10, 0),
								  Vector3i(100, 0, 0),
								  Vector3i(int_max, int_max, int_max),
								  Vector3i(int_min, int_min, int_min) }) {
		result = find(data, start, table);
		ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_START_DOES_NOT_BELONG && result.positions.size() == 0);
	}
}

void test_connected_voxels_sides_and_groups() {
	VoxelData data;
	data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	add_blocks(data, Box3i(-1, -1, -1, 2, 2, 2), 0);
	static const Vector3i directions[6] = { Vector3i(-1, 0, 0), Vector3i(1, 0, 0),	Vector3i(0, -1, 0),
											Vector3i(0, 1, 0),	Vector3i(0, 0, -1), Vector3i(0, 0, 1) };

	// Both have to connect on the side where they touch
	const Vector3i start(0, 0, 0);
	set_voxel(data, start, 1);
	for (unsigned int side = 0; side < 6; ++side) {
		const Vector3i neighbor_position = start + directions[side];
		set_voxel(data, neighbor_position, 2);
		for (unsigned int start_side = 0; start_side < 6; ++start_side) {
			for (unsigned int neighbor_side = 0; neighbor_side < 6; ++neighbor_side) {
				VoxelConnectionTable table;
				set_rule(table, 1, 1 << start_side);
				set_rule(table, 2, 1 << neighbor_side);
				const bool expected =
						directions[start_side] == directions[side] && directions[neighbor_side] == -directions[side];
				const ConnectedVoxels result = find(data, start, table);
				ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
				ZN_TEST_ASSERT(result.positions.size() == (expected ? 2u : 1u));
				ZN_TEST_ASSERT(!expected || result.positions[1] == neighbor_position);
			}
		}
		set_voxel(data, neighbor_position, 0);
	}

	// Groups only connect with themselves, unless they are told otherwise
	set_voxel(data, Vector3i(-1, 0, 0), 2);
	for (unsigned int group_a = 0; group_a < VoxelConnectionTable::GROUP_COUNT; ++group_a) {
		for (unsigned int group_b = 0; group_b < VoxelConnectionTable::GROUP_COUNT; ++group_b) {
			VoxelConnectionTable table;
			set_rule(table, 1, VoxelConnectionTable::ALL_SIDES, group_a);
			set_rule(table, 2, VoxelConnectionTable::ALL_SIDES, group_b);
			ZN_TEST_ASSERT(find(data, start, table).positions.size() == (group_a == group_b ? 2u : 1u));
			table.connected_groups[group_a] ^= uint32_t(1) << group_b;
			if (group_a != group_b) {
				table.connected_groups[group_b] ^= uint32_t(1) << group_a;
			}
			ZN_TEST_ASSERT(find(data, start, table).positions.size() == (group_a == group_b ? 1u : 2u));
		}
	}
}

void test_connected_voxels_large_ids() {
	// IDs above 255 are not mixed up with those that have the same lower byte
	VoxelData data;
	data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	add_blocks(data, Box3i(-1, -1, -1, 2, 2, 2), 0);
	set_voxel(data, Vector3i(-1, 0, 0), 300);
	set_voxel(data, Vector3i(0, 0, 0), 65535);
	set_voxel(data, Vector3i(1, 0, 0), 300 - 256);
	VoxelConnectionTable table;
	set_rule(table, 300);
	set_rule(table, 65535);
	ConnectedVoxels result = find(data, Vector3i(), table);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && result.positions.size() == 2);
	ZN_TEST_ASSERT(result.ids[0] == 65535 && result.ids[1] == 300);

	// Blocks can have deeper channels than the format. What doesn't fit in 16 bits is no ID, and never belongs.
	for (const VoxelBuffer::Depth depth : { VoxelBuffer::DEPTH_32_BIT, VoxelBuffer::DEPTH_64_BIT }) {
		VoxelData deep_data;
		deep_data.set_bounds(Box3i(0, 0, 0, 16, 16, 16));
		add_block(deep_data, Vector3i(), make_block_voxels(depth, 0x10000 + 300));
		ZN_TEST_ASSERT(find(deep_data, Vector3i(), table).status == ConnectedVoxels::STATUS_START_DOES_NOT_BELONG);
		set_voxel(deep_data, Vector3i(0, 0, 0), 300);
		set_voxel(deep_data, Vector3i(0, 1, 0), 65535);
		ZN_TEST_ASSERT(get_voxel(deep_data, Vector3i(1, 0, 0)) == 0x10000 + 300);
		result = find(deep_data, Vector3i(), table);
		ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && result.positions.size() == 2);
	}
}

namespace {

class FixedFilter : public ConnectedVoxelsFilter {
public:
	Answer can_connect(
			const Vector3i from_position,
			const uint32_t from_id,
			const Vector3i to_position,
			const uint32_t to_id
	) override {
		++call_count;
		ZN_TEST_ASSERT(from_id == 1 && to_id == 2);
		ZN_TEST_ASSERT(from_position == Vector3i() && to_position == Vector3i(0, 1, 0));
		return answer;
	}

	Answer answer = ANSWER_CONNECT;
	unsigned int call_count = 0;
};

} // namespace

void test_connected_voxels_filter_answers() {
	VoxelData data;
	data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	add_blocks(data, Box3i(-1, -1, -1, 2, 2, 2), 0);
	set_voxel(data, Vector3i(0, 0, 0), 1);
	set_voxel(data, Vector3i(0, 1, 0), 2);
	// The filter is not asked about these, because the table doesn't connect them
	set_voxel(data, Vector3i(1, 0, 0), 3);
	set_voxel(data, Vector3i(-1, 0, 0), 4);
	set_voxel(data, Vector3i(0, 0, 1), 5);
	VoxelConnectionTable table;
	set_rule(table, 1);
	set_rule(table, 2);
	set_rule(table, 3, VoxelConnectionTable::ALL_SIDES, 1);
	set_rule(table, 4, 0);

	FixedFilter filter;
	ConnectedVoxels result = find(data, Vector3i(), table, ConnectedVoxelsLimits(), &filter);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && result.positions.size() == 2);
	ZN_TEST_ASSERT(filter.call_count == 1);

	filter.answer = ConnectedVoxelsFilter::ANSWER_REFUSE;
	result = find(data, Vector3i(), table, ConnectedVoxelsLimits(), &filter);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && result.positions.size() == 1);

	filter.answer = ConnectedVoxelsFilter::ANSWER_FAIL;
	result = find(data, Vector3i(), table, ConnectedVoxelsLimits(), &filter);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_CALLBACK_FAILED && result.positions.size() == 1);

	// Nothing is asked beyond the limit of distance
	filter.call_count = 0;
	ConnectedVoxelsLimits limits;
	limits.max_distance = 0;
	result = find(data, Vector3i(), table, limits, &filter);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && filter.call_count == 0);

	// A voxel that is refused doesn't count for the limit
	filter.answer = ConnectedVoxelsFilter::ANSWER_REFUSE;
	limits = ConnectedVoxelsLimits();
	limits.max_voxel_count = 1;
	limits.max_size = Vector3i(1, 1, 1);
	result = find(data, Vector3i(), table, limits, &filter);
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED && filter.call_count == 1);
}

namespace {

// Does everything that could disturb a search
class DestructiveFilter : public ConnectedVoxelsFilter {
public:
	DestructiveFilter(VoxelData &p_data, const VoxelConnectionTable &p_table) : data(p_data), table(p_table) {}

	Answer can_connect(const Vector3i, const uint32_t, const Vector3i, const uint32_t) override {
		if (call_count == 0) {
			// Another search, which needs more blocks than the one that is running so far
			const ConnectedVoxels result = find(data, Vector3i(-1, -1, -1), table);
			ZN_TEST_ASSERT(result.positions.size() == 32 * 32 * 32);
			// Needs to lock for writing
			data.get_bounds().for_each_cell([this](const Vector3i position) { //
				if (data.voxel_to_block(position) == Vector3i()) {
					set_voxel(data, position, 0);
				}
			});
		} else if (call_count == 10) {
			data.unload_blocks(Box3i(0, 0, 0, 1, 1, 1), 0, nullptr);
		}
		++call_count;
		return ANSWER_CONNECT;
	}

	VoxelData &data;
	const VoxelConnectionTable &table;
	unsigned int call_count = 0;
};

} // namespace

void test_connected_voxels_filter_changes_voxels() {
	VoxelData data;
	data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	add_blocks(data, Box3i(-1, -1, -1, 2, 2, 2), 1);
	// Not uniform
	set_voxel(data, Vector3i(8, 8, 8), 2);
	VoxelConnectionTable table;
	set_rule(table, 1);
	set_rule(table, 2);
	DestructiveFilter filter(data, table);
	const ConnectedVoxels result = find(data, Vector3i(8, 8, 8), table, ConnectedVoxelsLimits(), &filter);
	// The block was read before it was changed and removed, and the others were never changed
	ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
	ZN_TEST_ASSERT(result.positions.size() == 32 * 32 * 32);
	ZN_TEST_ASSERT(result.ids[0] == 2 && result.ids[1] == 1);
	ZN_TEST_ASSERT(find(data, Vector3i(8, 8, 8), table).status == ConnectedVoxels::STATUS_NOT_LOADED);
}

namespace {

struct WriterContext {
	VoxelData data;
	std::atomic_bool done = { false };
};

} // namespace

void test_connected_voxels_during_edits() {
	WriterContext context;
	context.data.set_bounds(Box3i(-16, -16, -16, 32, 32, 32));
	add_blocks(context.data, Box3i(-1, -1, -1, 2, 2, 2), 1);

	Thread thread;
	thread.start(
			[](void *userdata) {
				WriterContext &ctx = *static_cast<WriterContext *>(userdata);
				SpatialLock3D &spatial_lock = ctx.data.get_spatial_lock(0);
				for (unsigned int i = 0; i < 400; ++i) {
					// All of a block gets another ID at once
					const Vector3i bpos(-static_cast<int>(i & 1), 0, -static_cast<int>((i >> 1) & 1));
					const BoxBounds3i locked_box = BoxBounds3i::from_position(bpos);
					// Wait until a search holds a lock, then write as soon as possible. If the search didn't hold it
					// while it reads, the write would get in between.
					while (spatial_lock.get_locked_boxes_count() == 0) {
						std::this_thread::yield();
					}
					while (!spatial_lock.try_lock_write(locked_box)) {
					}
					{
						std::shared_ptr<VoxelBuffer> voxels = ctx.data.try_get_block_voxels(bpos);
						voxels->fill(300 + ((i >> 2) % 3), CHANNEL);
						if ((i >> 2) % 5 != 0) {
							voxels->decompress_channel(CHANNEL);
						}
					}
					spatial_lock.unlock_write(locked_box);
				}
				ctx.done = true;
			},
			&context
	);

	VoxelConnectionTable table;
	for (const uint32_t id : { 1, 300, 301, 302 }) {
		set_rule(table, id);
	}
	bool last_read = false;
	while (!last_read) {
		// Read at least once after the last edit
		last_read = context.done;
		const ConnectedVoxels result = find(context.data, Vector3i(), table);
		ZN_TEST_ASSERT(result.status == ConnectedVoxels::STATUS_FINISHED);
		ZN_TEST_ASSERT(result.positions.size() == 32 * 32 * 32);
		// Each block is seen before or after an edit, never in between
		StdUnorderedMap<Vector3i, uint16_t> block_ids;
		for (size_t i = 0; i < result.positions.size(); ++i) {
			const Vector3i bpos = context.data.voxel_to_block(result.positions[i]);
			ZN_TEST_ASSERT(block_ids.insert({ bpos, result.ids[i] }).first->second == result.ids[i]);
		}
	}
	thread.wait_to_finish();
}

} // namespace zylann::voxel::tests
