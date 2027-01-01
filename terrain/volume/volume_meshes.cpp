#include "volume_meshes.h"
#include "../../constants/voxel_constants.h"
#include "../../engine/buffered_task_scheduler.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/math/conv.h"
#include "../../util/profiling.h"
#include "voxel_volume.h"

namespace zylann::voxel {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;

// Zero if there is no library
uint32_t get_library_bake_id(const Ref<VoxelMesher> &mesher) {
	Ref<VoxelMesherBlocky> blocky_mesher = mesher;
	if (blocky_mesher.is_null()) {
		return 0;
	}
	Ref<VoxelBlockyLibraryBase> library = blocky_mesher->get_library();
	if (library.is_null()) {
		return 0;
	}
	RWLockRead rlock(library->get_baked_data_rw_lock());
	return library->get_baked_data().bake_id;
}

} // namespace

VolumeMeshes::VolumeMeshes() {
	VoxelEngine::get_singleton().add_task_user();
}

VolumeMeshes::~VolumeMeshes() {
	cancel_batch();
	VoxelEngine::get_singleton().remove_task_user();
}

void VolumeMeshes::set_mesher(Ref<VoxelMesher> mesher, const BlockContents &blocks) {
	_mesher = mesher;
	if (_mesher.is_null()) {
		remove_meshes();
		return;
	}
	update_all(blocks);
}

void VolumeMeshes::set_chunk_size(const int size, const BlockContents &blocks) {
	ZN_ASSERT_RETURN(size > 0 && BLOCK_SIZE % size == 0);
	remove_meshes();
	_chunk_size = size;
	update_all(blocks);
}

void VolumeMeshes::set_enabled(const bool enabled, const BlockContents &blocks) {
	if (_enabled == enabled) {
		return;
	}
	_enabled = enabled;
	remove_meshes();
	update_all(blocks);
}

bool VolumeMeshes::has_voxels(const Vector3i chunk_position, const BlockContents &blocks) const {
	const Box3i chunk_box(chunk_position * _chunk_size, Vector3iUtil::create(_chunk_size));
	auto it = blocks.find(math::floordiv(chunk_box.position, BLOCK_SIZE));
	return it != blocks.end() && it->second.box.intersects(chunk_box);
}

void VolumeMeshes::update_box(const Box3i voxel_box, const BlockContents &blocks) {
	if (_mesher.is_null()) {
		return;
	}
	// Chunks also read voxels around them
	const Box3i chunks_box =
			Box3i::from_min_max(
					voxel_box.position - Vector3iUtil::create(_mesher->get_maximum_padding()),
					voxel_box.position + voxel_box.size + Vector3iUtil::create(_mesher->get_minimum_padding())
			)
					.downscaled(_chunk_size);

	const int chunks_per_block = math::cubed(BLOCK_SIZE / _chunk_size);
	const uint64_t max_chunk_count = blocks.size() * chunks_per_block + _chunks.size() + _batch_chunks.size();
	if (Vector3iUtil::get_volume_u64(chunks_box.size) <= max_chunk_count) {
		chunks_box.for_each_cell([this, &blocks](const Vector3i position) {
			if (has_voxels(position, blocks) || _chunks.find(position) != _chunks.end() ||
				_batch_chunks.find(position) != _batch_chunks.end()) {
				_outdated_chunks.insert(position);
			}
		});
		return;
	}

	// The box is mostly empty
	for (auto it = blocks.begin(); it != blocks.end(); ++it) {
		it->second.box.downscaled(_chunk_size).clipped(chunks_box).for_each_cell([this](const Vector3i position) {
			_outdated_chunks.insert(position);
		});
	}
	for (auto it = _chunks.begin(); it != _chunks.end(); ++it) {
		if (chunks_box.contains(it->first)) {
			_outdated_chunks.insert(it->first);
		}
	}
	for (const Vector3i position : _batch_chunks) {
		if (chunks_box.contains(position)) {
			_outdated_chunks.insert(position);
		}
	}
}

