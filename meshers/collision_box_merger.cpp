#include "collision_box_merger.h"
#include "../storage/voxel_buffer.h"
#include "../util/containers/std_unordered_map.h"
#include "../util/errors.h"
#include "../util/math/funcs.h"
#include "../util/profiling.h"
#include "blocky/blocky_baked_library.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace zylann::voxel::collision_box_merger {

namespace {

bool overlaps(const Box &a, const Box &b) {
	return a.min.x < b.max.x && b.min.x < a.max.x && //
			a.min.y < b.max.y && b.min.y < a.max.y && //
			a.min.z < b.max.z && b.min.z < a.max.z;
}

// Appends what is left of a box that overlaps another one: up to 6 boxes around it
void subtract(Box box, const Box &removed, StdVector<Box> &out_pieces) {
	for (unsigned int axis = 0; axis < 3; ++axis) {
		if (box.min[axis] < removed.min[axis]) {
			Box piece = box;
			piece.max[axis] = removed.min[axis];
			out_pieces.push_back(piece);
			box.min[axis] = removed.min[axis];
		}
		if (box.max[axis] > removed.max[axis]) {
			Box piece = box;
			piece.min[axis] = removed.max[axis];
			out_pieces.push_back(piece);
			box.max[axis] = removed.max[axis];
		}
	}
}

// Appends the parts of a box that are not covered by the boxes yet
void add_without_overlaps(const Box &box, StdVector<Box> &boxes) {
	StdVector<Box> pieces;
	StdVector<Box> next_pieces;
	pieces.push_back(box);
	const size_t box_count = boxes.size();
	for (size_t i = 0; i < box_count && !pieces.empty(); ++i) {
		const Box other = boxes[i];
		if (!overlaps(box, other)) {
			continue;
		}
		next_pieces.clear();
		for (const Box &piece : pieces) {
			if (overlaps(piece, other)) {
				subtract(piece, other, next_pieces);
			} else {
				next_pieces.push_back(piece);
			}
		}
		std::swap(pieces, next_pieces);
	}
	boxes.insert(boxes.end(), pieces.begin(), pieces.end());
}

// Joins boxes that touch along an axis and have the same extents along the two others
bool join_along_axis(StdVector<Box> &boxes, const unsigned int axis) {
	const unsigned int axis1 = (axis + 1) % 3;
	const unsigned int axis2 = (axis + 2) % 3;
	std::sort(boxes.begin(), boxes.end(), [axis, axis1, axis2](const Box &a, const Box &b) {
		if (a.min[axis1] != b.min[axis1]) {
			return a.min[axis1] < b.min[axis1];
		}
		if (a.min[axis2] != b.min[axis2]) {
			return a.min[axis2] < b.min[axis2];
		}
		if (a.max[axis1] != b.max[axis1]) {
			return a.max[axis1] < b.max[axis1];
		}
		if (a.max[axis2] != b.max[axis2]) {
			return a.max[axis2] < b.max[axis2];
		}
		return a.min[axis] < b.min[axis];
	});
	size_t count = 0;
	for (size_t i = 0; i < boxes.size(); ++i) {
		const Box box = boxes[i];
		if (count > 0) {
			Box &prev = boxes[count - 1];
			if (prev.max[axis] == box.min[axis] && //
				prev.min[axis1] == box.min[axis1] && prev.max[axis1] == box.max[axis1] && //
				prev.min[axis2] == box.min[axis2] && prev.max[axis2] == box.max[axis2]) {
				prev.max[axis] = box.max[axis];
				continue;
			}
		}
		boxes[count] = box;
		++count;
	}
	const bool joined = count < boxes.size();
	boxes.resize(count);
	return joined;
}

void join(StdVector<Box> &boxes) {
	// Stops once no axis has anything to join since the last change
	unsigned int axes_without_change = 0;
	for (unsigned int i = 0; axes_without_change < 3 && boxes.size() > 1; ++i) {
		// X, Z, Y
		const unsigned int axis = (i * 2) % 3;
		if (join_along_axis(boxes, axis)) {
			axes_without_change = 0;
		}
		++axes_without_change;
	}
}

// Which voxels of the area are full cubes
class CubeGrid {
public:
	CubeGrid(const Vector3i size) : _size(size), _cells(Vector3iUtil::get_volume_u64(size), 0) {}

	void set(const Vector3i position) {
		_cells[get_index(position)] = 1;
		++_count;
	}

