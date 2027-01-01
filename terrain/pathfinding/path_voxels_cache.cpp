#include "path_voxels_cache.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../util/thread/rw_lock.h"
#include <utility>

namespace zylann::voxel {

std::shared_ptr<const PathVoxels> PathVoxelsCache::get(
		const VoxelMesher *mesher,
		std::shared_ptr<const PathTableSettings> settings
) {
	ZN_ASSERT_RETURN_V_MSG(
			mesher != nullptr, nullptr, "Can't tell what voxels mean for path searches without a mesher"
	);

	const VoxelMesherBlocky *mesher_blocky = Object::cast_to<VoxelMesherBlocky>(mesher);
	if (mesher_blocky == nullptr) {
		ZN_ASSERT_RETURN_V_MSG(
				Object::cast_to<VoxelMesherCubes>(mesher) != nullptr,
				nullptr,
				"Path searches only support VoxelMesherBlocky and VoxelMesherCubes"
		);
		MutexLock mlock(_mutex);
		if (_path_voxels == nullptr || _library_instance_id != 0) {
			_path_voxels = build_path_voxels_of_cubes();
			_library_instance_id = 0;
			_bake_id = 0;
			_settings = nullptr;
		}
		return _path_voxels;
	}

	// Holding this reference also keeps the lock of the library valid
	const Ref<VoxelBlockyLibraryBase> library = mesher_blocky->get_library();
	ZN_ASSERT_RETURN_V_MSG(library.is_valid(), nullptr, "VoxelMesherBlocky has no library assigned");
	const uint64_t library_instance_id = static_cast<uint64_t>(library->get_instance_id());

	// Other threads that need the same data wait until it is there, instead of building it too
	MutexLock mlock(_mutex);
	RWLockRead rlock(library->get_baked_data_rw_lock());
	const blocky::BakedLibrary &baked_data = library->get_baked_data();

	if (_path_voxels == nullptr || _library_instance_id != library_instance_id || _bake_id != baked_data.bake_id ||
		_settings != settings) {
		_path_voxels = build_path_voxels(baked_data, settings != nullptr ? *settings : PathTableSettings());
		_library_instance_id = library_instance_id;
		_bake_id = baked_data.bake_id;
		_settings = std::move(settings);
	}
	return _path_voxels;
}

} // namespace zylann::voxel
