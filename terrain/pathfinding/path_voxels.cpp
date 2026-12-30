#include "path_voxels.h"
#include "../../meshers/blocky/blocky_baked_library.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/memory/memory.h"
#include "../../util/profiling.h"
#include <cmath>

namespace zylann::voxel {

namespace {

inline uint16_t to_path_coordinate(const double x) {
	return static_cast<uint16_t>(std::floor(math::clamp(x, 0.0, 1.0) * PathVoxels::VOXEL_SIZE + 0.5));
}

// Cuts a box off at the voxel, along one axis. Returns false if nothing of it is in the voxel.
bool convert_range(const double begin, const double size, uint16_t &out_min, uint16_t &out_max) {
	const double end = begin + size;
	// Conditions are never true with NaN
	const bool is_valid = size >= 0 && end >= 0 && begin <= 1;
	if (!is_valid) {
		return false;
	}
	if (size > 0 && (end <= 0 || begin >= 1)) {
		return false;
	}
	out_min = to_path_coordinate(begin);
	out_max = to_path_coordinate(end);
	if (out_min == out_max) {
		// Flat boxes stop `VoxelBoxMover` too, but they could be missed when comparing whole numbers
		if (out_max < PathVoxels::VOXEL_SIZE) {
			++out_max;
		} else {
			--out_min;
		}
	}
	return true;
}

bool convert_box(const AABB &aabb, PathVoxels::Box &out_box) {
	for (unsigned int axis = 0; axis < 3; ++axis) {
		if (!convert_range(aabb.position[axis], aabb.size[axis], out_box.min[axis], out_box.max[axis])) {
			return false;
		}
	}
	return true;
}

inline bool is_slab(const PathVoxels::Box &box) {
	return box.min[0] == 0 && box.min[1] == 0 && box.min[2] == 0 && box.max[0] == PathVoxels::VOXEL_SIZE &&
			box.max[2] == PathVoxels::VOXEL_SIZE;
}

void set_slab(PathVoxels::Voxel &voxel, const uint16_t height) {
	voxel.shape = PathVoxels::SHAPE_SLAB;
	voxel.top = height;
}

// Leaves the shape empty if no box is in the voxel
void add_boxes(PathVoxels &path_voxels, PathVoxels::Voxel &voxel, const StdVector<AABB> &aabbs) {
	StdVector<PathVoxels::Box> &boxes = path_voxels.boxes;
	const size_t first_box = boxes.size();
	uint16_t top = 0;
	uint16_t slab_height = 0;

	for (const AABB &aabb : aabbs) {
		PathVoxels::Box box;
		if (!convert_box(aabb, box)) {
			continue;
		}
		top = math::max(top, box.max[1]);
		if (is_slab(box)) {
			slab_height = math::max(slab_height, box.max[1]);
		}
		boxes.push_back(box);
	}

	if (top == 0) {
		return;
	}
	const size_t box_count = boxes.size() - first_box;
	const bool has_too_many_boxes = box_count > std::numeric_limits<uint16_t>::max();
	if (has_too_many_boxes) {
		ZN_PRINT_ERROR("A model has too many collision boxes for path searches, they use a full cube instead");
	}
	if (slab_height == top || has_too_many_boxes) {
		// The slab contains all other boxes
		boxes.resize(first_box);
		set_slab(voxel, slab_height);
		if (has_too_many_boxes) {
			set_slab(voxel, PathVoxels::VOXEL_SIZE);
		}
		return;
	}
	voxel.shape = PathVoxels::SHAPE_BOXES;
	voxel.top = top;
	voxel.first_box = static_cast<uint32_t>(first_box);
	voxel.box_count = static_cast<uint16_t>(box_count);
}

void update_summary(PathVoxels &path_voxels) {
	for (FixedArray<uint32_t, PathVoxels::GROUP_COUNT> &costs : path_voxels.lowest_costs) {
		fill(costs, PathVoxels::NO_COST);
	}
	path_voxels.has_nearby_costs = false;

	const auto add_voxel = [&path_voxels](const PathVoxels::Voxel &voxel) {
		uint32_t &lowest_cost = path_voxels.lowest_costs[voxel.kind][voxel.group];
		lowest_cost = math::min(lowest_cost, voxel.cost);
		path_voxels.has_nearby_costs = path_voxels.has_nearby_costs || voxel.nearby_cost > 0;
	};
	for (const PathVoxels::Voxel &voxel : path_voxels.voxels) {
		add_voxel(voxel);
	}
	add_voxel(path_voxels.other_voxels);
}

} // namespace

std::shared_ptr<const PathVoxels> build_path_voxels(
		const blocky::BakedLibrary &library,
		const PathTableSettings &settings
) {
	ZN_PROFILE_SCOPE();

	std::shared_ptr<PathVoxels> path_voxels = make_shared_instance<PathVoxels>();
	path_voxels->channel = VoxelBuffer::CHANNEL_TYPE;
	path_voxels->voxels.resize(math::max(library.models.size(), settings.voxels.size()));

	for (size_t id = 0; id < path_voxels->voxels.size(); ++id) {
		const PathTableSettings::Voxel config =
				id < settings.voxels.size() ? settings.voxels[id] : PathTableSettings::Voxel();
		const blocky::BakedModel *model = id < library.models.size() ? &library.models[id] : nullptr;

		PathVoxels::Voxel &voxel = path_voxels->voxels[id];
		voxel.group = config.group;
		voxel.cost = config.cost;
		voxel.nearby_cost = config.nearby_cost;
		voxel.kind = config.kind;

		switch (config.kind) {
			case PathVoxels::KIND_OPEN:
				continue;
			case PathVoxels::KIND_CLOSED:
			case PathVoxels::KIND_FORBIDDEN:
				set_slab(voxel, PathVoxels::VOXEL_SIZE);
				continue;
			default:
				break;
		}

		if (model != nullptr && (model->box_collision_mask & settings.collision_mask) != 0) {
			add_boxes(*path_voxels, voxel, model->box_collision_aabbs);
		}

		if (config.kind == PathVoxels::KIND_AUTO) {
			if (voxel.shape != PathVoxels::SHAPE_EMPTY) {
				voxel.kind = PathVoxels::KIND_SOLID;
			} else if (model != nullptr && model->fluid_index != blocky::NULL_FLUID_INDEX) {
				voxel.kind = PathVoxels::KIND_LIQUID;
			} else {
				voxel.kind = PathVoxels::KIND_OPEN;
			}
		} else if (config.kind == PathVoxels::KIND_SOLID && voxel.shape == PathVoxels::SHAPE_EMPTY) {
			set_slab(voxel, PathVoxels::VOXEL_SIZE);
		}
	}

	update_summary(*path_voxels);
	return path_voxels;
}

std::shared_ptr<const PathVoxels> build_path_voxels_of_cubes() {
	std::shared_ptr<PathVoxels> path_voxels = make_shared_instance<PathVoxels>();
	path_voxels->channel = VoxelBuffer::CHANNEL_COLOR;
	// Color 0 is air
	path_voxels->voxels.resize(1);
	path_voxels->other_voxels.kind = PathVoxels::KIND_SOLID;
	set_slab(path_voxels->other_voxels, PathVoxels::VOXEL_SIZE);
	update_summary(*path_voxels);
	return path_voxels;
}

} // namespace zylann::voxel
