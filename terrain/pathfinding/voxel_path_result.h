#ifndef VOXEL_PATH_RESULT_H
#define VOXEL_PATH_RESULT_H

#include "../../util/godot/classes/ref_counted.h"
#include "../../util/godot/core/aabb.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "path_search.h"
#include <cstdint>

namespace zylann::voxel {

// Gives the result of a path search to scripts. Positions are in the space of the terrain, in voxels.
class VoxelPathResult : public RefCounted {
	GDCLASS(VoxelPathResult, RefCounted)
public:
	enum Status { //
		STATUS_FOUND = PathResult::STATUS_FOUND,
		STATUS_PARTIAL = PathResult::STATUS_PARTIAL,
		STATUS_LIMIT = PathResult::STATUS_LIMIT,
		STATUS_NO_START = PathResult::STATUS_NO_START,
		STATUS_CANCELLED = PathResult::STATUS_CANCELLED
	};

	enum Action { //
		ACTION_WALK = PathStep::ACTION_WALK,
		ACTION_STEP_UP = PathStep::ACTION_STEP_UP,
		ACTION_DROP = PathStep::ACTION_DROP,
		ACTION_CLIMB = PathStep::ACTION_CLIMB,
		ACTION_SWIM = PathStep::ACTION_SWIM
	};

	// Actions have the lowest bits, and flags are added to them
	static constexpr int ACTION_MASK = 15;
	static constexpr int FLAG_PASSES_CLOSED = 16;

	// Only before scripts can see this object
	void set_result(const PathResult &result);

	Status get_status() const;
	bool is_partial() const;
	PackedVector3Array get_points() const;
	PackedInt32Array get_actions() const;
	double get_cost() const;
	int get_visited_cell_count() const;
	AABB get_searched_box() const;
	AABB get_path_box() const;

private:
	static void _bind_methods();

	Status _status = STATUS_CANCELLED;
	PackedVector3Array _points;
	PackedInt32Array _actions;
	double _cost = 0;
	int _visited_cell_count = 0;
	AABB _searched_box;
	AABB _path_box;
};

} // namespace zylann::voxel

VARIANT_ENUM_CAST(zylann::voxel::VoxelPathResult::Status)
VARIANT_ENUM_CAST(zylann::voxel::VoxelPathResult::Action)

#endif // VOXEL_PATH_RESULT_H
