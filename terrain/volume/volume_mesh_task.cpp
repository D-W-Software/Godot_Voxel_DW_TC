#include "volume_mesh_task.h"
#include "../../constants/voxel_constants.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/mesh_block_task.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../util/profiling.h"
#include "../../util/tasks/time_spread_task_runner.h"
#include "voxel_volume.h"

namespace zylann::voxel {

namespace {

void build_mesh_resources(const VoxelMesher::Output &output, VolumeMeshBatch::Result &result) {
	result.mesh =
			build_mesh(to_span(output.surfaces), output.primitive_type, output.mesh_flags, result.material_indices);
	result.shadow_occluder_mesh = build_mesh(output.shadow_occluder);
	result.is_built = true;
}

// Must be called once for each pending result, after it was set
void finish_result(const std::shared_ptr<VolumeMeshBatch> &batch) {
	ZN_ASSERT_RETURN(batch->pending_count > 0);
	--batch->pending_count;
	if (batch->pending_count > 0) {
		return;
	}
	VoxelVolume *volume = batch->volume.get();
	if (volume != nullptr) {
		volume->on_mesh_batch_finished(batch);
	}
}

// Used if the renderer can't create meshes in other threads
class BuildVolumeMeshTask : public ITimeSpreadTask {
public:
	BuildVolumeMeshTask(
			std::shared_ptr<VolumeMeshBatch> batch,
			const unsigned int result_index,
			VoxelMesher::Output &&output
	) :
			_batch(batch), _result_index(result_index), _output(std::move(output)) {}

	~BuildVolumeMeshTask() {
		finish_result(_batch);
	}

	void run(TimeSpreadTaskContext &ctx) override {
		ZN_PROFILE_SCOPE();
		if (!_batch->cancelled) {
			build_mesh_resources(_output, _batch->results[_result_index]);
		}
	}

private:
	std::shared_ptr<VolumeMeshBatch> _batch;
	const unsigned int _result_index;
	VoxelMesher::Output _output;
};

} // namespace

VolumeMeshTask::VolumeMeshTask(
		std::shared_ptr<VolumeMeshBatch> batch,
		const unsigned int result_index,
		std::shared_ptr<VoxelData> data,
		Ref<VoxelMesher> mesher,
		const int chunk_size,
		const PriorityDependency &priority_dependency
) :
		_batch(batch),
		_result_index(result_index),
		_data(data),
		_mesher(mesher),
		_chunk_position(batch->results[result_index].chunk_position),
		_chunk_size(chunk_size),
		_priority_dependency(priority_dependency),
		_voxels(VoxelBuffer::ALLOCATOR_POOL) {}

VolumeMeshTask::~VolumeMeshTask() {
	if (_batch != nullptr) {
		finish_result(_batch);
	}
}

void VolumeMeshTask::copy_voxels() {
	ZN_PROFILE_SCOPE();
	_has_copied_voxels = true;
	const int min_padding = _mesher->get_minimum_padding();
	const int max_padding = _mesher->get_maximum_padding();
	const VoxelFormat format = _data->get_format();
	_voxels.create(Vector3iUtil::create(_chunk_size + min_padding + max_padding), &format);
	// Volumes have no light yet. Show them as in full daylight.
	const uint32_t used_channels_mask = _mesher->get_used_channels_mask();
	const uint32_t light_mask = 1 << light::CHANNEL;
	const uint32_t copied_channels_mask = used_channels_mask & ~light_mask;
	if (copied_channels_mask != 0) {
		// Voxels that are not in the storage remain air
		_data->copy(
				_chunk_position * _chunk_size - Vector3iUtil::create(min_padding), _voxels, copied_channels_mask, false
		);
	}
	// After the copy, because that one clears the other channels
	if ((used_channels_mask & light_mask) != 0) {
		_voxels.fill(
				_voxels.get_channel_depth(light::CHANNEL) == light::COLORED_DEPTH
						? light::pack_colored(light::MAX_LEVEL, 0)
						: light::pack(light::MAX_LEVEL, 0),
				light::CHANNEL
		);
	}
}

void VolumeMeshTask::run(ThreadedTaskContext &ctx) {
	ZN_PROFILE_SCOPE();
	if (!_has_copied_voxels) {
		copy_voxels();
	}

	const VoxelMesher::Input input{ _voxels, nullptr, _chunk_position * _chunk_size, 0, false, false, false };
	_mesher->build(_output, input);

	if (VoxelEngine::get_singleton().is_threaded_graphics_resource_building_enabled()) {
		build_mesh_resources(_output, _result);
	}
	_has_run = true;
}

TaskPriority VolumeMeshTask::get_priority() {
	return _priority_dependency.evaluate(0, constants::TASK_PRIORITY_MESH_BAND2, nullptr);
}

bool VolumeMeshTask::is_cancelled() {
	return _batch->cancelled;
}

void VolumeMeshTask::apply_result() {
	if (!_has_run || _batch->cancelled) {
		return;
	}
	if (_result.is_built) {
		_result.chunk_position = _chunk_position;
		_batch->results[_result_index] = std::move(_result);
		return;
	}
	VoxelEngine::get_singleton().push_main_thread_time_spread_task(
			ZN_NEW(BuildVolumeMeshTask(_batch, _result_index, std::move(_output)))
	);
	_batch = nullptr;
}

} // namespace zylann::voxel