void VolumeMeshes::update_all(const BlockContents &blocks) {
	if (_mesher.is_null()) {
		return;
	}
	cancel_batch();
	for (auto it = blocks.begin(); it != blocks.end(); ++it) {
		it->second.box.downscaled(_chunk_size).for_each_cell([this](const Vector3i position) {
			_outdated_chunks.insert(position);
		});
	}
	for (auto it = _chunks.begin(); it != _chunks.end(); ++it) {
		_outdated_chunks.insert(it->first);
	}
}

// What the batch had to do is forgotten
void VolumeMeshes::cancel_batch() {
	if (_batch != nullptr) {
		_batch->cancelled = true;
		_batch = nullptr;
	}
	_batch_chunks.clear();
	_held_results.clear();
	_copy_voxels_first = false;
}

void VolumeMeshes::remove_meshes() {
	cancel_batch();
	_chunks.clear();
	_outdated_chunks.clear();
}

bool VolumeMeshes::is_up_to_date() const {
	return _batch == nullptr && _outdated_chunks.empty();
}

bool VolumeMeshes::is_building() const {
	return _batch != nullptr;
}

void VolumeMeshes::start_batch(
		VoxelVolume &volume,
		const std::shared_ptr<VoxelData> &data,
		const BlockContents &blocks
) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(_batch == nullptr);
	if (!_enabled) {
		_outdated_chunks.clear();
		return;
	}
	if (_outdated_chunks.empty()) {
		return;
	}
	ZN_ASSERT_RETURN(_mesher.is_valid());

	std::shared_ptr<VolumeMeshBatch> batch = make_shared_instance<VolumeMeshBatch>();
	batch->volume.set(&volume);
	batch->has_copied_voxels = _copy_voxels_first;
	batch->library_bake_id = get_library_bake_id(_mesher);

	for (VolumeMeshBatch::Result &result : _held_results) {
		// They may have been edited since
		if (_outdated_chunks.find(result.chunk_position) == _outdated_chunks.end()) {
			batch->results.push_back(std::move(result));
		}
	}
	_held_results.clear();
	_copy_voxels_first = false;

	Box3i built_chunks_box;
	for (const Vector3i position : _outdated_chunks) {
		VolumeMeshBatch::Result result;
		result.chunk_position = position;
		if (has_voxels(position, blocks)) {
			++batch->pending_count;
			built_chunks_box = merge_volume_boxes(built_chunks_box, Box3i(position, Vector3i(1, 1, 1)));
		} else {
			// The mesh only has to be removed
			result.is_built = true;
		}
		batch->results.push_back(std::move(result));
	}
	_outdated_chunks.clear();
	for (const VolumeMeshBatch::Result &result : batch->results) {
		_batch_chunks.insert(result.chunk_position);
	}
	_batch = batch;

	if (batch->pending_count == 0) {
		finish_batch(batch, volume);
		return;
	}
	_mesh_request_count += batch->pending_count;

	// All tasks get the same priority, because the meshes only appear when the last one is there
	PriorityDependency priority_dependency;
	priority_dependency.shared = VoxelEngine::get_singleton().get_shared_viewers_data_from_default_world();
	priority_dependency.drop_distance_squared = 0.f;
	const Vector3 center = (to_vec3(built_chunks_box.position) + 0.5 * to_vec3(built_chunks_box.size)) *
			static_cast<real_t>(_chunk_size);
	const Transform3D transform = volume.is_inside_tree() ? volume.get_global_transform() : volume.get_transform();
	priority_dependency.world_position = to_vec3f(transform.xform(center));

	BufferedTaskScheduler &scheduler = BufferedTaskScheduler::get_for_current_thread();
	for (unsigned int i = 0; i < batch->results.size(); ++i) {
		if (batch->results[i].is_built) {
			continue;
		}
		VolumeMeshTask *task = ZN_NEW(VolumeMeshTask(batch, i, data, _mesher, _chunk_size, priority_dependency));
		if (batch->has_copied_voxels) {
			task->copy_voxels();
		}
		scheduler.push_main_task(task);
	}
	scheduler.flush();
}