	// Takes out boxes as large as possible. They grow along the axes in the given order.
	void merge(const std::array<unsigned int, 3> axes, StdVector<Box> &out_boxes) const {
		if (_count == 0) {
			return;
		}
		StdVector<uint8_t> cells = _cells;
		uint64_t remaining_count = _count;
		Vector3i position;
		for (position[axes[2]] = 0; position[axes[2]] < _size[axes[2]]; ++position[axes[2]]) {
			for (position[axes[1]] = 0; position[axes[1]] < _size[axes[1]]; ++position[axes[1]]) {
				for (position[axes[0]] = 0; position[axes[0]] < _size[axes[0]]; ++position[axes[0]]) {
					if (cells[get_index(position)] == 0) {
						continue;
					}
					Vector3i box_size(1, 1, 1);
					for (unsigned int i = 0; i < 3; ++i) {
						const unsigned int axis = axes[i];
						// The next layer of cells on that side
						Vector3i layer_position = position;
						Vector3i layer_size = box_size;
						layer_size[axis] = 1;
						while (position[axis] + box_size[axis] < _size[axis]) {
							layer_position[axis] = position[axis] + box_size[axis];
							if (!is_full(cells, layer_position, layer_size)) {
								break;
							}
							++box_size[axis];
						}
					}
					clear(cells, position, box_size);
					out_boxes.push_back(Box{ position * UNITS_PER_VOXEL, (position + box_size) * UNITS_PER_VOXEL });
					remaining_count -= Vector3iUtil::get_volume_u64(box_size);
					if (remaining_count == 0) {
						return;
					}
				}
			}
		}
	}

private:
	size_t get_index(const Vector3i position) const {
		return position.x + static_cast<size_t>(_size.x) * (position.y + static_cast<size_t>(_size.y) * position.z);
	}

	bool is_full(const StdVector<uint8_t> &cells, const Vector3i position, const Vector3i size) const {
		for (int z = 0; z < size.z; ++z) {
			for (int y = 0; y < size.y; ++y) {
				const size_t row = get_index(position + Vector3i(0, y, z));
				for (int x = 0; x < size.x; ++x) {
					if (cells[row + x] == 0) {
						return false;
					}
				}
			}
		}
		return true;
	}

	void clear(StdVector<uint8_t> &cells, const Vector3i position, const Vector3i size) const {
		for (int z = 0; z < size.z; ++z) {
			for (int y = 0; y < size.y; ++y) {
				const size_t row = get_index(position + Vector3i(0, y, z));
				std::fill_n(cells.begin() + row, size.x, static_cast<uint8_t>(0));
			}
		}
	}

	const Vector3i _size;
	StdVector<uint8_t> _cells;
	uint64_t _count = 0;
};

// Different orders are best for different shapes, such as walls and floors, and trying them is cheap
void merge_cubes(const CubeGrid &grid, StdVector<Box> &out_boxes) {
	static constexpr std::array<std::array<unsigned int, 3>, 3> ORDERS = { { { 0, 2, 1 }, { 1, 0, 2 }, { 2, 1, 0 } } };
	StdVector<Box> best_boxes;
	StdVector<Box> boxes;
	for (unsigned int i = 0; i < ORDERS.size(); ++i) {
		boxes.clear();
		grid.merge(ORDERS[i], boxes);
		if (i == 0 || boxes.size() < best_boxes.size()) {
			std::swap(boxes, best_boxes);
		}
		if (best_boxes.size() <= 1) {
			break;
		}
	}
	out_boxes.insert(out_boxes.end(), best_boxes.begin(), best_boxes.end());
}

// Collision boxes of a model, relative to the voxel. They don't overlap.
struct ModelBoxes {
	StdVector<Box> boxes;
	bool is_cube = false;
	// Boxes can overlap those of other voxels
	bool is_larger_than_voxel = false;
};

// False if nothing is left of the box
bool to_units(const AABB &aabb, Box &out_box) {
	// Keeps sums of coordinates within the range of integers
	constexpr double MAX_COORDINATE = 8192.0 * UNITS_PER_VOXEL;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const double min = static_cast<double>(aabb.position[axis]) * UNITS_PER_VOXEL;
		const double max = min + static_cast<double>(aabb.size[axis]) * UNITS_PER_VOXEL;
		if (!std::isfinite(min) || !std::isfinite(max)) {
			return false;
		}
		out_box.min[axis] = static_cast<int>(std::round(math::clamp(min, -MAX_COORDINATE, MAX_COORDINATE)));
		out_box.max[axis] = static_cast<int>(std::round(math::clamp(max, -MAX_COORDINATE, MAX_COORDINATE)));
		if (out_box.min[axis] >= out_box.max[axis]) {
			return false;
		}
	}
	return true;
}

