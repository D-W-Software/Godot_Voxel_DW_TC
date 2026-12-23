#ifndef VOXEL_INSTANCER_QUICK_RELOADING_CACHE_H
#define VOXEL_INSTANCER_QUICK_RELOADING_CACHE_H

#include "../../util/containers/std_unordered_map.h"
#include "../../util/math/vector3i.h"
#include "../../util/memory/memory.h"
#include "../../util/thread/mutex.h"
#include <cstdint>

namespace zylann::voxel {

struct InstanceBlockData;

// Temporarily stores chunks that just got unloaded and are about to be saved asynchronously.
// If chunks need to be loaded again before saving has completed or even started, they will be picked from this cache
// instead. Without this, chunks could be reloaded before getting saved, leading to loss of data. As confusing as it
// sounds, this can happen because saving and loading is multi-threaded.
// Chunks that could not be saved also stay here.
struct InstancerQuickReloadingCache {
	struct Chunk {
		UniquePtr<InstanceBlockData> data;
		// Version given to the saving task. The chunk must stay here until this one is saved, not an older one.
		uint64_t version = 0;
	};
	StdUnorderedMap<Vector3i, Chunk> map;
	Mutex mutex;
};

} // namespace zylann::voxel

#endif // VOXEL_INSTANCER_QUICK_RELOADING_CACHE_H
