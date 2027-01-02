#ifndef VOXEL_VOLUME_MESH_TASK_H
#define VOXEL_VOLUME_MESH_TASK_H

#include "../../engine/priority_dependency.h"
#include "../../meshers/voxel_mesher.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/mesh.h"
#include "../../util/godot/object_weak_ref.h"
#include "../../util/math/vector3i.h"
#include "../../util/tasks/threaded_task.h"
#include <atomic>
#include <memory>

namespace zylann::voxel {

class VoxelData;
class VoxelVolume;

// Meshes of a `VoxelVolume` that are built at the same time and appear in the same frame.
// Tasks share it with the volume, so they never access a volume that could have been freed. Except for `cancelled`, it
// is only used from the main thread.
struct VolumeMeshBatch {
	struct Result {
		Vector3i chunk_position;
		// False until the mesh is there. It remains false if the task was cancelled or lost.
		bool is_built = false;
		// Null if nothing is visible in the chunk
		Ref<Mesh> mesh;
		Ref<Mesh> shadow_occluder_mesh;
		// Indexed by mesh surface
		StdVector<uint16_t> material_indices;
	};

	StdVector<Result> results;
	// How many results can still change
	unsigned int pending_count = 0;
	// Voxels were copied before any task started, so the meshes match each other whatever is edited meanwhile
	bool has_copied_voxels = false;
	// Which bake of the library material indices are from
	uint32_t library_bake_id = 0;
	// Tasks that have not started yet don't need to run
	std::atomic_bool cancelled = { false };
	zylann::godot::ObjectWeakRef<VoxelVolume> volume;
};

// Builds the mesh of one chunk of a `VoxelVolume`. Unlike with `MeshBlockTask`, chunks can be smaller than the blocks
// of the storage, and no viewer is needed.
class VolumeMeshTask : public IThreadedTask {
public:
	VolumeMeshTask(
			std::shared_ptr<VolumeMeshBatch> batch,
			const unsigned int result_index,
			std::shared_ptr<VoxelData> data,
			Ref<VoxelMesher> mesher,
			const int chunk_size,
			const PriorityDependency &priority_dependency
	);
	// Counts the result as done. Tasks can be deleted without `apply_result`, for example when the last terrain is
	// removed (see `VoxelEngine::remove_volume`).
	~VolumeMeshTask();

	// Can be called before the task is scheduled. Otherwise, it happens in the thread of the task.
	void copy_voxels();

	const char *get_debug_name() const override {
		return "VolumeMesh";
	}
	void run(ThreadedTaskContext &ctx) override;
	TaskPriority get_priority() override;
	bool is_cancelled() override;
	void apply_result() override;

private:
	// Null once another task takes over
	std::shared_ptr<VolumeMeshBatch> _batch;
	const unsigned int _result_index;
	std::shared_ptr<VoxelData> _data;
	Ref<VoxelMesher> _mesher;
	const Vector3i _chunk_position;
	const int _chunk_size;
	PriorityDependency _priority_dependency;

	VoxelBuffer _voxels;
	VoxelMesher::Output _output;
	VolumeMeshBatch::Result _result;
	bool _has_copied_voxels = false;
	bool _has_run = false;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_MESH_TASK_H
