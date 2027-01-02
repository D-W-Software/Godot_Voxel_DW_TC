#include "test_collision_box_merger.h"
#include "../../meshers/blocky/blocky_baked_library.h"
#include "../../meshers/collision_box_merger.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/box3i.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <algorithm>

namespace zylann::voxel::tests {

using namespace collision_box_merger;

// `ZN_TEST_ASSERT_MSG` prints the expression of its message, not the values in it
#define ASSERT_WITH_VALUES(m_cond, m_message)                                                                          \
	if ((m_cond) == false) {                                                                                           \
		ZN_PRINT_ERROR(m_message);                                                                                     \
		ZN_TEST_ASSERT(m_cond);                                                                                        \
	}

namespace {

constexpr uint32_t ALL_MODELS = 0xffffffff;

blocky::BakedLibrary make_library(const StdVector<StdVector<AABB>> &models) {
	blocky::BakedLibrary library;
	library.models.resize(models.size());
	for (size_t i = 0; i < models.size(); ++i) {
		blocky::BakedModel &model = library.models[i];
		model.clear();
		model.empty = false;
		model.box_collision_mask = 1;
		model.box_collision_aabbs = models[i];
	}
	return library;
}

const AABB CUBE(Vector3(), Vector3(1, 1, 1));
const AABB BOTTOM_SLAB(Vector3(), Vector3(1, 0.5, 1));
const AABB TOP_SLAB(Vector3(0, 0.5, 0), Vector3(1, 0.5, 1));

VoxelBuffer make_voxels(const Vector3i size) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(size);
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::DEPTH_16_BIT);
	return voxels;
}

// The boxes of each voxel, without any change but the rounding
void get_single_boxes(
		const VoxelBuffer &voxels,
		const Box3i area,
		const blocky::BakedLibrary &library,
		const uint32_t mask,
		StdVector<Box> &out_boxes
) {
	area.for_each_cell([&](const Vector3i position) {
		const uint64_t id = voxels.get_voxel(position, VoxelBuffer::CHANNEL_TYPE);
		if (!library.has_model(id) || (library.models[id].box_collision_mask & mask) == 0) {
			return;
		}
		for (const AABB &aabb : library.models[id].box_collision_aabbs) {
			Box box;
			for (unsigned int axis = 0; axis < 3; ++axis) {
				const double offset = position[axis] - area.position[axis];
				const double min = aabb.position[axis];
				const double max = min + aabb.size[axis];
				box.min[axis] = static_cast<int>(Math::round((offset + min) * UNITS_PER_VOXEL));
				box.max[axis] = static_cast<int>(Math::round((offset + max) * UNITS_PER_VOXEL));
			}
			out_boxes.push_back(box);
		}
	});
}

// Space covered by boxes, in cells between all coordinates that occur
class CoveredSpace {
public:
	CoveredSpace(const StdVector<Box> &a, const StdVector<Box> &b) {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			StdVector<int> &coordinates = _coordinates[axis];
			for (const StdVector<Box> *boxes : { &a, &b }) {
				for (const Box &box : *boxes) {
					coordinates.push_back(box.min[axis]);
					coordinates.push_back(box.max[axis]);
				}
			}
			std::sort(coordinates.begin(), coordinates.end());
			coordinates.erase(std::unique(coordinates.begin(), coordinates.end()), coordinates.end());
		}
	}

	// How many boxes cover each cell
	StdVector<int> count_boxes(const StdVector<Box> &boxes) const {
		StdVector<int> counts;
		counts.resize(_coordinates[0].size() * _coordinates[1].size() * _coordinates[2].size(), 0);
		for (const Box &box : boxes) {
			Vector3i min;
			Vector3i max;
			for (unsigned int axis = 0; axis < 3; ++axis) {
				min[axis] = get_index(axis, box.min[axis]);
				max[axis] = get_index(axis, box.max[axis]);
			}
			Box3i::from_min_max(min, max).for_each_cell([this, &counts](const Vector3i cell) {
				++counts[cell.x + _coordinates[0].size() * (cell.y + _coordinates[1].size() * cell.z)];
			});
		}
		return counts;
	}

private:
	int get_index(const unsigned int axis, const int coordinate) const {
		const StdVector<int> &coordinates = _coordinates[axis];
		return static_cast<int>(
				std::lower_bound(coordinates.begin(), coordinates.end(), coordinate) - coordinates.begin()
		);
	}

	FixedArray<StdVector<int>, 3> _coordinates;
};

