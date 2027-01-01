#include "save_block_data_task.h"
#include "../engine/voxel_engine.h"
#include "../generators/generate_block_task.h"
#include "../storage/voxel_buffer.h"
#include "../util/containers/container_funcs.h"
#include "../util/godot/core/string.h"
#include "../util/io/log.h"
#include "../util/profiling.h"
#include "../util/string/format.h"
#include "../util/tasks/async_dependency_tracker.h"
#include "flush_stream_task.h"
#include <atomic>

namespace zylann::voxel {

namespace {
std::atomic_int g_debug_save_block_tasks_count = { 0 };
}

SaveBlockDataTask::SaveBlockDataTask(
		VolumeID p_volume_id,
		Vector3i p_block_pos,
		uint8_t p_lod,
		std::shared_ptr<VoxelBuffer> p_voxels,
		std::shared_ptr<StreamingDependency> p_stream_dependency,
		std::shared_ptr<AsyncDependencyTracker> p_tracker,
		bool flush_on_last_tracked_task,
		bool p_is_generator_output
) :
		_voxels(p_voxels),
		_position(p_block_pos),
		_volume_id(p_volume_id),
		_lod(p_lod),
		_save_instances(false),
		_save_voxels(true),
		_flush_on_last_tracked_task(flush_on_last_tracked_task),
		_is_generator_output(p_is_generator_output),
		_stream_dependency(p_stream_dependency),
		_tracker(p_tracker) {
	if (!_is_generator_output) {
		_save_id = _stream_dependency->save_tracker->begin_save({ _position, _lod, _save_instances });
	}
	++g_debug_save_block_tasks_count;
}

#ifdef VOXEL_ENABLE_INSTANCER

bool load_instance_layers_to_keep(VoxelStream &stream, Vector3i block_pos, uint8_t lod, InstanceBlockData &data) {
	if (!data.keep_other_layers) {
		return true;
	}
	VoxelStream::InstancesQueryData query{ nullptr, block_pos, lod, VoxelStream::RESULT_BLOCK_NOT_FOUND };
	stream.load_instance_blocks(Span<VoxelStream::InstancesQueryData>(&query, 1));
	if (query.result == VoxelStream::RESULT_ERROR) {
		if (!query.is_damaged) {
			return false;
		}
		ZN_PRINT_ERROR(format(
				"Saved instances at block {} lod {} are damaged, they can't be kept.", block_pos, static_cast<int>(lod)
		));
	}
	if (query.result == VoxelStream::RESULT_BLOCK_FOUND && query.data != nullptr) {
		for (InstanceBlockData::LayerData &layer : query.data->layers) {
			if (!data.has_layer(layer.id) && !contains(to_span_const(data.layer_ids_to_drop), layer.id)) {
				data.layers.push_back(std::move(layer));
			}
		}
	}
	data.keep_other_layers = false;
	data.layer_ids_to_drop.clear();
	return true;
}

SaveBlockDataTask::SaveBlockDataTask(
		VolumeID p_volume_id,
		Vector3i p_block_pos,
		uint8_t p_lod,
		UniquePtr<InstanceBlockData> p_instances,
		std::shared_ptr<StreamingDependency> p_stream_dependency,
		std::shared_ptr<AsyncDependencyTracker> p_tracker,
		bool flush_on_last_tracked_task
) :
		_instances(std::move(p_instances)),
		_position(p_block_pos),
		_volume_id(p_volume_id),
		_lod(p_lod),
		_save_instances(true),
		_save_voxels(false),
		_flush_on_last_tracked_task(flush_on_last_tracked_task),
		_stream_dependency(p_stream_dependency),
		_tracker(p_tracker) {
	_save_id = _stream_dependency->save_tracker->begin_save({ _position, _lod, _save_instances });
	++g_debug_save_block_tasks_count;
}

#endif

SaveBlockDataTask::~SaveBlockDataTask() {
	--g_debug_save_block_tasks_count;
}

int SaveBlockDataTask::debug_get_running_count() {
	return g_debug_save_block_tasks_count;
}

bool SaveBlockDataTask::should_write(VoxelStream &stream) {
	// Saving tasks run one at a time, so the result can't change until this save ends.

	if (!_is_generator_output) {
		return !_stream_dependency->save_tracker->is_newer_save_written({ _position, _lod, _save_instances }, _save_id);
	}

	// The block was generated because the stream didn't have it. If it has it now, it was saved meanwhile,
	// most likely because it was edited.
	VoxelBuffer existing_voxels(VoxelBuffer::ALLOCATOR_POOL);
	existing_voxels.copy_format(*_voxels);
	existing_voxels.create(_voxels->get_size());
	VoxelStream::VoxelQueryData q{ existing_voxels, _position, _lod, VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	if (q.result == VoxelStream::RESULT_ERROR) {
		_save_failed = true;
	}
	return q.result == VoxelStream::RESULT_BLOCK_NOT_FOUND;
}

void SaveBlockDataTask::run(zylann::ThreadedTaskContext &ctx) {
	ZN_PROFILE_SCOPE();

	CRASH_COND(_stream_dependency == nullptr);
	Ref<VoxelStream> stream = _stream_dependency->stream;
	ZN_ASSERT_RETURN_MSG(stream.is_valid(), "Save task was triggered without a stream, this is a bug");

	if (_save_voxels) {
		if (_voxels == nullptr) {
			// Fork patch: not returning, so trackers complete and the stream still gets flushed
			_save_failed = true;
			ZN_PRINT_ERROR("Voxels to save shouldn't be null");

		} else if (should_write(**stream)) {
			VoxelBuffer voxels_copy(VoxelBuffer::ALLOCATOR_POOL);
			// Note, we are not locking voxels here. This is supposed to be done at the time this task is scheduled.
			// If this is not a copy, it means the map it came from is getting unloaded anyways.
			// TODO Optimization: is that copy necessary? It's possible it was already done while issuing the
			// request
			_voxels->copy_to(voxels_copy, true);
			// Not all streams report a result when saving, so it is a success unless they tell otherwise
			VoxelStream::VoxelQueryData q{ voxels_copy, _position, _lod, VoxelStream::RESULT_BLOCK_FOUND };
			stream->save_voxel_block(q);

			_save_failed = q.result == VoxelStream::RESULT_ERROR;
		}
		_voxels = nullptr;
	}

#ifdef VOXEL_ENABLE_INSTANCER
	if (_save_instances) {
		if (!stream->supports_instance_blocks()) {
			ZN_PRINT_WARNING_ONCE(
					format("Tried to save instance block, but {} does not support them.", String(stream->get_class()))
			);

		} else if (should_write(**stream)) {
			// If the provided data is null, it means this instance block was never modified.
			// Since we are in a save request, the saved data will revert to unmodified.
			// On the other hand, if we want to represent the fact that "everything was deleted here",
			// this should not be null.

			ZN_PRINT_VERBOSE(format(
					"Saving instance block {} lod {} with data {}", _position, static_cast<int>(_lod), _instances.get()
			));

			if (_instances != nullptr && !load_instance_layers_to_keep(**stream, _position, _lod, *_instances)) {
				// Saving would overwrite them
				_save_failed = true;

			} else {
				// Not all streams report a result when saving, so it is a success unless they tell otherwise
				VoxelStream::InstancesQueryData instances_query{
					std::move(_instances), _position, _lod, VoxelStream::RESULT_BLOCK_FOUND
				};
				stream->save_instance_blocks(Span<VoxelStream::InstancesQueryData>(&instances_query, 1));

				_save_failed = instances_query.result == VoxelStream::RESULT_ERROR;
			}
		}
	}
#endif

	// Before completing the tracker, so they agree
	StdVector<std::shared_ptr<AsyncDependencyTracker>> trackers_to_flush;
	if (!_is_generator_output) {
		trackers_to_flush = _stream_dependency->save_tracker->end_save(
				{ _position, _lod, _save_instances }, _save_id, !_save_failed
		);
	}

	if (_tracker != nullptr) {
		if (_save_failed) {
			_tracker->set_failed();
		}
		if (_flush_on_last_tracked_task && _tracker->get_remaining_count() == 1) {
			// This was the last task in a tracked group of saving tasks, we may flush now
			if (!stream->flush()) {
				_tracker->set_failed();
			}
		}
		_tracker->post_complete();
	}

	// Fork patch: this was the last save these trackers waited for. Flushing here instead of in another task, because
	// other I/O tasks could run before it, and waiting for all tasks can miss a task that is added by the last one.
	for (const std::shared_ptr<AsyncDependencyTracker> &tracker : trackers_to_flush) {
		flush_stream_and_complete(**stream, *tracker);
	}

	_has_run = true;
}

TaskPriority SaveBlockDataTask::get_priority() {
	TaskPriority p;
	p.band2 = constants::TASK_PRIORITY_SAVE_BAND2;
	// Fork patch: otherwise a tracker could wait for as long as blocks are loading
	const bool is_urgent = !_is_generator_output && _stream_dependency->save_tracker->is_awaited(_save_id);
	p.band3 = is_urgent ? constants::TASK_PRIORITY_BAND3_URGENT : constants::TASK_PRIORITY_BAND3_DEFAULT;
	return p;
}

bool SaveBlockDataTask::is_cancelled() {
	return false;
}

void SaveBlockDataTask::apply_result() {
	if (VoxelEngine::get_singleton().is_volume_valid(_volume_id)) {
		// Fork patch: the terrain and its instancer keep a copy of blocks until they know these are saved, also when
		// the terrain restarts meanwhile, so `_stream_dependency` doesn't have to be valid. Save IDs prevent them from
		// mixing up saves.
		// TODO Perhaps separate save and load callbacks?
		VoxelEngine::BlockDataOutput o;
		o.position = _position;
		o.lod_index = _lod;
		o.dropped = !_has_run || _save_failed;
		o.max_lod_hint = false; // Unused
		o.initial_load = false; // Unused
		o.had_instances = _save_instances;
		o.had_voxels = _save_voxels;
		o.type = VoxelEngine::BlockDataOutput::TYPE_SAVED;
		o.save_id = _save_id;

		VoxelEngine::VolumeCallbacks callbacks = VoxelEngine::get_singleton().get_volume_callbacks(_volume_id);
		CRASH_COND(callbacks.data_output_callback == nullptr);
		callbacks.data_output_callback(callbacks.data, o);

	} else {
		// This can happen if the user removes the volume while requests are still about to return
		ZN_PRINT_VERBOSE("Stream data request response came back but volume wasn't found");
	}
}

} // namespace zylann::voxel