ModelBoxes get_model_boxes(const blocky::BakedLibrary &library, const uint32_t model_id, const uint32_t mask) {
	ModelBoxes result;
	if (!library.has_model(model_id)) {
		return result;
	}
	const blocky::BakedModel &model = library.models[model_id];
	if ((model.box_collision_mask & mask) == 0) {
		return result;
	}
	for (const AABB &aabb : model.box_collision_aabbs) {
		Box box;
		if (to_units(aabb, box)) {
			add_without_overlaps(box, result.boxes);
		}
	}
	join(result.boxes);

	const Box cube{ Vector3i(), Vector3iUtil::create(UNITS_PER_VOXEL) };
	result.is_cube = result.boxes.size() == 1 && result.boxes[0] == cube;
	for (const Box &box : result.boxes) {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			if (box.min[axis] < cube.min[axis] || box.max[axis] > cube.max[axis]) {
				result.is_larger_than_voxel = true;
			}
		}
	}
	return result;
}

bool is_area_valid(const VoxelBuffer &voxels, const Box3i area) {
	// Larger areas would not fit into the coordinates of boxes
	return !area.is_empty() && Box3i(Vector3i(), voxels.get_size()).contains(area) && area.size.x <= 1024 &&
			area.size.y <= 1024 && area.size.z <= 1024;
}

} // namespace

void merge_blocky_voxels(
		const VoxelBuffer &voxels,
		const Box3i area,
		const blocky::BakedLibrary &library,
		const uint32_t collision_mask,
		StdVector<Box> &out_boxes
) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(is_area_valid(voxels, area));

	StdUnorderedMap<uint32_t, ModelBoxes> models;
	// Neighbor voxels are often the same. Pointers to items of the map remain valid when others are added.
	const ModelBoxes *model = nullptr;
	uint32_t model_id = 0;

	CubeGrid cubes(area.size);
	StdVector<Box> boxes;
	// Only these can overlap others
	StdVector<Box> large_boxes;

	Vector3i position;
	for (position.z = 0; position.z < area.size.z; ++position.z) {
		for (position.y = 0; position.y < area.size.y; ++position.y) {
			for (position.x = 0; position.x < area.size.x; ++position.x) {
				const uint32_t id =
						static_cast<uint32_t>(voxels.get_voxel(area.position + position, VoxelBuffer::CHANNEL_TYPE));
				if (model == nullptr || id != model_id) {
					model_id = id;
					auto it = models.find(id);
					if (it == models.end()) {
						it = models.insert({ id, get_model_boxes(library, id, collision_mask) }).first;
					}
					model = &it->second;
				}
				if (model->is_cube) {
					cubes.set(position);
					continue;
				}
				StdVector<Box> &destination = model->is_larger_than_voxel ? large_boxes : boxes;
				const Vector3i offset = position * UNITS_PER_VOXEL;
				for (const Box &box : model->boxes) {
					destination.push_back(Box{ box.min + offset, box.max + offset });
				}
			}
		}
	}

	const bool has_only_cubes = boxes.empty() && large_boxes.empty();
	merge_cubes(cubes, boxes);
	if (!has_only_cubes) {
		join(boxes);
		if (!large_boxes.empty()) {
			for (const Box &box : large_boxes) {
				add_without_overlaps(box, boxes);
			}
			join(boxes);
		}
	}
	out_boxes.insert(out_boxes.end(), boxes.begin(), boxes.end());
}

void merge_colored_cubes(const VoxelBuffer &voxels, const Box3i area, StdVector<Box> &out_boxes) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(is_area_valid(voxels, area));
	CubeGrid cubes(area.size);
	Vector3i position;
	for (position.z = 0; position.z < area.size.z; ++position.z) {
		for (position.y = 0; position.y < area.size.y; ++position.y) {
			for (position.x = 0; position.x < area.size.x; ++position.x) {
				if (voxels.get_voxel(area.position + position, VoxelBuffer::CHANNEL_COLOR) != 0) {
					cubes.set(position);
				}
			}
		}
	}
	merge_cubes(cubes, out_boxes);
}

} // namespace zylann::voxel::collision_box_merger