bool can_join(const Box &a, const Box &b) {
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const unsigned int axis1 = (axis + 1) % 3;
		const unsigned int axis2 = (axis + 2) % 3;
		if ((a.max[axis] == b.min[axis] || b.max[axis] == a.min[axis]) && //
			a.min[axis1] == b.min[axis1] && a.max[axis1] == b.max[axis1] && //
			a.min[axis2] == b.min[axis2] && a.max[axis2] == b.max[axis2]) {
			return true;
		}
	}
	return false;
}

void check_boxes(const StdVector<Box> &single_boxes, const StdVector<Box> &merged_boxes) {
	const CoveredSpace space(single_boxes, merged_boxes);
	const StdVector<int> expected = space.count_boxes(single_boxes);
	const StdVector<int> counts = space.count_boxes(merged_boxes);
	for (size_t i = 0; i < counts.size(); ++i) {
		ASSERT_WITH_VALUES(
				counts[i] == (expected[i] > 0 ? 1 : 0),
				format("Cell {} is in {} merged boxes and {} single ones", i, counts[i], expected[i])
		);
	}
	for (size_t i = 0; i < merged_boxes.size(); ++i) {
		for (size_t j = i + 1; j < merged_boxes.size(); ++j) {
			ASSERT_WITH_VALUES(
					!can_join(merged_boxes[i], merged_boxes[j]), format("Boxes {} and {} could be one", i, j)
			);
		}
	}
}

// Returns the number of merged boxes
int check_voxels(
		const VoxelBuffer &voxels,
		const Box3i area,
		const blocky::BakedLibrary &library,
		const uint32_t mask,
		int *out_single_count = nullptr
) {
	StdVector<Box> single_boxes;
	get_single_boxes(voxels, area, library, mask, single_boxes);
	StdVector<Box> merged_boxes;
	merge_blocky_voxels(voxels, area, library, mask, merged_boxes);
	check_boxes(single_boxes, merged_boxes);
	if (out_single_count != nullptr) {
		*out_single_count = static_cast<int>(single_boxes.size());
	}
	return static_cast<int>(merged_boxes.size());
}

void check_count(const int count, const int expected) {
	ASSERT_WITH_VALUES(count == expected, format("Got {} boxes, expected {}", count, expected));
}

} // namespace

