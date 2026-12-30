#ifndef VOXEL_PATHFINDER_H
#define VOXEL_PATHFINDER_H

#include "../../util/godot/classes/node.h"
#include "../../util/godot/object_weak_ref.h"
#include "../../util/memory/memory.h"
#include "../../util/thread/mutex.h"
#include "../fixed_lod/voxel_terrain.h"
#include "path_search.h"
#include "path_voxels_cache.h"
#include "voxel_path_agent.h"
#include "voxel_path_result.h"
#include "voxel_path_table.h"

namespace zylann::voxel {

// Searches ways through a terrain
class VoxelPathfinder : public Node {
	GDCLASS(VoxelPathfinder, Node)
public:
	void set_terrain(VoxelTerrain *terrain);
	// Null if it was freed
	VoxelTerrain *get_terrain() const;

	void set_table(Ref<VoxelPathTable> table);
	Ref<VoxelPathTable> get_table() const;

	// Searches in the calling thread. Never returns null. If there is no way to search, prints an error and returns a
	// result with `STATUS_CANCELLED`.
	// Can be called by several threads at once, and by a generator that runs because of a search, as long as the
	// terrain and the table of this node don't change.
	Ref<VoxelPathResult> find_path(const Vector3 from, const Vector3 to, Ref<VoxelPathAgent> agent);

private:
	// `Variant`, because converting a freed object to a pointer can crash in extensions
	void _b_set_terrain(const Variant &p_terrain);
	Object *_b_get_terrain() const;

	static void _bind_methods();

	zylann::godot::ObjectWeakRef<VoxelTerrain> _terrain;
	Ref<VoxelPathTable> _table;
	PathVoxelsCache _path_voxels_cache;

	// Kept for the next search, because of its buffers. Null while a search uses it.
	UniquePtr<PathSearch> _idle_search;
	BinaryMutex _idle_search_mutex;
};

} // namespace zylann::voxel

#endif // VOXEL_PATHFINDER_H
