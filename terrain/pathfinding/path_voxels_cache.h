#ifndef VOXEL_PATH_VOXELS_CACHE_H
#define VOXEL_PATH_VOXELS_CACHE_H

#include "../../util/thread/mutex.h"
#include "path_voxels.h"

namespace zylann::voxel {

class VoxelMesher;

// Builds `PathVoxels` when they are needed, and keeps the last ones. Can be used by several threads at the same time.
class PathVoxelsCache {
public:
	// Gets what voxels mean at the moment, with settings from `VoxelPathTable::get_shared_settings`, or null to use the
	// default ones. Builds it in the calling thread if the library was baked, or if something else was changed or
	// replaced since the last call. What was returned before stays as it is.
	// Prints an error and returns null if the mesher is null, has no library, or has no collision boxes.
	//
	// Waits while the library is baked. Don't call it while holding the lock of a library or of voxels.
	std::shared_ptr<const PathVoxels> get(const VoxelMesher *mesher, std::shared_ptr<const PathTableSettings> settings);

private:
	// Always locked before the library, which is never locked for writing by code that uses this cache
	BinaryMutex _mutex;

	// What `_path_voxels` were built from. Settings are kept alive, so other ones can't have the same address.
	std::shared_ptr<const PathTableSettings> _settings;
	// Not a reference, so that libraries are freed when nothing else uses them. 0 for cubes.
	uint64_t _library_instance_id = 0;
	uint32_t _bake_id = 0;

	std::shared_ptr<const PathVoxels> _path_voxels;
};

} // namespace zylann::voxel

#endif // VOXEL_PATH_VOXELS_CACHE_H
