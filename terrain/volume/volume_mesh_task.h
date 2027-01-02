#ifndef VOXEL_VOLUME_MESH_TASK_H
#define VOXEL_VOLUME_MESH_TASK_H

#include "../../engine/priority_dependency.h"
#include "../../meshers/voxel_mesher.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/mesh.h"
#include "../../util/godot/core/aabb.h"
#include "../../util/godot/object_weak_ref.h"
#include "../../util/math/vector3i.h"
#include "../../util/tasks/threaded_task.h"
#include <atomic>
#include <memory>

namespace zylann::voxel {

class VoxelData;
class VoxelVolume;

// What can be built for a chunk, as flags
enum VolumeChunkParts : uint8_t {
	VOLUME_CHUNK_PARTS_NONE = 0,
	VOLUME_CHUNK_PARTS_MESH = 1,
	// Boxes for the body of the volume
	VOLUME_CHUNK_PARTS_SHAPES = 2,
	VOLUME_CHUNK_PARTS_ALL = VOLUME_CHUNK_PARTS_MESH | VOLUME_CHUNK_PARTS_SHAPES
};

// Meshes and shapes of a `VoxelVolume` that are built at the same time and appear in the same frame.
// Tasks share it with the volume, so they never access a volume that could have been freed. Except for `cancelled`, it
// is only used from the main thread.
struct VolumeMeshBatch {
	struct Result {
		Vector3i chunk_position;
		// Which parts this result is about. A batch can have two results of the same chunk, with different parts.
		uint8_t parts = VOLUME_CHUNK_PARTS_NONE;
		// False until all parts are there. It remains false if the task was cancelled or lost.
		bool is_built = false;
		// In voxels of the volume. They don't overlap.
		StdVector<AABB> collision_boxes;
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

// Builds the mesh, the shapes or both of one chunk of a `VoxelVolume`. Unlike with `MeshBlockTask`, chunks can be
// smaller than the blocks of the storage, and no viewer is needed.
class VolumeMeshTask : public IThreadedTask {
public:
	VolumeMeshTask(
			std::shared_ptr<VolumeMeshBatch> batch,
			const unsigned int result_index,
			std::shared_ptr<VoxelData> data,
			Ref<VoxelMesher> mesher,
			const int chunk_size,
			const uint32_t collision_voxel_mask,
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
	void build_collision_boxes();

	// Null once another task takes over
	std::shared_ptr<VolumeMeshBatch> _batch;
	const unsigned int _result_index;
	std::shared_ptr<VoxelData> _data;
	Ref<VoxelMesher> _mesher;
	const Vector3i _chunk_position;
	const int _chunk_size;
	const uint8_t _parts;
	const uint32_t _collision_voxel_mask;
	PriorityDependency _priority_dependency;

	VoxelBuffer _voxels;
	// How many voxels around the chunk are in the buffer, before it along each axis. Only meshes need them.
	int _min_padding = 0;
	VoxelMesher::Output _output;
	VolumeMeshBatch::Result _result;
	bool _has_copied_voxels = false;
	bool _has_run = false;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_MESH_TASK_H