void test_collision_box_merger_cubes() {
	const blocky::BakedLibrary library = make_library({ {}, { CUBE } });
	VoxelBuffer voxels = make_voxels(Vector3i(18, 18, 18));
	const Box3i area(Vector3i(1, 1, 1), Vector3i(16, 16, 16));
	check_count(check_voxels(voxels, area, library, ALL_MODELS), 0);

	// Voxels around the area don't count
	voxels.fill(1, VoxelBuffer::CHANNEL_TYPE);
	StdVector<Box> boxes;
	merge_blocky_voxels(voxels, area, library, ALL_MODELS, boxes);
	check_count(static_cast<int>(boxes.size()), 1);
	const Box expected{ Vector3i(), Vector3iUtil::create(16 * UNITS_PER_VOXEL) };
	ZN_TEST_ASSERT(boxes[0] == expected);

	// IDs without a model
	voxels.fill(2, VoxelBuffer::CHANNEL_TYPE);
	check_count(check_voxels(voxels, area, library, ALL_MODELS), 0);

	// A hole in the middle leaves 6 boxes around it
	voxels.fill(1, VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(0, Vector3i(8, 9, 10), VoxelBuffer::CHANNEL_TYPE);
	const int count = check_voxels(voxels, area, library, ALL_MODELS);
	ASSERT_WITH_VALUES(count <= 7, format("{} boxes around a hole", count));

	VoxelBuffer colors(VoxelBuffer::ALLOCATOR_DEFAULT);
	colors.create(Vector3i(4, 4, 4));
	colors.set_channel_depth(VoxelBuffer::CHANNEL_COLOR, VoxelBuffer::DEPTH_16_BIT);
	colors.fill_area(5, Vector3i(1, 1, 1), Vector3i(3, 2, 4), VoxelBuffer::CHANNEL_COLOR);
	boxes.clear();
	merge_colored_cubes(colors, Box3i(Vector3i(), Vector3i(4, 4, 4)), boxes);
	check_count(static_cast<int>(boxes.size()), 1);
	const Box expected_color_box{ Vector3i(1, 1, 1) * UNITS_PER_VOXEL, Vector3i(3, 2, 4) * UNITS_PER_VOXEL };
	ZN_TEST_ASSERT(boxes[0] == expected_color_box);
}

void test_collision_box_merger_models() {
	blocky::BakedLibrary library = make_library(
			{
					{},
					{ CUBE },
					{ BOTTOM_SLAB },
					// The same cube in two parts
					{ BOTTOM_SLAB, TOP_SLAB },
					// Stairs, as two boxes that overlap
					{ BOTTOM_SLAB, AABB(Vector3(0, 0, 0.5), Vector3(1, 1, 0.5)) },
					// Fence, higher than its voxel
					{ AABB(Vector3(0.25, 0, 0.25), Vector3(0.5, 1.5, 0.5)) },
					// Boxes without space, and thinner than the precision
					{ AABB(), AABB(Vector3(), Vector3(1, 0, 1)), AABB(Vector3(), Vector3(1, 0.000001, 1)) },
					// 0.1 + 0.9 is not exactly 1
					{ AABB(Vector3(0.1, 0.1, 0.1), Vector3(0.9, 0.9, 0.9)) },
					{ AABB(Vector3(0, 0.1, 0.1), Vector3(0.7, 0.9, 0.9)) },
			}
	);
	library.models[2].box_collision_mask = 2;
	const Box3i area(Vector3i(), Vector3i(4, 4, 4));
	const auto count = [&library, area](StdVector<std::pair<Vector3i, int>> placed, const uint32_t mask) {
		VoxelBuffer voxels = make_voxels(area.size);
		for (const std::pair<Vector3i, int> &p : placed) {
			voxels.set_voxel(p.second, p.first, VoxelBuffer::CHANNEL_TYPE);
		}
		return check_voxels(voxels, area, library, mask);
	};
	// Different heights don't match
	check_count(count({ { Vector3i(0, 0, 0), 1 }, { Vector3i(1, 0, 0), 2 } }, 3), 2);
	check_count(count({ { Vector3i(0, 0, 0), 2 }, { Vector3i(1, 0, 0), 2 } }, 3), 1);
	check_count(count({ { Vector3i(0, 0, 0), 2 }, { Vector3i(0, 1, 0), 2 } }, 3), 2);
	// A slab on a cube has the whole side in common
	check_count(count({ { Vector3i(0, 0, 0), 1 }, { Vector3i(0, 1, 0), 2 } }, 3), 1);
	check_count(count({ { Vector3i(0, 0, 0), 1 }, { Vector3i(1, 0, 0), 2 } }, 1), 1);
	check_count(count({ { Vector3i(0, 0, 0), 1 }, { Vector3i(1, 0, 0), 2 } }, 4), 0);
	check_count(count({ { Vector3i(0, 0, 0), 1 }, { Vector3i(1, 0, 0), 3 } }, 3), 1);
	check_count(count({ { Vector3i(0, 0, 0), 4 }, { Vector3i(1, 0, 0), 4 }, { Vector3i(2, 0, 0), 4 } }, 3), 2);
	check_count(count({ { Vector3i(0, 0, 0), 5 }, { Vector3i(0, 1, 0), 5 }, { Vector3i(0, 2, 0), 5 } }, 3), 1);
	// The upper end of the fence is in the cube
	check_count(count({ { Vector3i(0, 3, 0), 5 }, { Vector3i(2, 0, 0), 5 }, { Vector3i(2, 1, 0), 1 } }, 3), 3);
	check_count(count({ { Vector3i(0, 0, 0), 6 } }, 3), 0);
	check_count(count({ { Vector3i(0, 0, 0), 7 }, { Vector3i(1, 0, 0), 8 } }, 3), 1);
}

void test_collision_box_merger_random_cubes() {
	const blocky::BakedLibrary library = make_library({ {}, { CUBE } });
	RandomPCG random;
	random.seed(371);
	for (int round = 0; round < 60; ++round) {
		const Vector3i size(1 + random.rand() % 12, 1 + random.rand() % 12, 1 + random.rand() % 12);
		VoxelBuffer voxels = make_voxels(size + Vector3i(2, 2, 2));
		const unsigned int percentage = random.rand() % 101;
		Box3i(Vector3i(), voxels.get_size()).for_each_cell([&](const Vector3i position) {
			if (random.rand() % 100 < percentage) {
				voxels.set_voxel(1, position, VoxelBuffer::CHANNEL_TYPE);
			}
		});
		int single_count;
		const int count = check_voxels(voxels, Box3i(Vector3i(1, 1, 1), size), library, ALL_MODELS, &single_count);
		ASSERT_WITH_VALUES(
				count <= single_count, format("{} merged boxes instead of {} single ones", count, single_count)
		);
	}
}

void test_collision_box_merger_random_models() {
	RandomPCG random;
	random.seed(3710);
	for (int round = 0; round < 150; ++round) {
		// Coarse coordinates have many sides that match, fine ones have none
		const int steps = round % 3 == 0 ? UNITS_PER_VOXEL : (round % 3 == 1 ? 2 : 4);
		// Larger models overlap their neighbors
		const bool allow_large = round % 2 == 0;
		StdVector<StdVector<AABB>> models;
		models.push_back({});
		models.push_back({ CUBE });
		while (models.size() < 5) {
			StdVector<AABB> aabbs;
			const unsigned int count = 1 + random.rand() % 3;
			for (unsigned int i = 0; i < count; ++i) {
				AABB aabb;
				for (unsigned int axis = 0; axis < 3; ++axis) {
					const int range = allow_large ? 2 * steps : steps;
					int a = static_cast<int>(random.rand() % (range + 1));
					int b = static_cast<int>(random.rand() % (range + 1));
					if (a == b) {
						a = 0;
						b = steps;
					}
					const int offset = allow_large ? steps / 2 : 0;
					aabb.position[axis] = static_cast<real_t>(MIN(a, b) - offset) / steps;
					aabb.size[axis] = static_cast<real_t>(Math::abs(a - b)) / steps;
				}
				aabbs.push_back(aabb);
			}
			models.push_back(aabbs);
		}
		blocky::BakedLibrary library = make_library(models);
		library.models[4].box_collision_mask = 2;

		const Vector3i size(1 + random.rand() % 4, 1 + random.rand() % 4, 1 + random.rand() % 4);
		VoxelBuffer voxels = make_voxels(size);
		// Often the same model as before
		int id = 0;
		const Box3i area(Vector3i(), size);
		area.for_each_cell([&](const Vector3i position) {
			if (random.rand() % 3 != 0) {
				id = random.rand() % 5;
			}
			voxels.set_voxel(id, position, VoxelBuffer::CHANNEL_TYPE);
		});
		check_voxels(voxels, area, library, ALL_MODELS);
		check_voxels(voxels, area, library, 1);
	}
}

// Typical shapes. Fails if a change of the merger makes it need more boxes.
void test_collision_box_merger_box_counts() {
	const blocky::BakedLibrary library = make_library({ {}, { CUBE }, { BOTTOM_SLAB } });
	const Box3i area(Vector3i(), Vector3i(16, 16, 16));
	struct Shape {
		const char *name;
		int max_count;
		int (*get_voxel)(const Vector3i p);
	};
	static const Shape shapes[] = {
		{ "floor", 1, [](const Vector3i p) { return p.y == 0 ? 1 : 0; } },
		{ "floor with slabs", 2, [](const Vector3i p) { return p.y == 0 ? 1 : (p.y == 1 && p.x > 7 ? 2 : 0); } },
		{ "room",
		  6,
		  [](const Vector3i p) {
			  return p.x == 0 || p.y == 0 || p.z == 0 || p.x == 15 || p.y == 15 || p.z == 15 ? 1 : 0;
		  } },
		{ "stairs", 16, [](const Vector3i p) { return p.y <= p.x ? 1 : 0; } },
		{ "hull",
		  57,
		  [](const Vector3i p) {
			  // Narrower to the bottom and the front, hollow, with a deck
			  const int half_width = MIN(7, 2 + p.y) * MIN(16, 4 + p.z * 2) / 16;
			  const int distance = Math::abs(p.x - 8);
			  return p.y < 8 && distance <= half_width && (distance >= half_width - 1 || p.y == 0 || p.y == 6) ? 1 : 0;
		  } },
		{ "ball",
		  69,
		  [](const Vector3i p) {
			  const Vector3i d = p * 2 - Vector3i(15, 15, 15);
			  return d.x * d.x + d.y * d.y + d.z * d.z < 225 ? 1 : 0;
		  } },
		{ "checkerboard", 2048, [](const Vector3i p) { return (p.x + p.y + p.z) & 1; } },
	};
	for (const Shape &shape : shapes) {
		VoxelBuffer voxels = make_voxels(area.size);
		area.for_each_cell([&voxels, &shape](const Vector3i position) {
			voxels.set_voxel(shape.get_voxel(position), position, VoxelBuffer::CHANNEL_TYPE);
		});
		int single_count;
		const int count = check_voxels(voxels, area, library, ALL_MODELS, &single_count);
		ZN_PRINT_VERBOSE(format("Merged boxes of {}: {} of {}", shape.name, count, single_count));
		ASSERT_WITH_VALUES(
				count <= shape.max_count,
				format("{}: {} boxes, expected at most {}", shape.name, count, shape.max_count)
		);
	}
}

} // namespace zylann::voxel::tests
