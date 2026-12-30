#ifndef VOXEL_PATHFINDER_H
#define VOXEL_PATHFINDER_H

#include "../../util/godot/classes/node.h"
#include "../../util/godot/object_weak_ref.h"
#include "../../util/memory/memory.h"
#include "../../util/thread/mutex.h"
#include "../fixed_lod/voxel_terrain.h"
#include "path_search.h"
#include "path_search_queue.h"
#include "path_voxels_cache.h"
#include "voxel_path_agent.h"
#include "voxel_path_result.h"
#include "voxel_path_table.h"
#include <cstdint>
#include <memory>

namespace zylann::voxel {

// Searches ways through a terrain
class VoxelPathfinder : public Node {
	GDCLASS(VoxelPathfinder, Node)
public:
	static constexpr int DEFAULT_MAX_RESULTS_PER_FRAME = 8;

	~VoxelPathfinder();

	void set_terrain(VoxelTerrain *terrain);
	// Null if it was freed
	VoxelTerrain *get_terrain() const;

	void set_table(Ref<VoxelPathTable> table);
	Ref<VoxelPathTable> get_table() const;

	// Searches in the calling thread. Never returns null. If there is no way to search, prints an error and returns a
	// result with `STATUS_CANCELLED`.
	// Can be called by several threads at once, also from a generator, as long as the terrain and the table of this
	// node don't change.
	Ref<VoxelPathResult> find_path(const Vector3 from, const Vector3 to, Ref<VoxelPathAgent> agent);

	// Requests are searched in threads of `VoxelEngine`. Results are sent with a signal while this node is processed.
	// All functions about them must be called by the main thread.

	// Returns the ID of the request. If there is no way to search, prints an error and returns 0.
	int64_t request_path(const Vector3 from, const Vector3 to, Ref<VoxelPathAgent> agent, const int64_t priority);
	// The signal will not be sent. Returns false if there is no such request, or if its signal was sent already.
	bool cancel_request(const int64_t id);
	void cancel_all_requests();
	// Requests of which the signal was not sent yet
	int get_pending_request_count() const;

	// 0 for no limit
	void set_max_results_per_frame(const int count);
	int get_max_results_per_frame() const;

	// 0 for half of the threads of `VoxelEngine`
	void set_max_threads(const int count);
	int get_max_threads() const;

protected:
	void _notification(int p_what);

private:
	// Gets everything a search needs, except the dependency. Prints an error and returns null if something is missing.
	UniquePtr<PathRequest> make_request(const Vector3 from, const Vector3 to, const Ref<VoxelPathAgent> &agent);
	unsigned int get_max_task_count() const;
	void end_outdated_requests();
	void begin_tasks();
	void send_results();
	void drop_queue();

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

	std::shared_ptr<PathSearchQueue> _queue = make_shared_instance<PathSearchQueue>();
	// That of all requests in the queue which did not end because of it. Null if there was no request yet.
	std::shared_ptr<const StreamingDependency> _dependency;
	int64_t _last_request_id = 0;
	int _max_results_per_frame = DEFAULT_MAX_RESULTS_PER_FRAME;
	int _max_threads = 0;
};

} // namespace zylann::voxel

#endif // VOXEL_PATHFINDER_H
