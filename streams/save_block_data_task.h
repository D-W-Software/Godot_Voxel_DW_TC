#ifndef SAVE_BLOCK_DATA_TASK_H
#define SAVE_BLOCK_DATA_TASK_H

#include "../engine/ids.h"
#include "../engine/streaming_dependency.h"
#include "../util/memory/memory.h"
#include "../util/tasks/threaded_task.h"

namespace zylann {

class AsyncDependencyTracker;

namespace voxel {

#ifdef VOXEL_ENABLE_INSTANCER
// Adds the layers that only the stream has, see `InstanceBlockData::keep_other_layers`. Returns false if they could not
// be loaded.
bool load_instance_layers_to_keep(VoxelStream &stream, Vector3i block_pos, uint8_t lod, InstanceBlockData &data);
#endif

class SaveBlockDataTask : public IThreadedTask {
public:
	// For saving voxels only.
	// Several saves of the same block can be pending, and they may not run in the order they were scheduled. An older
	// one does not overwrite a newer one, see `BlockSaveTracker`. Newer means that this constructor was called later.
	// Output of a generator never overwrites a block that is already in the stream, and failing to save it is not
	// reported as a failure of the terrain, because it can be generated again.
	SaveBlockDataTask(
			VolumeID p_volume_id,
			Vector3i p_block_pos,
			uint8_t p_lod,
			std::shared_ptr<VoxelBuffer> p_voxels,
			std::shared_ptr<StreamingDependency> p_stream_dependency,
			std::shared_ptr<AsyncDependencyTracker> p_tracker,
			bool flush_on_last_tracked_task,
			bool p_is_generator_output = false
	);

#ifdef VOXEL_ENABLE_INSTANCER
	// For saving instances only
	SaveBlockDataTask(
			VolumeID p_volume_id,
			Vector3i p_block_pos,
			uint8_t p_lod,
			UniquePtr<InstanceBlockData> p_instances,
			std::shared_ptr<StreamingDependency> p_stream_dependency,
			std::shared_ptr<AsyncDependencyTracker> p_tracker,
			bool flush_on_last_tracked_task
	);
#endif

	~SaveBlockDataTask();

	const char *get_debug_name() const override {
		return "SaveBlockData";
	}

	void run(ThreadedTaskContext &ctx) override;
	TaskPriority get_priority() override;
	bool is_cancelled() override;
	void apply_result() override;

	// Identifies this save, and is returned with the result. It is 0 for the output of a generator.
	uint64_t get_save_id() const {
		return _save_id;
	}

	static int debug_get_running_count();

private:
	bool should_write(VoxelStream &stream);

	std::shared_ptr<VoxelBuffer> _voxels;
#ifdef VOXEL_ENABLE_INSTANCER
	UniquePtr<InstanceBlockData> _instances;
#endif
	Vector3i _position; // In data blocks of the specified lod
	VolumeID _volume_id;
	uint8_t _lod;
	bool _has_run = false;
	bool _save_instances = false;
	bool _save_voxels = false;
	bool _flush_on_last_tracked_task = false;
	bool _save_failed = false;
	bool _is_generator_output = false;
	// Given by `BlockSaveTracker`
	uint64_t _save_id = 0;
	std::shared_ptr<StreamingDependency> _stream_dependency;
	// Optional tracking, can be null
	std::shared_ptr<AsyncDependencyTracker> _tracker;
};

} // namespace voxel
} // namespace zylann

#endif // SAVE_BLOCK_DATA_TASK_H