bool VolumeMeshes::finish_batch(const std::shared_ptr<VolumeMeshBatch> &batch, const VoxelVolume &volume) {
	ZN_PROFILE_SCOPE();
	if (batch != _batch) {
		return false;
	}
	_batch = nullptr;
	_batch_chunks.clear();

	const bool is_library_outdated = batch->library_bake_id != get_library_bake_id(_mesher);
	bool can_show = true;
	for (VolumeMeshBatch::Result &result : batch->results) {
		if (is_library_outdated) {
			result.is_built = false;
		}
		if (!result.is_built) {
			_outdated_chunks.insert(result.chunk_position);
			can_show = false;
		} else if (!batch->has_copied_voxels &&
				   _outdated_chunks.find(result.chunk_position) != _outdated_chunks.end()) {
			can_show = false;
		}
	}

	if (can_show) {
		for (VolumeMeshBatch::Result &result : batch->results) {
			show(result, volume);
		}
		return true;
	}

	for (VolumeMeshBatch::Result &result : batch->results) {
		if (result.is_built) {
			_held_results.push_back(std::move(result));
		}
	}
	_copy_voxels_first = true;
	return true;
}

void VolumeMeshes::show(VolumeMeshBatch::Result &result, const VoxelVolume &volume) {
	if (result.mesh.is_null() && result.shadow_occluder_mesh.is_null()) {
		_chunks.erase(result.chunk_position);
		return;
	}

	if (result.mesh.is_valid()) {
		const unsigned int material_count = _mesher->get_material_index_count();
		for (unsigned int i = 0; i < result.material_indices.size(); ++i) {
			const unsigned int material_index = result.material_indices[i];
			if (material_index < material_count) {
				result.mesh->surface_set_material(i, _mesher->get_material_by_index(material_index));
			}
		}
	}

	UniquePtr<VoxelMeshBlockVT> &chunk = _chunks[result.chunk_position];
	if (chunk == nullptr) {
		chunk = make_unique_instance<VoxelMeshBlockVT>(result.chunk_position, _chunk_size);
		chunk->set_visible(true);
		chunk->set_parent_visible(volume.is_visible_in_tree());
		chunk->set_world(volume.is_inside_tree() ? volume.get_world_3d() : Ref<World3D>());
	}
	chunk->set_mesh(
			result.mesh,
			volume.get_gi_mode(),
			static_cast<RenderingServerEnums::ShadowCastingSetting>(volume.get_shadow_casting()),
			volume.get_render_layers_mask(),
			result.shadow_occluder_mesh
#ifdef TOOLS_ENABLED
			,
			RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY
#endif
	);
	chunk->set_material_override(volume.get_material_override());
	if (volume.is_inside_tree()) {
		chunk->set_parent_transform(volume.get_shown_transform());
	}
}

void VolumeMeshes::update_world(const VoxelVolume &volume) {
	const Ref<World3D> world = volume.is_inside_tree() ? volume.get_world_3d() : Ref<World3D>();
	for_each_chunk([&world](VoxelMeshBlockVT &chunk) { chunk.set_world(world); });
}

void VolumeMeshes::update_visibility(const VoxelVolume &volume) {
	const bool visible = volume.is_visible_in_tree();
	for_each_chunk([visible](VoxelMeshBlockVT &chunk) { chunk.set_parent_visible(visible); });
}

void VolumeMeshes::update_transform(const VoxelVolume &volume) {
	const Transform3D &transform = volume.get_shown_transform();
	for_each_chunk([&transform](VoxelMeshBlockVT &chunk) { chunk.set_parent_transform(transform); });
}

void VolumeMeshes::set_material_override(const Ref<Material> material) {
	for_each_chunk([&material](VoxelMeshBlockVT &chunk) { chunk.set_material_override(material); });
}

} // namespace zylann::voxel
