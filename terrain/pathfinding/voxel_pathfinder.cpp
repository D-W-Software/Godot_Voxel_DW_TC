#include "voxel_pathfinder.h"
#include "../../util/errors.h"
#include "../../util/profiling.h"
#include <limits>
#include <utility>

namespace zylann::voxel {

void VoxelPathfinder::set_terrain(VoxelTerrain *terrain) {
	_terrain.set(terrain);
}

VoxelTerrain *VoxelPathfinder::get_terrain() const {
	return _terrain.get();
}

void VoxelPathfinder::set_table(Ref<VoxelPathTable> table) {
	_table = table;
}

Ref<VoxelPathTable> VoxelPathfinder::get_table() const {
	return _table;
}

Ref<VoxelPathResult> VoxelPathfinder::find_path(const Vector3 from, const Vector3 to, Ref<VoxelPathAgent> agent) {
	ZN_PROFILE_SCOPE();
	Ref<VoxelPathResult> path_result;
	path_result.instantiate();

	const VoxelTerrain *terrain = get_terrain();
	ERR_FAIL_COND_V_MSG(terrain == nullptr, path_result, "Can't search a path without a terrain");
	ERR_FAIL_COND_V_MSG(agent.is_null(), path_result, "Can't search a path without an agent");
	ERR_FAIL_COND_V_MSG(
			!from.is_finite() || !to.is_finite(),
			path_result,
			"Can't search a path from or to a position that is not finite"
	);
	const Ref<VoxelMesher> mesher = terrain->get_mesher();
	ERR_FAIL_COND_V_MSG(mesher.is_null(), path_result, "Can't search a path in a terrain without a mesher");

	std::shared_ptr<const PathTableSettings> table_settings;
	if (_table.is_valid()) {
		table_settings = _table->get_shared_settings();
	}
	std::shared_ptr<const PathVoxels> path_voxels = _path_voxels_cache.get(mesher.ptr(), std::move(table_settings));
	if (path_voxels == nullptr) {
		// It printed an error
		return path_result;
	}
	// Kept alive while searching
	const std::shared_ptr<const VoxelData> voxel_data = terrain->get_storage_shared();
	const std::shared_ptr<const PathSearchSettings> settings = agent->get_shared_settings();

	UniquePtr<PathSearch> search;
	{
		MutexLock mlock(_idle_search_mutex);
		search = std::move(_idle_search);
	}
	if (search == nullptr) {
		search = make_unique_instance<PathSearch>();
	}

	search->start(*voxel_data, std::move(path_voxels), *settings, from, to);
	search->run(std::numeric_limits<unsigned int>::max());
	path_result->set_result(search->get_result());

	{
		MutexLock mlock(_idle_search_mutex);
		_idle_search = std::move(search);
	}
	return path_result;
}

void VoxelPathfinder::_b_set_terrain(const Variant &p_terrain) {
	Object *object = p_terrain.get_validated_object();
	VoxelTerrain *terrain = Object::cast_to<VoxelTerrain>(object);
	ERR_FAIL_COND_MSG(object != nullptr && terrain == nullptr, "VoxelPathfinder only supports VoxelTerrain");
	set_terrain(terrain);
}

Object *VoxelPathfinder::_b_get_terrain() const {
	return get_terrain();
}

void VoxelPathfinder::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_terrain", "terrain"), &VoxelPathfinder::_b_set_terrain);
	ClassDB::bind_method(D_METHOD("get_terrain"), &VoxelPathfinder::_b_get_terrain);

	ClassDB::bind_method(D_METHOD("set_table", "table"), &VoxelPathfinder::set_table);
	ClassDB::bind_method(D_METHOD("get_table"), &VoxelPathfinder::get_table);

	ClassDB::bind_method(D_METHOD("find_path", "from", "to", "agent"), &VoxelPathfinder::find_path);

	ADD_PROPERTY(
			PropertyInfo(
					Variant::OBJECT,
					"terrain",
					PROPERTY_HINT_NODE_TYPE,
					VoxelTerrain::get_class_static(),
					PROPERTY_USAGE_DEFAULT,
					VoxelTerrain::get_class_static()
			),
			"set_terrain",
			"get_terrain"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::OBJECT, "table", PROPERTY_HINT_RESOURCE_TYPE, VoxelPathTable::get_class_static()),
			"set_table",
			"get_table"
	);
}

} // namespace zylann::voxel
