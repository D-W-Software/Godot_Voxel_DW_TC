#include "volume_mesh_task.h"
#include "../../constants/voxel_constants.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/collision_box_merger.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../meshers/mesh_block_task.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../util/math/conv.h"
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
		const uint32_t collision_voxel_mask,
		const PriorityDependency &priority_dependency
) :
		_batch(batch),
		_result_index(result_index),
		_data(data),
		_mesher(mesher),
		_chunk_position(batch->results[result_index].chunk_position),
		_chunk_size(chunk_size),
		_parts(batch->results[result_index].parts),
		_collision_voxel_mask(collision_voxel_mask),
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
	const VoxelFormat format = _data->get_format();
	if ((_parts & VOLUME_CHUNK_PARTS_MESH) == 0) {
		_voxels.create(Vector3iUtil::create(_chunk_size), &format);
		const uint32_t channels_mask = _mesher->get_used_channels_mask() & VOLUME_MATTER_CHANNELS_MASK;
		if (channels_mask != 0) {
			_data->copy(_chunk_position * _chunk_size, _voxels, channels_mask, false);
		}
		return;
	}
	const int min_padding = _mesher->get_minimum_padding();
	const int max_padding = _mesher->get_maximum_padding();
	_min_padding = min_padding;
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

// With meshers that have no collision boxes, there are none
void VolumeMeshTask::build_collision_boxes() {
	ZN_PROFILE_SCOPE();
	const Box3i area(Vector3iUtil::create(_min_padding), Vector3iUtil::create(_chunk_size));
	StdVector<collision_box_merger::Box> boxes;

	Ref<VoxelMesherBlocky> blocky_mesher = _mesher;
	Ref<VoxelMesherCubes> cubes_mesher = _mesher;
	if (blocky_mesher.is_valid()) {
		Ref<VoxelBlockyLibraryBase> library = blocky_mesher->get_library();
		if (library.is_valid()) {
			RWLockRead rlock(library->get_baked_data_rw_lock());
			collision_box_merger::merge_blocky_voxels(
					_voxels, area, library->get_baked_data(), _collision_voxel_mask, boxes
			);
		}
	} else if (cubes_mesher.is_valid()) {
		collision_box_merger::merge_colored_cubes(_voxels, area, boxes);
	}

	const Vector3 origin = to_vec3(_chunk_position * _chunk_size);
	const real_t scale = real_t(1) / collision_box_merger::UNITS_PER_VOXEL;
	_result.collision_boxes.reserve(boxes.size());
	for (const collision_box_merger::Box &box : boxes) {
		_result.collision_boxes.push_back(AABB(origin + to_vec3(box.min) * scale, to_vec3(box.max - box.min) * scale));
	}
}

void VolumeMeshTask::run(ThreadedTaskContext &ctx) {
	ZN_PROFILE_SCOPE();
	if (!_has_copied_voxels) {
		copy_voxels();
	}

	if ((_parts & VOLUME_CHUNK_PARTS_SHAPES) != 0) {
		build_collision_boxes();
	}
	if ((_parts & VOLUME_CHUNK_PARTS_MESH) == 0) {
		_result.is_built = true;
		_has_run = true;
		return;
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
	VolumeMeshBatch::Result &result = _batch->results[_result_index];
	result.collision_boxes = std::move(_result.collision_boxes);
	if (_result.is_built) {
		result.mesh = _result.mesh;
		result.shadow_occluder_mesh = _result.shadow_occluder_mesh;
		result.material_indices = std::move(_result.material_indices);
		result.is_built = true;
		return;
	}
	VoxelEngine::get_singleton().push_main_thread_time_spread_task(
			ZN_NEW(BuildVolumeMeshTask(_batch, _result_index, std::move(_output)))
	);
	_batch = nullptr;
}

} // namespace zylann::voxel
