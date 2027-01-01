#ifndef VOXEL_LOAD_INSTANCE_BLOCK_TASK_H
#define VOXEL_LOAD_INSTANCE_BLOCK_TASK_H

#include "../../constants/voxel_constants.h"
#include "../../generators/voxel_generator.h"
#include "../../streams/voxel_stream.h"
#include "../../util/godot/core/array.h"
#include "../../util/math/vector3i.h"
#include "../../util/tasks/threaded_task.h"
#include "instancer_task_output_queue.h"
#include "kept_instance_layer.h"
#include "up_mode.h"
#include "voxel_instance_library.h"
#include <cstdint>
#include <memory>

namespace zylann::voxel {

struct InstancerQuickReloadingCache;

// Loads all instances of all layers of a specific LOD in a specific chunk
class LoadInstanceChunkTask : public IThreadedTask {
public:
	LoadInstanceChunkTask(
			std::shared_ptr<InstancerTaskOutputQueue> output_queue,
			Ref<VoxelStream> stream,
			Ref<VoxelGenerator> voxel_generator,
			std::shared_ptr<InstancerQuickReloadingCache> quick_reload_cache,
			Ref<VoxelInstanceLibrary> library,
			Array mesh_arrays,
			const int32_t vertex_range_end,
			const int32_t index_range_end,
			const Vector3i grid_position,
			const uint8_t lod_index,
			const uint8_t instance_block_size,
			const uint8_t data_block_size,
			const UpMode up_mode,
			const uint32_t load_id,
			StdVector<uint16_t> &&pending_layer_ids,
			const uint8_t octants_in_bounds = 0xff,
			StdVector<KeptInstanceLayer> &&kept_layers = StdVector<KeptInstanceLayer>()
	);

	const char *get_debug_name() const override {
		return "LoadInstanceChunk";
	}

	void run(ThreadedTaskContext &ctx) override;

	// Fork patch: before other loads, as with the default priority, but not before saves that a tracker waits for
	TaskPriority get_priority() override {
		return TaskPriority(
				TaskPriority::BAND_MAX,
				TaskPriority::BAND_MAX,
				TaskPriority::BAND_MAX,
				constants::TASK_PRIORITY_BAND3_DEFAULT
		);
	}

private:
	std::shared_ptr<InstancerTaskOutputQueue> _output_queue;
	Ref<VoxelStream> _stream;
	Ref<VoxelGenerator> _voxel_generator;
	std::shared_ptr<InstancerQuickReloadingCache> _quick_reload_cache;
	Ref<VoxelInstanceLibrary> _library;
	Array _mesh_arrays;
	const int32_t _vertex_range_end;
	const int32_t _index_range_end;
	Vector3i _render_grid_position;
	uint8_t _lod_index;
	uint8_t _instance_block_size;
	uint8_t _data_block_size;
	UpMode _up_mode;
	uint32_t _load_id;
	// Layers with a block that waits for this task. Each must get a result, even if there is nothing to load. Others
	// must not, they can have a block that was edited since it was loaded.
	StdVector<uint16_t> _pending_layer_ids;
	// Data blocks that can have instances, one bit each. Nothing is loaded or generated in others.
	uint8_t _octants_in_bounds;
	// Used instead of what the stream has or the generator would make
	StdVector<KeptInstanceLayer> _kept_layers;
};

} // namespace zylann::voxel

#endif // VOXEL_LOAD_INSTANCE_BLOCK_TASK_H
