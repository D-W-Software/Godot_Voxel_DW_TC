#include "voxel_path_result.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/conv.h"
#include "path_cost_conversion.h"

namespace zylann::voxel {

namespace {

AABB to_aabb(const Box3i &box) {
	return AABB(to_vec3(box.position), to_vec3(box.size));
}

} // namespace

void VoxelPathResult::set_result(const PathResult &result) {
	_status = static_cast<Status>(result.status);
	_cost = path_cost_to_double(result.cost);
	_visited_cell_count = static_cast<int>(result.visited_cell_count);
	_searched_box = to_aabb(result.searched_box);
	_path_box = to_aabb(result.path_box);

	StdVector<Vector3> points;
	StdVector<int32_t> actions;
	points.reserve(result.points.size());
	actions.reserve(result.points.size());
	const real_t half_size = result.column_count * static_cast<real_t>(0.5);
	for (const PathResult::Point &point : result.points) {
		const real_t height = static_cast<real_t>(point.cell.height) / PathVoxels::VOXEL_SIZE;
		points.push_back(to_vec3(point.cell.position) + Vector3(half_size, height, half_size));
		actions.push_back(static_cast<int32_t>(point.action) | (point.passes_closed ? FLAG_PASSES_CLOSED : 0));
	}
	zylann::godot::copy_to(_points, to_span_const(points));
	zylann::godot::copy_to(_actions, to_span_const(actions));
}

VoxelPathResult::Status VoxelPathResult::get_status() const {
	return _status;
}

bool VoxelPathResult::is_partial() const {
	return _status == STATUS_PARTIAL || _status == STATUS_LIMIT;
}

PackedVector3Array VoxelPathResult::get_points() const {
	return _points;
}

PackedInt32Array VoxelPathResult::get_actions() const {
	return _actions;
}

double VoxelPathResult::get_cost() const {
	return _cost;
}

int VoxelPathResult::get_visited_cell_count() const {
	return _visited_cell_count;
}

AABB VoxelPathResult::get_searched_box() const {
	return _searched_box;
}

AABB VoxelPathResult::get_path_box() const {
	return _path_box;
}

void VoxelPathResult::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_status"), &VoxelPathResult::get_status);
	ClassDB::bind_method(D_METHOD("is_partial"), &VoxelPathResult::is_partial);
	ClassDB::bind_method(D_METHOD("get_points"), &VoxelPathResult::get_points);
	ClassDB::bind_method(D_METHOD("get_actions"), &VoxelPathResult::get_actions);
	ClassDB::bind_method(D_METHOD("get_cost"), &VoxelPathResult::get_cost);
	ClassDB::bind_method(D_METHOD("get_visited_cell_count"), &VoxelPathResult::get_visited_cell_count);
	ClassDB::bind_method(D_METHOD("get_searched_box"), &VoxelPathResult::get_searched_box);
	ClassDB::bind_method(D_METHOD("get_path_box"), &VoxelPathResult::get_path_box);

	BIND_ENUM_CONSTANT(STATUS_FOUND);
	BIND_ENUM_CONSTANT(STATUS_PARTIAL);
	BIND_ENUM_CONSTANT(STATUS_LIMIT);
	BIND_ENUM_CONSTANT(STATUS_NO_START);
	BIND_ENUM_CONSTANT(STATUS_CANCELLED);

	BIND_ENUM_CONSTANT(ACTION_WALK);
	BIND_ENUM_CONSTANT(ACTION_STEP_UP);
	BIND_ENUM_CONSTANT(ACTION_DROP);
	BIND_ENUM_CONSTANT(ACTION_CLIMB);
	BIND_ENUM_CONSTANT(ACTION_SWIM);

	BIND_CONSTANT(ACTION_MASK);
	BIND_CONSTANT(FLAG_PASSES_CLOSED);
}

} // namespace zylann::voxel
