#include "voxel_terrain.h"
#include "../../constants/voxel_constants.h"
#include "../../constants/voxel_string_names.h"
#include "../../edition/voxel_tool_terrain.h"
#include "../../engine/buffered_task_scheduler.h"
#include "../../engine/voxel_engine.h"
#include "../../engine/voxel_engine_updater.h"
#include "../../generators/generate_block_task.h"
#include "../../meshers/blocky/blocky_connectivity.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/mesh_block_task.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../streams/flush_stream_task.h"
#include "../../streams/load_block_data_task.h"
#include "../../streams/save_block_data_task.h"
#include "../../streams/voxel_save_completion_tracker.h"
#include "../../util/containers/container_funcs.h"
#include "../../util/godot/classes/base_material_3d.h" // For property hint in release mode in GDExtension...
#include "../../util/godot/classes/camera_3d.h"
#include "../../util/godot/classes/concave_polygon_shape_3d.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/mesh_instance_3d.h"
#include "../../util/godot/classes/multiplayer_api.h"
#include "../../util/godot/classes/multiplayer_peer.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/script.h"
#include "../../util/godot/classes/shader_material.h"
#include "../../util/godot/classes/time.h"
#include "../../util/godot/classes/viewport.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/string.h"
#include "../../util/io/log.h"
#include "../../util/macros.h"
#include "../../util/math/conv.h"
#include "../../util/profiling.h"
#include "../../util/profiling_clock.h"
#include "../../util/string/format.h"
#include "../../util/tasks/async_dependency_tracker.h"
#include "../../util/tasks/threaded_task.h"
#include "../viewer_position.h"
#include "../voxel_data_block_enter_info.h"
#include "voxel_terrain_multiplayer_synchronizer.h"

#ifdef TOOLS_ENABLED
#include "../../meshers/transvoxel/voxel_mesher_transvoxel.h"
#endif

#ifdef VOXEL_ENABLE_INSTANCER
#include "../instancing/voxel_instancer.h"
#endif

namespace zylann::voxel {

// Fork patch: lighting task. Relights newly loaded blocks and edited boxes on a voxel thread.
struct VoxelTerrainLightTaskOutput {
	// Written by the task, read on the main thread once `finished` is set
	StdVector<Vector3i> lit_blocks;
	StdVector<Vector3i> changed_blocks;
	uint32_t run_usec = 0;
	// Main thread only
	bool finished = false;
	std::atomic_bool cancelled = false;
};

namespace {

// Surface heights of the generator for one lighting task. Blocks of a column, and those around it, need the same
// heights, so they are kept.
class LightTaskSurfaceHint : public light::SurfaceHint {
public:
	// Null: no heights, all unloaded space above loaded blocks counts as open sky
	Ref<VoxelGenerator> generator;

	// `size` is always the size of a block
	bool get_surface_heights(Vector2i origin, Vector2i size, Span<int32_t> out_heights) override {
		if (generator.is_null()) {
			return false;
		}
		auto it = _columns.find(origin);
		if (it == _columns.end()) {
			StdVector<int32_t> heights;
			heights.resize(out_heights.size());
			if (!generator->get_surface_heights(origin, size, 1, to_span(heights))) {
				heights.clear();
			}
			it = _columns.insert({ origin, std::move(heights) }).first;
		}
		const StdVector<int32_t> &heights = it->second;
		if (heights.size() != out_heights.size()) {
			return false;
		}
		to_span(heights).copy_to(out_heights);
		return true;
	}

private:
	// Empty if the generator gave no heights
	StdUnorderedMap<Vector2i, StdVector<int32_t>> _columns;
};

class VoxelTerrainLightTask : public IThreadedTask {
public:
	std::shared_ptr<VoxelData> data;
	light::LightTable table;
	bool use_surface_heights = true;
	StdVector<Vector3i> blocks;
	StdVector<Box3i> boxes;
	// Blocks around not lit yet (see `light::relight_box`), including those of this task
	StdUnorderedSet<Vector3i> unlit_blocks;
	std::shared_ptr<VoxelTerrainLightTaskOutput> output;

	void run(ThreadedTaskContext &ctx) override {
		ZN_PROFILE_SCOPE();
		if (output->cancelled) {
			return;
		}
		ProfilingClock clock;
		StdVector<Vector3i> changed_blocks;
		LightTaskSurfaceHint surface_hint;
		if (use_surface_heights) {
			surface_hint.generator = data->get_generator();
		}
		int min_block_y = 0;
		if (light::get_min_loaded_block_y(*data, min_block_y)) {
			const int bs = data->get_block_size();
			for (const Vector3i bpos : blocks) {
				if (output->cancelled) {
					return;
				}
				unlit_blocks.erase(bpos);
				light::relight_box(
						*data,
						Box3i(bpos * bs, Vector3iUtil::create(bs)),
						table,
						min_block_y,
						changed_blocks,
						&unlit_blocks,
						&surface_hint
				);
			}
			for (const Box3i &box : boxes) {
				if (output->cancelled) {
					return;
				}
				light::relight_box(*data, box, table, min_block_y, changed_blocks, &unlit_blocks, &surface_hint);
			}
		}
		std::sort(changed_blocks.begin(), changed_blocks.end(), [](const Vector3i &a, const Vector3i &b) {
			return a.x != b.x ? a.x < b.x : (a.y != b.y ? a.y < b.y : a.z < b.z);
		});
		changed_blocks.erase(std::unique(changed_blocks.begin(), changed_blocks.end()), changed_blocks.end());
		output->changed_blocks = std::move(changed_blocks);
		output->lit_blocks = std::move(blocks);
		output->run_usec = clock.get_elapsed_microseconds();
	}

	void apply_result() override {
		output->finished = true;
	}

	const char *get_debug_name() const override {
		return "VoxelTerrainLight";
	}
};

// Gets the light properties of the mesher's models (with colors if `table.colored` is on) if they were baked since
// `bake_id`, and updates it. Returns false if there is nothing new.
bool get_light_table(const VoxelMesher *mesher, light::LightTable &table, uint32_t &bake_id) {
	const VoxelMesherBlocky *blocky = Object::cast_to<VoxelMesherBlocky>(mesher);
	if (blocky == nullptr) {
		return false;
	}
	Ref<VoxelBlockyLibraryBase> library = blocky->get_library();
	if (library.is_null()) {
		return false;
	}
	RWLockRead rlock(library->get_baked_data_rw_lock());
	const blocky::BakedLibrary &baked_data = library->get_baked_data();
	if (baked_data.bake_id == bake_id) {
		return false;
	}
	bake_id = baked_data.bake_id;
	const StdVector<blocky::BakedModel> &models = baked_data.models;
	table.emission.resize(models.size());
	table.opacity.resize(models.size());
	table.color.resize(table.colored ? models.size() : 0);
	for (unsigned int i = 0; i < models.size(); ++i) {
		table.emission[i] = models[i].light_emission;
		table.opacity[i] = models[i].light_opacity;
	}
	for (unsigned int i = 0; i < table.color.size(); ++i) {
		table.color[i] = models[i].light_emission_rgb;
	}
	return true;
}

} // namespace

VoxelTerrain::VoxelTerrain() {
	// Note: don't do anything heavy in the constructor.
	// Godot may create and destroy dozens of instances of all node types on startup,
	// due to how ClassDB gets its default values.

	set_notify_transform(true);

	_data = make_shared_instance<VoxelData>();

	// TODO Should it actually be finite for better discovery?
	// Infinite by default
	_data->set_bounds(Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(constants::MAX_VOLUME_EXTENT)));

	_streaming_dependency = make_shared_instance<StreamingDependency>();
	_meshing_dependency = make_shared_instance<MeshingDependency>();

	struct ApplyMeshUpdateTask : public ITimeSpreadTask {
		void run(TimeSpreadTaskContext &ctx) override {
			if (!VoxelEngine::get_singleton().is_volume_valid(volume_id)) {
				// The node can have been destroyed while this task was still pending
				ZN_PRINT_VERBOSE("Cancelling ApplyMeshUpdateTask, volume_id is invalid");
				return;
			}
			self->apply_mesh_update(data);
		}
		VolumeID volume_id;
		VoxelTerrain *self = nullptr;
		VoxelEngine::BlockMeshOutput data;
	};

	// Mesh updates are spread over frames by scheduling them in a task runner of VoxelEngine,
	// but instead of using a reception buffer we use a callback,
	// because this kind of task scheduling would otherwise delay the update by 1 frame
	VoxelEngine::VolumeCallbacks callbacks;
	callbacks.data = this;
	callbacks.mesh_output_callback = [](void *cb_data, VoxelEngine::BlockMeshOutput &ob) {
		VoxelTerrain *self = reinterpret_cast<VoxelTerrain *>(cb_data);
		ApplyMeshUpdateTask *task = ZN_NEW(ApplyMeshUpdateTask);
		task->volume_id = self->_volume_id;
		task->self = self;
		task->data = std::move(ob);
		VoxelEngine::get_singleton().push_main_thread_time_spread_task(task);
	};
	callbacks.data_output_callback = [](void *cb_data, VoxelEngine::BlockDataOutput &ob) {
		VoxelTerrain *self = reinterpret_cast<VoxelTerrain *>(cb_data);
		self->apply_data_block_response(ob);
	};

	_volume_id = VoxelEngine::get_singleton().add_volume(callbacks);

	// TODO Can't setup a default mesher anymore due to a Godot 4 warning...
	// For ease of use in editor
	// Ref<VoxelMesherBlocky> default_mesher;
	// default_mesher.instantiate();
	// _mesher = default_mesher;
}

VoxelTerrain::~VoxelTerrain() {
	ZN_PRINT_VERBOSE("Destroying VoxelTerrain");
	_streaming_dependency->valid = false;
	_meshing_dependency->valid = false;
	VoxelEngine::get_singleton().remove_volume(_volume_id);
}

void VoxelTerrain::set_material_override(Ref<Material> material) {
	if (_material_override == material) {
		return;
	}
	_material_override = material;
	_mesh_map.for_each_block([material](VoxelMeshBlockVT &block) { //
		block.set_material_override(material);
	});
}

Ref<Material> VoxelTerrain::get_material_override() const {
	return _material_override;
}

#ifdef VOXEL_ENABLE_GPU
void VoxelTerrain::set_generator_use_gpu(bool enabled) {
	_generator_use_gpu = enabled;
}

bool VoxelTerrain::get_generator_use_gpu() const {
	return _generator_use_gpu;
}
#endif

VoxelData &VoxelTerrain::get_storage() const {
	ZN_ASSERT(_data != nullptr);
	return *_data;
}

void VoxelTerrain::set_stream(Ref<VoxelStream> p_stream) {
	if (p_stream == get_stream()) {
		return;
	}

	_data->set_stream(p_stream);

	StreamingDependency::reset(_streaming_dependency, p_stream, get_generator());

	// Fork patch: blocks of the previous stream must not go to the new one. Pending tasks keep their own stream.
	_saving_blocks.clear();
	_blocks_to_save.clear();

#ifdef VOXEL_ENABLE_INSTANCER
	if (_instancer != nullptr) {
		_instancer->discard_unsaved_blocks();
	}
#endif

	_on_stream_params_changed();
}

Ref<VoxelStream> VoxelTerrain::get_stream() const {
	return _data->get_stream();
}

void VoxelTerrain::set_generator(Ref<VoxelGenerator> p_generator) {
	if (p_generator == get_generator()) {
		return;
	}

	Ref<VoxelGenerator> prev_generator = get_generator();
	if (prev_generator.is_valid()) {
		prev_generator->clear_cache();
		// TODO if we were to share this generator on multiple terrains, cache should not be entirely cleared. Instead,
		// we should just remove the area from all paired viewers.
	}

	_data->set_generator(p_generator);

	MeshingDependency::reset(_meshing_dependency, _mesher, p_generator);
	StreamingDependency::reset(_streaming_dependency, get_stream(), p_generator);

	_on_stream_params_changed();
}

Ref<VoxelGenerator> VoxelTerrain::get_generator() const {
	return _data->get_generator();
}

// void VoxelTerrain::_set_block_size_po2(int p_block_size_po2) {
// 	_data_map.create(0);
// }

unsigned int VoxelTerrain::get_data_block_size_pow2() const {
	return _data->get_block_size_po2();
}

unsigned int VoxelTerrain::get_mesh_block_size_pow2() const {
	return _mesh_block_size_po2;
}

void VoxelTerrain::set_mesh_block_size(unsigned int mesh_block_size) {
	mesh_block_size = math::clamp(mesh_block_size, get_data_block_size(), constants::MAX_BLOCK_SIZE);

	unsigned int po2;
	switch (mesh_block_size) {
		case 16:
			po2 = 4;
			break;
		case 32:
			po2 = 5;
			break;
		default:
			mesh_block_size = 16;
			po2 = 4;
			break;
	}
	if (mesh_block_size == get_mesh_block_size()) {
		return;
	}

	_mesh_block_size_po2 = po2;

	// Unload all mesh blocks regardless of refcount
	clear_mesh_map();

	// Make paired viewers re-view the new meshable area
	for (unsigned int i = 0; i < _paired_viewers.size(); ++i) {
		PairedViewer &viewer = _paired_viewers[i];
		// Resetting both because it's a re-initialization.
		// We could also be doing that before or after their are shifted.
		viewer.state.mesh_box = Box3i();
		viewer.prev_state.mesh_box = Box3i();
	}

#ifdef VOXEL_ENABLE_INSTANCER
	// Doing this after because `on_mesh_block_exit` may use the old size
	if (_instancer != nullptr) {
		_instancer->set_mesh_block_size_po2(po2);
	}
#endif

	// VoxelEngine::get_singleton().set_volume_render_block_size(_volume_id, mesh_block_size);

	// No update on bounds because we can support a mismatch, as long as it is a multiple of data block size
	// set_bounds(_bounds_in_voxels);
}

void VoxelTerrain::restart_stream() {
	_on_stream_params_changed();
}

void VoxelTerrain::_on_stream_params_changed() {
	stop_streamer();
	stop_updater();

	// if (_stream.is_valid()) {
	// 	const int stream_block_size_po2 = _stream->get_block_size_po2();
	// 	_set_block_size_po2(stream_block_size_po2);
	// }

	// The whole map might change, so regenerate it
	reset_map();

	_data->set_format(get_internal_format());

	if (((get_stream().is_valid() && get_stream()->is_runnable()) ||
		 (get_generator().is_valid() && get_generator()->is_runnable()))) {
		start_streamer();
		start_updater();
	}

	update_configuration_warnings();
}

void VoxelTerrain::_on_gi_mode_changed() {
	const GeometryInstance3D::GIMode gi_mode = get_gi_mode();
	_mesh_map.for_each_block([gi_mode](VoxelMeshBlockVT &block) { //
		block.set_gi_mode(gi_mode);
	});
}

void VoxelTerrain::_on_shadow_casting_changed() {
	const RenderingServerEnums::ShadowCastingSetting mode =
			RenderingServerEnums::ShadowCastingSetting(get_shadow_casting());
	_mesh_map.for_each_block([mode](VoxelMeshBlockVT &block) { //
		block.set_shadow_casting(mode);
	});
	// Fork patch: blocks hidden by occlusion culling are only kept for the shadows they cast
	_mesh_map.for_each_block([this](VoxelMeshBlockVT &block) { update_mesh_block_visibility(block); });
}

void VoxelTerrain::_on_render_layers_mask_changed() {
	const int mask = get_render_layers_mask();
	_mesh_map.for_each_block([mask](VoxelMeshBlockVT &block) { //
		block.set_render_layers_mask(mask);
	});
}

Ref<VoxelMesher> VoxelTerrain::get_mesher() const {
	return _mesher;
}

void VoxelTerrain::set_mesher(Ref<VoxelMesher> mesher) {
	if (mesher == _mesher) {
		return;
	}

	_mesher = mesher;

	MeshingDependency::reset(_meshing_dependency, _mesher, get_generator());

	stop_updater();

	if (_mesher.is_valid()) {
		start_updater();
		// Voxel appearance might completely change
		remesh_all_blocks();
	}

	update_configuration_warnings();
}

void VoxelTerrain::get_viewers_in_area(StdVector<ViewerID> &out_viewer_ids, Box3i voxel_box) const {
	const Box3i block_box = voxel_box.downscaled(get_data_block_size());

	for (auto it = _paired_viewers.begin(); it != _paired_viewers.end(); ++it) {
		const PairedViewer &viewer = *it;

		// Fork patch: viewers remain paired until the next `process()`, even if they were removed since
		if (viewer.state.data_box.intersects(block_box) && VoxelEngine::get_singleton().viewer_exists(viewer.id)) {
			out_viewer_ids.push_back(viewer.id);
		}
	}
}

void VoxelTerrain::set_generate_collisions(bool enabled) {
	_generate_collisions = enabled;
}

void VoxelTerrain::set_collision_layer(int layer) {
	_collision_layer = layer;
	_mesh_map.for_each_block([layer](VoxelMeshBlockVT &block) { //
		block.set_collision_layer(layer);
	});
}

int VoxelTerrain::get_collision_layer() const {
	return _collision_layer;
}

void VoxelTerrain::set_collision_mask(int mask) {
	_collision_mask = mask;
	_mesh_map.for_each_block([mask](VoxelMeshBlockVT &block) { //
		block.set_collision_mask(mask);
	});
}

int VoxelTerrain::get_collision_mask() const {
	return _collision_mask;
}

void VoxelTerrain::set_collision_margin(float margin) {
	_collision_margin = margin;
	_mesh_map.for_each_block([margin](VoxelMeshBlockVT &block) { //
		block.set_collision_margin(margin);
	});
}

float VoxelTerrain::get_collision_margin() const {
	return _collision_margin;
}

int VoxelTerrain::get_max_view_distance() const {
	return _max_view_distance_voxels;
}

void VoxelTerrain::set_max_view_distance(int distance_in_voxels) {
	ERR_FAIL_COND(distance_in_voxels < 0);
	_max_view_distance_voxels = distance_in_voxels;

#ifdef VOXEL_ENABLE_INSTANCER
	if (_instancer != nullptr) {
		_instancer->update_mesh_lod_distances_from_parent();
	}
#endif
}

int VoxelTerrain::get_mesh_visibility_range() const {
	return _mesh_visibility_range;
}

void VoxelTerrain::set_mesh_visibility_range(int distance_in_blocks) {
	ERR_FAIL_COND(distance_in_blocks < 0);
	if (static_cast<unsigned int>(distance_in_blocks) == _mesh_visibility_range) {
		return;
	}
	_mesh_visibility_range = distance_in_blocks;
	const float end = get_mesh_visibility_range_end();
	_mesh_map.for_each_block([end](VoxelMeshBlockVT &block) { //
		block.set_visibility_range_end(end);
	});
}

float VoxelTerrain::get_mesh_visibility_range_end() const {
	// Distance from the camera to the block's center, in the terrain's local units (the terrain's scale is not
	// accounted for). The renderer does the culling, so hidden blocks cost nothing per frame.
	return static_cast<float>(_mesh_visibility_range * get_mesh_block_size());
}

void VoxelTerrain::set_block_enter_notification_enabled(bool enable) {
	_block_enter_notification_enabled = enable;

	if (enable == false) {
		for (auto it = _loading_blocks.begin(); it != _loading_blocks.end(); ++it) {
			LoadingBlock &lb = it->second;
			lb.viewers_to_notify.clear();
		}
	}
}

bool VoxelTerrain::is_block_enter_notification_enabled() const {
	return _block_enter_notification_enabled;
}

void VoxelTerrain::set_area_edit_notification_enabled(bool enable) {
	_area_edit_notification_enabled = enable;
}

bool VoxelTerrain::is_area_edit_notification_enabled() const {
	return _area_edit_notification_enabled;
}

void VoxelTerrain::set_automatic_loading_enabled(bool enable) {
	_automatic_loading_enabled = enable;
}

bool VoxelTerrain::is_automatic_loading_enabled() const {
	return _automatic_loading_enabled;
}

void VoxelTerrain::set_light_surface_heights_enabled(bool enable) {
	if (enable == _light_surface_heights_enabled) {
		return;
	}
	_light_surface_heights_enabled = enable;
	if (_light_enabled) {
		relight_all_blocks();
	}
}

bool VoxelTerrain::is_light_surface_heights_enabled() const {
	return _light_surface_heights_enabled;
}

void VoxelTerrain::set_light_enabled(bool enable) {
	if (enable == _light_enabled) {
		return;
	}
	_light_enabled = enable;
	if (enable) {
		_colored_light_was_computed = _colored_light_was_computed || _colored_light_enabled;
		// Light the blocks already loaded
		_data->for_each_block_position([this](Vector3i bpos) { queue_light_block(bpos); });
	} else {
		StdVector<Vector3i> unlit_blocks;
		for (const auto &it : _light_unlit_blocks) {
			unlit_blocks.push_back(it.first);
		}
		StdVector<LightEditToMesh> edits;
		for (auto &it : _light_edits_to_mesh) {
			edits.push_back(std::move(it.second));
		}
		cancel_light();
		// Meshing was waiting for them
		for (const LightEditToMesh &edit : edits) {
			schedule_mesh_updates_of_edit(edit.box, to_span(edit.blocks_to_mesh));
		}
		const int bs = get_data_block_size();
		for (const Vector3i bpos : unlit_blocks) {
			try_schedule_mesh_update_from_data(Box3i(bpos * bs, Vector3iUtil::create(bs)));
		}
	}
	update_configuration_warnings();
}

bool VoxelTerrain::is_light_enabled() const {
	return _light_enabled;
}

void VoxelTerrain::set_colored_light_enabled(bool enable) {
	if (enable == _colored_light_enabled) {
		return;
	}
	_colored_light_enabled = enable;
	_light_table.colored = enable;
	_light_table.color.clear();
	// Get the light properties again, colors are only in there when they are used
	_light_table_bake_id = 0;
	get_light_table(_mesher.ptr(), _light_table, _light_table_bake_id);
	if (_light_enabled) {
		_colored_light_was_computed = _colored_light_was_computed || enable;
		// Blocks keep their light, in the format it has, until they are lit again. Blocks waiting for that count as
		// missing, so a task never mixes formats.
		relight_all_blocks();
	}
	update_configuration_warnings();
}

bool VoxelTerrain::is_colored_light_enabled() const {
	return _colored_light_enabled;
}

// Lighting tasks can write the light channel of blocks they started with even after these blocks were unloaded, or
// after lighting was turned off. Shared blocks must not be copied with their light meanwhile. Blocks that ever had
// colored light may keep its format, which region files refuse.
bool VoxelTerrain::may_light_be_written() const {
	if (_light_enabled || _colored_light_was_computed) {
		return true;
	}
	for (const LightRunningTask &task : _light_tasks) {
		if (!task.output->finished) {
			return true;
		}
	}
	return false;
}

uint8_t VoxelTerrain::exclude_computed_light(uint8_t channels_mask) const {
	return may_light_be_written() ? (channels_mask & ~(1 << light::CHANNEL)) : channels_mask;
}

// Fork patch: occlusion culling

void VoxelTerrain::set_occlusion_culling_enabled(bool enable) {
	if (enable == _occlusion_culling_enabled) {
		return;
	}
	_occlusion_culling_enabled = enable;
	_occlusion_culling_dirty = true;
	if (!enable) {
		set_all_mesh_blocks_occlusion_visible();
	}
}

bool VoxelTerrain::is_occlusion_culling_enabled() const {
	return _occlusion_culling_enabled;
}

void VoxelTerrain::set_occlusion_culling_keep_shadows(bool enable) {
	if (enable == _occlusion_culling_keep_shadows) {
		return;
	}
	_occlusion_culling_keep_shadows = enable;
	_mesh_map.for_each_block([this](VoxelMeshBlockVT &block) { update_mesh_block_visibility(block); });
}

bool VoxelTerrain::is_occlusion_culling_keep_shadows() const {
	return _occlusion_culling_keep_shadows;
}

void VoxelTerrain::set_occlusion_culling_camera_path(NodePath path) {
	_occlusion_culling_camera_path = path;
	_occlusion_culling_dirty = true;
	_occlusion_culling_has_prev_camera_position = false;
}

NodePath VoxelTerrain::get_occlusion_culling_camera_path() const {
	return _occlusion_culling_camera_path;
}

void VoxelTerrain::update_mesh_block_visibility(VoxelMeshBlockVT &block) const {
	// The camera cannot see a culled block, but it may see the shadow it casts
	const bool shadows_only = !block.occlusion_visible && _occlusion_culling_keep_shadows &&
			get_shadow_casting() != GeometryInstance3D::SHADOW_CASTING_SETTING_OFF;
	block.set_shadows_only(shadows_only);
	block.set_visible(block.mesh_viewers.get() > 0 && (block.occlusion_visible || shadows_only));
}

void VoxelTerrain::set_all_mesh_blocks_occlusion_visible() {
	_mesh_map.for_each_block([this](VoxelMeshBlockVT &block) {
		if (!block.occlusion_visible) {
			block.occlusion_visible = true;
			update_mesh_block_visibility(block);
		}
	});
	_occlusion_culling_has_prev_camera_position = false;
	_occlusion_culling_active = false;
	// The grid's culled states no longer match
	_occlusion_culling_dirty = true;
}

// Gets the point every view ray of the camera starts from. Returns false if there is none.
bool VoxelTerrain::get_occlusion_culling_viewpoint(Vector3 &out_position) const {
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		// The editor renders the scene with its own cameras, which nodes of the edited scene cannot follow reliably
		return false;
	}
#endif
	const Camera3D *camera = nullptr;
	if (_occlusion_culling_camera_path.is_empty()) {
		const Viewport *viewport = get_viewport();
		if (viewport != nullptr) {
			camera = viewport->get_camera_3d();
		}
	} else {
		camera = Object::cast_to<Camera3D>(get_node_or_null(_occlusion_culling_camera_path));
	}
	if (camera == nullptr || !camera->is_inside_tree()) {
		return false;
	}
	const Camera3D::ProjectionType projection = camera->get_projection();
	if (projection != Camera3D::PROJECTION_PERSPECTIVE && projection != Camera3D::PROJECTION_FRUSTUM) {
		// The rays of an orthogonal camera are parallel
		return false;
	}
	// Not the node's origin: the camera may have offsets
	out_position = camera->get_camera_transform().origin;
	return true;
}

namespace {
// Connections of a mesh block as seen by occlusion culling. A block no viewer draws (only its collision is used, or it
// waits to be freed) cannot hide anything.
inline uint16_t get_occlusion_culling_connectivity(const VoxelMeshBlockVT &block) {
	return block.mesh_viewers.get() > 0 ? block.connectivity_mask : blocky::CONNECTIVITY_ALL;
}
} // namespace

// Gets the box around the mesh blocks requested by viewers. All drawn mesh blocks are in it.
Box3i VoxelTerrain::get_viewers_mesh_box() const {
	Box3i box;
	for (const PairedViewer &viewer : _paired_viewers) {
		const Box3i &mesh_box = viewer.state.mesh_box;
		if (mesh_box.is_empty()) {
			continue;
		}
		if (box.is_empty()) {
			box = mesh_box;
		} else {
			box.merge_with(mesh_box);
		}
	}
	return box;
}

void VoxelTerrain::process_occlusion_culling() {
	ZN_PROFILE_SCOPE();

	if (!_occlusion_culling_enabled) {
		return;
	}

	ProfilingClock profiling_clock;

	Vector3 camera_position;
	if (!is_inside_tree() || !get_occlusion_culling_viewpoint(camera_position)) {
		// No usable camera: show everything
		if (_occlusion_culling_active) {
			set_all_mesh_blocks_occlusion_visible();
		}
		_stats.time_occlusion_culling = profiling_clock.restart();
		return;
	}

	const Vector3 local_position = get_global_transform().affine_inverse().xform(camera_position);
	const int block_size = get_mesh_block_size();

	// The flood starts from every block within a margin of the camera. The margin grows with how far the camera
	// moved since the last frame, so the block it moves into next is already shown, even when the camera moves after
	// this runs in the frame (no pop-in when entering a cave).
	real_t margin = 1.0;
	if (_occlusion_culling_has_prev_camera_position) {
		margin += math::min(
				local_position.distance_to(_occlusion_culling_prev_camera_position), static_cast<real_t>(block_size)
		);
	}
	_occlusion_culling_prev_camera_position = local_position;
	_occlusion_culling_has_prev_camera_position = true;
	_occlusion_culling_active = true;

	const Vector3 margin3(margin, margin, margin);
	// If the camera is too far away, seeds are moved closer, but still outside of any volume, so that the grid can be
	// computed around them without overflowing
	const Vector3i max_seed = Vector3iUtil::create(constants::MAX_VOLUME_EXTENT);
	const Vector3i seed_min =
			math::clamp(math::floor_to_int((local_position - margin3) / block_size), -max_seed, max_seed);
	const Vector3i seed_max =
			math::clamp(math::floor_to_int((local_position + margin3) / block_size), -max_seed, max_seed);

	// The grid covers the blocks the camera can see at most (within the view distance, and the visibility range if
	// there is one), clipped to the box of the viewers: blocks outside of it are not culled. A straight line between
	// two points of a box stays in it, so the search misses nothing by staying in the box the camera is in.
	int64_t view_distance_voxels = _max_view_distance_voxels;
	if (_mesh_visibility_range > 0) {
		view_distance_voxels =
				math::min(view_distance_voxels, static_cast<int64_t>(_mesh_visibility_range) * block_size + block_size);
	}
	const int radius = static_cast<int>((view_distance_voxels + block_size - 1) / block_size + 1);
	const Vector3i grid_origin = seed_min - Vector3iUtil::create(radius);
	Box3i grid_box(grid_origin, seed_max + Vector3iUtil::create(radius + 1) - grid_origin);
	grid_box = grid_box.clipped(get_viewers_mesh_box());

	MeshBlockVisibilityGrid &grid = _occlusion_culling_grid;
	bool flood = false;

	if (_occlusion_culling_dirty) {
		// Rebuild the grid from the mesh blocks
		_occlusion_culling_dirty = false;
		grid.reset(grid_box.position, grid_box.size);
		_mesh_map.for_each_block([this, &grid](VoxelMeshBlockVT &block) {
			if (grid.contains(block.position)) {
				grid.set_block(block.position, get_occlusion_culling_connectivity(block), !block.occlusion_visible);
			} else if (!block.occlusion_visible) {
				block.occlusion_visible = true;
				update_mesh_block_visibility(block);
			}
		});
		flood = true;

	} else if (grid_box.position != grid.get_origin() || grid_box.size != grid.get_size()) {
		// The camera or a viewer moved to other blocks: move the grid, and fill the cells it did not cover
		const Box3i prev_box(grid.get_origin(), grid.get_size());
		grid.reframe(grid_box.position, grid_box.size);
		if (Vector3iUtil::get_volume_u64(grid_box.size) -
					Vector3iUtil::get_volume_u64(grid_box.clipped(prev_box).size) >
			_mesh_map.get_block_count()) {
			_mesh_map.for_each_block([&grid, &prev_box](const VoxelMeshBlockVT &block) {
				if (!prev_box.contains(block.position)) {
					grid.set_block(block.position, get_occlusion_culling_connectivity(block));
				}
			});
		} else {
			grid_box.difference(prev_box, [this, &grid](const Box3i new_cells) {
				new_cells.for_each_cell([this, &grid](const Vector3i bpos) {
					const VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);
					if (block != nullptr) {
						// Blocks outside of the grid are never culled
						grid.set_block(bpos, get_occlusion_culling_connectivity(*block));
					}
				});
			});
		}
		flood = true;

	} else if (seed_min != _occlusion_culling_seed_min || seed_max != _occlusion_culling_seed_max) {
		flood = true;

	} else if (grid.is_stale()) {
		// Blocks were added or lost connections since the last flood. Removed blocks and new connections are applied
		// as they come (the grid does it); what can only hide more blocks waits, so that streaming (each new block
		// loses connections when it is first meshed) does not run a flood every frame: floods then take at most
		// about 5% of the time, and run at least every `OCCLUSION_CULLING_STALE_FLOOD_INTERVAL_USEC`.
		const uint64_t now = Time::get_singleton()->get_ticks_usec();
		const uint64_t interval = math::min(
				OCCLUSION_CULLING_STALE_FLOOD_INTERVAL_USEC, 20 * _occlusion_culling_last_flood_duration_usec
		);
		flood = now - _occlusion_culling_last_flood_usec >= interval;
	}

	// If the camera is not in a block (it may be outside of all of them), show everything
	const Vector3i camera_block = math::clamp(math::floor_to_int(local_position / block_size), -max_seed, max_seed);
	const bool show_all = !grid.has_block(camera_block);
	if (show_all != _occlusion_culling_show_all) {
		_occlusion_culling_show_all = show_all;
		flood = true;
	}

	if (show_all) {
		// The result of a search would not be used. One runs when this ends, since `show_all` changes then.
		grid.update_culling(true);

	} else if (flood) {
		_occlusion_culling_seed_min = seed_min;
		_occlusion_culling_seed_max = seed_max;
		const uint64_t flood_start = Time::get_singleton()->get_ticks_usec();
		grid.flood(seed_min, seed_max);
		grid.update_culling(false);
		_occlusion_culling_last_flood_usec = Time::get_singleton()->get_ticks_usec();
		_occlusion_culling_last_flood_duration_usec = _occlusion_culling_last_flood_usec - flood_start;
	}

	// Apply the blocks whose culling changed, by floods or by block changes since the last frame
	for (const Vector3i bpos : grid.get_changes()) {
		VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);
		if (block == nullptr) {
			continue;
		}
		const bool visible = !grid.is_culled(bpos);
		if (visible != block->occlusion_visible) {
			block->occlusion_visible = visible;
			update_mesh_block_visibility(*block);
		}
	}
	grid.clear_changes();

	_stats.time_occlusion_culling = profiling_clock.restart();
}

// Fork patch: occlusion culling. Keeps the grid up to date with mesh block changes between floods.
void VoxelTerrain::update_occlusion_culling_block(const VoxelMeshBlockVT &block) {
	if (_occlusion_culling_enabled && !_occlusion_culling_dirty) {
		_occlusion_culling_grid.update_block(block.position, get_occlusion_culling_connectivity(block));
	}
}

namespace {
// Fork patch: lighting regions are columns of this many data blocks along X and Z
static constexpr int LIGHT_REGION_SIZE_PO2 = 3;
// Most blocks a lighting task lights, so results come back often and blocks near viewers go first
static constexpr unsigned int LIGHT_TASK_MAX_BLOCKS = 64;
// How long the mesh update of an edit waits for its light
static constexpr uint64_t LIGHT_EDIT_MESH_DELAY_USEC = 100000;
// How many times edits can be lit instead of the blocks waiting in a region, before these go first
static constexpr uint32_t LIGHT_MAX_TIMES_PASSED_BY_EDITS = 4;

inline Vector3i get_light_region_key(Vector3i bpos) {
	return Vector3i(bpos.x >> LIGHT_REGION_SIZE_PO2, 0, bpos.z >> LIGHT_REGION_SIZE_PO2);
}

inline bool light_footprints_overlap(const Box3i &a, const Box3i &b) {
	return a.position.x < b.position.x + b.size.x && b.position.x < a.position.x + a.size.x &&
			a.position.z < b.position.z + b.size.z && b.position.z < a.position.z + a.size.z;
}
} // namespace

void VoxelTerrain::queue_light_block(Vector3i bpos) {
	_light_queues[get_light_region_key(bpos)].blocks.push_back(bpos);
	++_light_queued_count;
	++_light_unlit_blocks[bpos];
}

// The block was lit, or does not need to be anymore. To be called once for each time it was queued.
void VoxelTerrain::unqueue_light_block(Vector3i bpos) {
	auto it = _light_unlit_blocks.find(bpos);
	if (it != _light_unlit_blocks.end()) {
		if (it->second <= 1) {
			_light_unlit_blocks.erase(it);
		} else {
			--it->second;
		}
	}
}

// Relights an edited box, then updates its meshes.
void VoxelTerrain::queue_light_box(Box3i box_in_voxels, StdVector<Vector3i> blocks_to_mesh) {
	const Vector3i bpos = box_in_voxels.position >> get_data_block_size_pow2();
	LightRegionQueue &queue = _light_queues[get_light_region_key(bpos)];
	queue.boxes.push_back(box_in_voxels);
	++_light_queued_count;
	const uint32_t id = _light_next_edit_id++;
	queue.edits_to_mesh.push_back(id);
	_light_edits_to_mesh[id] = LightEditToMesh{ box_in_voxels,
												std::move(blocks_to_mesh),
												Time::get_singleton()->get_ticks_usec() + LIGHT_EDIT_MESH_DELAY_USEC };
}

// Lights everything again if the light properties of the models changed (library baked or replaced).
void VoxelTerrain::update_light_table() {
	light::LightTable table;
	table.colored = _colored_light_enabled;
	if (get_light_table(_mesher.ptr(), table, _light_table_bake_id) && !(table == _light_table)) {
		_light_table = std::move(table);
		relight_all_blocks();
	}
}

// Colored light needs an option of the terrain, which computes it, and one of the mesher, which writes it.
bool VoxelTerrain::has_colored_light_mismatch() const {
	const VoxelMesherBlocky *blocky_mesher = Object::cast_to<VoxelMesherBlocky>(_mesher.ptr());
	return blocky_mesher != nullptr && _light_enabled && blocky_mesher->is_light_enabled() &&
			blocky_mesher->is_colored_light_enabled() != _colored_light_enabled;
}

// Done while processing, because scripts set the options one after the other. The editor shows a configuration warning
// instead.
void VoxelTerrain::report_colored_light_mismatch() {
	if (_colored_light_mismatch_was_reported || !has_colored_light_mismatch() ||
		Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	_colored_light_mismatch_was_reported = true;
	ZN_PRINT_WARNING(
			_colored_light_enabled ? "VoxelTerrain: `colored_light_enabled` is on, but not in the mesher. Meshes get "
									 "light without color."
								   : "VoxelTerrain: `colored_light_enabled` is off, but on in the mesher. Meshes get "
									 "white block light."
	);
}

void VoxelTerrain::relight_all_blocks() {
	// Replaces what was waiting. Tasks in progress may use previous light properties, but all they touch is lit again
	// after them.
	for (const auto &it : _light_queues) {
		for (const Vector3i bpos : it.second.blocks) {
			unqueue_light_block(bpos);
		}
	}
	_light_queues.clear();
	_light_queued_count = 0;
	_data->for_each_block_position([this](Vector3i bpos) { queue_light_block(bpos); });
}

// Meshes the edits whose light takes too long.
void VoxelTerrain::mesh_late_light_edits() {
	if (_light_edits_to_mesh.empty()) {
		return;
	}
	const uint64_t now = Time::get_singleton()->get_ticks_usec();
	for (auto it = _light_edits_to_mesh.begin(); it != _light_edits_to_mesh.end();) {
		if (now >= it->second.deadline_usec) {
			schedule_mesh_updates_of_edit(it->second.box, to_span(it->second.blocks_to_mesh));
			it = _light_edits_to_mesh.erase(it);
		} else {
			++it;
		}
	}
}

void VoxelTerrain::cancel_light() {
	for (LightRunningTask &task : _light_tasks) {
		task.output->cancelled = true;
	}
	// Cancelled tasks stay in `_light_tasks` until they end, as they may still be writing light: tasks started
	// meanwhile must not touch the same blocks
	_light_queues.clear();
	_light_edits_to_mesh.clear();
	_light_queued_count = 0;
	_light_unlit_blocks.clear();
	_light_signal_queue.clear();
	_light_signal_queue_head = 0;
}

bool VoxelTerrain::is_light_pending_in_area(const Box3i &data_blocks_box) const {
	if (_light_unlit_blocks.empty()) {
		return false;
	}
	// Fork patch: blocks outside the bounds are unloaded, even if they are still in the queue
	const Box3i box = data_blocks_box.clipped(_data->get_bounds().downscaled(get_data_block_size()));
	bool pending = false;
	box.for_each_cell([this, &pending](Vector3i bpos) {
		if (!pending && _light_unlit_blocks.find(bpos) != _light_unlit_blocks.end()) {
			pending = true;
		}
	});
	return pending;
}

void VoxelTerrain::process_light() {
	ZN_PROFILE_SCOPE();
	if (!_light_enabled) {
		_stats.time_process_light = 0;
		return;
	}
	ProfilingClock profiling_clock;
	update_light_table();
	report_colored_light_mismatch();
	process_light_results();
	start_light_tasks();
	mesh_late_light_edits();
	emit_queued_light_signals();
	_stats.time_process_light = profiling_clock.get_elapsed_microseconds();
}

// Collects the finished lighting tasks: meshes the blocks they lit and remeshes those whose light changed.
void VoxelTerrain::process_light_results() {
	ZN_PROFILE_SCOPE();
	StdVector<Vector3i> lit_blocks;
	StdVector<Vector3i> changed_blocks;
	StdVector<LightEditToMesh> edits;
	for (size_t i = 0; i < _light_tasks.size();) {
		const std::shared_ptr<VoxelTerrainLightTaskOutput> &output = _light_tasks[i].output;
		if (!output->finished) {
			++i;
			continue;
		}
		if (!output->cancelled) {
			++_stats.light_tasks;
			_stats.light_task_usec_total += output->run_usec;
			_stats.light_task_usec_max = math::max(_stats.light_task_usec_max, output->run_usec);
			_stats.light_blocks_lit += output->lit_blocks.size();
			lit_blocks.insert(lit_blocks.end(), output->lit_blocks.begin(), output->lit_blocks.end());
			changed_blocks.insert(changed_blocks.end(), output->changed_blocks.begin(), output->changed_blocks.end());
			for (const uint32_t id : _light_tasks[i].edits_to_mesh) {
				auto it = _light_edits_to_mesh.find(id);
				if (it != _light_edits_to_mesh.end()) {
					edits.push_back(std::move(it->second));
					_light_edits_to_mesh.erase(it);
				}
			}
		}
		_light_tasks[i] = std::move(_light_tasks.back());
		_light_tasks.pop_back();
	}
	for (const Vector3i bpos : lit_blocks) {
		unqueue_light_block(bpos);
	}
	for (const LightEditToMesh &edit : edits) {
		schedule_mesh_updates_of_edit(edit.box, to_span(edit.blocks_to_mesh));
	}
	if (lit_blocks.empty() && changed_blocks.empty()) {
		return;
	}

	// The lit blocks and the blocks whose light changed, once each
	StdVector<Vector3i> &blocks = lit_blocks;
	blocks.insert(blocks.end(), changed_blocks.begin(), changed_blocks.end());
	const auto less = [](const Vector3i &a, const Vector3i &b) {
		return a.x != b.x ? a.x < b.x : (a.y != b.y ? a.y < b.y : a.z < b.z);
	};
	std::sort(blocks.begin(), blocks.end(), less);
	blocks.erase(std::unique(blocks.begin(), blocks.end()), blocks.end());

	// Mesh blocks to (re)mesh, once each. Padded by one voxel like `try_schedule_mesh_update_from_data`.
	if (_mesher.is_valid()) {
		const int bs = get_data_block_size();
		const int mesh_bs = get_mesh_block_size();
		// If meshes don't show light, only those that were waiting for it need an update
		const bool light_in_meshes = (_mesher->get_used_channels_mask() & (1 << light::CHANNEL)) != 0;
		StdVector<Vector3i> mesh_positions;
		for (const Vector3i bpos : blocks) {
			Box3i(bpos * bs, Vector3iUtil::create(bs))
					.padded(1)
					.downscaled(mesh_bs)
					.for_each_cell([&mesh_positions](Vector3i mpos) { mesh_positions.push_back(mpos); });
		}
		std::sort(mesh_positions.begin(), mesh_positions.end(), less);
		mesh_positions.erase(std::unique(mesh_positions.begin(), mesh_positions.end()), mesh_positions.end());
		for (const Vector3i mpos : mesh_positions) {
			VoxelMeshBlockVT *block = _mesh_map.get_block(mpos);
			if (block != nullptr && (light_in_meshes || block->is_waiting_for_light)) {
				try_schedule_mesh_update(*block);
			}
		}
	}

	// Tell scripts which blocks have new light, over the next frames (see `emit_queued_light_signals`)
	if (has_connections(VoxelStringNames::get_singleton().block_light_changed)) {
		_light_signal_queue.insert(_light_signal_queue.end(), blocks.begin(), blocks.end());
	}
}

// Starts lighting tasks for the queued blocks and boxes, edits first, then the nearest regions, several at once as long
// as the parts of the terrain they touch don't overlap.
void VoxelTerrain::start_light_tasks() {
	ZN_PROFILE_SCOPE();
	if (_light_queues.empty()) {
		return;
	}
	const unsigned int max_tasks = math::max(1, (VoxelEngine::get_singleton().get_thread_count() + 1) / 2);
	if (_light_tasks.size() >= max_tasks) {
		return;
	}

	const int bs_po2 = get_data_block_size_pow2();
	const int padding = light::get_relight_padding_in_blocks(get_data_block_size());

	// Viewer positions in data blocks, all at height 0: regions are whole columns and are lit from the top down, so
	// only the horizontal distance to them matters. Otherwise, a region could seem far because its blocks are above or
	// below.
	StdVector<Vector3i> viewer_positions;
	for (const PairedViewer &viewer : _paired_viewers) {
		const Vector3i vpos = viewer.state.local_position_voxels >> bs_po2;
		viewer_positions.push_back(Vector3i(vpos.x, 0, vpos.z));
	}
	const auto distance_sq = [&viewer_positions](Vector3i bpos) {
		int64_t d = std::numeric_limits<int64_t>::max();
		for (const Vector3i vpos : viewer_positions) {
			d = math::min(d, (bpos - vpos).length_squared());
		}
		return viewer_positions.empty() ? 0 : d;
	};
	const auto get_nearest_viewer_index = [&viewer_positions](Vector3i bpos) {
		size_t nearest_index = 0;
		for (size_t i = 1; i < viewer_positions.size(); ++i) {
			if ((bpos - viewer_positions[i]).length_squared() <
				(bpos - viewer_positions[nearest_index]).length_squared()) {
				nearest_index = i;
			}
		}
		return nearest_index;
	};

	// Columns of blocks a task reads and writes to light blocks of a region: the region's columns, padded
	const auto get_region_footprint = [padding](Vector3i key) {
		const int region_size = 1 << LIGHT_REGION_SIZE_PO2;
		return Box3i(key * region_size, Vector3i(region_size, 1, region_size)).padded(padding);
	};
	// Tells if nothing above a block is still to be loaded or lit
	const auto is_block_above_done = [this](Vector3i bpos) {
		const Vector3i above = bpos + Vector3i(0, 1, 0);
		// Blocks that the stream can't read might never load
		return _light_unlit_blocks.find(above) == _light_unlit_blocks.end() &&
				(_loading_blocks.find(above) == _loading_blocks.end() || _unreadable_blocks.has(above));
	};
	const auto has_ready_blocks = [&is_block_above_done](const LightRegionQueue &queue) {
		return std::find_if(queue.blocks.begin(), queue.blocks.end(), is_block_above_done) != queue.blocks.end();
	};

	// Regions by priority: those that edits passed too often, then edits from the oldest, then the nearest
	enum CandidateType { CANDIDATE_OVERDUE, CANDIDATE_EDITED, CANDIDATE_WAITING };
	struct Candidate {
		CandidateType type;
		int64_t priority;
		Vector3i key;
		size_t nearest_viewer_index;
	};
	StdVector<Candidate> candidates;
	const int region_half = (1 << LIGHT_REGION_SIZE_PO2) / 2;
	for (const auto &it : _light_queues) {
		const Vector3i key = it.first;
		const Vector3i center = key * (1 << LIGHT_REGION_SIZE_PO2) + Vector3i(region_half, 0, region_half);
		CandidateType type = CANDIDATE_EDITED;
		int64_t priority = 0;
		if (it.second.boxes.empty()) {
			type = it.second.times_passed_by_edits >= LIGHT_MAX_TIMES_PASSED_BY_EDITS ? CANDIDATE_OVERDUE
																					  : CANDIDATE_WAITING;
			priority = distance_sq(center);
		} else {
			// Each box was queued with an id, in increasing order. The difference also works when ids wrap around.
			const uint32_t age = _light_next_edit_id - it.second.edits_to_mesh.front();
			priority = -int64_t(age);
		}
		candidates.push_back(Candidate{ type, priority, key, get_nearest_viewer_index(center) });
	}
	std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
		if (a.type != b.type) {
			return a.type < b.type;
		}
		if (a.priority != b.priority) {
			return a.priority < b.priority;
		}
		return a.key < b.key;
	});

	// Parts of the terrain kept free for edits, overdue regions, and the nearest region of each viewer, that wait for
	// running tasks. Otherwise, less important regions around them could start again and again, and they would wait
	// until these are all lit.
	StdVector<Box3i> reserved_footprints;
	// For each viewer, whether the nearest region with blocks that can be lit now was found, among the regions no other
	// viewer is closer to. Only that one is kept free, so other tasks can still run at the same time.
	StdVector<bool> found_nearest_regions;
	found_nearest_regions.resize(math::max<size_t>(viewer_positions.size(), 1), false);
	StdVector<Box3i> started_edit_footprints;
	StdVector<Vector3i> missing_blocks;

	for (const Candidate &candidate : candidates) {
		if (_light_tasks.size() >= max_tasks) {
			break;
		}
		auto it = _light_queues.find(candidate.key);
		ZN_ASSERT_CONTINUE(it != _light_queues.end());
		LightRegionQueue &queue = it->second;

		// Columns of blocks the task reads and writes: those of the region and those of the edited boxes
		Box3i footprint = get_region_footprint(candidate.key);
		for (const Box3i &box : queue.boxes) {
			footprint.merge_with(box.downscaled(get_data_block_size()).padded(padding));
		}
		bool overlaps = false;
		bool overlaps_task_without_edits = false;
		for (const LightRunningTask &running : _light_tasks) {
			if (light_footprints_overlap(running.footprint, footprint)) {
				overlaps = true;
				if (running.edits_to_mesh.empty()) {
					overlaps_task_without_edits = true;
					break;
				}
			}
		}
		if (overlaps) {
			if (candidate.type != CANDIDATE_WAITING) {
				reserved_footprints.push_back(footprint);
			} else if (!found_nearest_regions[candidate.nearest_viewer_index] && has_ready_blocks(queue)) {
				found_nearest_regions[candidate.nearest_viewer_index] = true;
				// If it only waits for edits, regions beyond can be lit meanwhile: how often edits go first is limited
				if (overlaps_task_without_edits) {
					reserved_footprints.push_back(footprint);
				}
			}
			continue;
		}
		// Edits only waiting for older edits reserve nothing: they get their turn when they are the oldest
		for (const Box3i &reserved : reserved_footprints) {
			if (light_footprints_overlap(reserved, footprint)) {
				overlaps = true;
				break;
			}
		}
		if (overlaps) {
			continue;
		}

		// Blocks that unloaded meanwhile don't need light
		missing_blocks.clear();
		_data->get_missing_blocks(to_span(queue.blocks), 0, missing_blocks);
		if (!missing_blocks.empty()) {
			// They are in the same order as in the queue
			size_t kept_count = 0;
			size_t missing_index = 0;
			for (const Vector3i bpos : queue.blocks) {
				if (missing_index < missing_blocks.size() && bpos == missing_blocks[missing_index]) {
					unqueue_light_block(bpos);
					++missing_index;
				} else {
					queue.blocks[kept_count] = bpos;
					++kept_count;
				}
			}
			queue.blocks.resize(kept_count);
			_light_queued_count -= missing_blocks.size();
		}
		if (queue.blocks.empty() && queue.boxes.empty()) {
			_light_queues.erase(it);
			continue;
		}

		// Blocks that can be lit now. A block waits for the block above it while that one is loading or waiting
		// for light, so it is not lit as if under open sky and relit when the block above arrives (which relights
		// everything below). From the top down, so a column ready at once is lit in one task.
		std::sort(queue.blocks.begin(), queue.blocks.end(), [](const Vector3i &a, const Vector3i &b) {
			return a.y > b.y;
		});
		StdUnorderedSet<Vector3i> ready_set;
		StdVector<Vector3i> ready;
		for (const Vector3i bpos : queue.blocks) {
			const Vector3i above = bpos + Vector3i(0, 1, 0);
			const bool is_ready = ready_set.find(above) != ready_set.end() || is_block_above_done(bpos);
			if (is_ready && ready_set.insert(bpos).second) {
				ready.push_back(bpos);
			}
		}
		if (ready.empty() && queue.boxes.empty()) {
			// Not waiting because of edits
			queue.times_passed_by_edits = 0;
			continue;
		}

		// The ready blocks of the nearest columns, each column from the top down, so a block is never taken without
		// a ready block above it
		if (ready.size() > LIGHT_TASK_MAX_BLOCKS) {
			std::sort(ready.begin(), ready.end(), [&distance_sq](const Vector3i &a, const Vector3i &b) {
				const int64_t da = distance_sq(Vector3i(a.x, 0, a.z));
				const int64_t db = distance_sq(Vector3i(b.x, 0, b.z));
				if (da != db) {
					return da < db;
				}
				if (a.x != b.x || a.z != b.z) {
					return a.x != b.x ? a.x < b.x : a.z < b.z;
				}
				return a.y > b.y;
			});
			ready.resize(LIGHT_TASK_MAX_BLOCKS);
		}
		StdUnorderedSet<Vector3i> taken_set(ready.begin(), ready.end());

		VoxelTerrainLightTask *task = ZN_NEW(VoxelTerrainLightTask);
		task->data = _data;
		task->table = _light_table;
		task->use_surface_heights = _light_surface_heights_enabled;
		// Taken blocks leave the queue, each queued copy of them (a block queued twice is lit twice, as the count in
		// `_light_unlit_blocks` goes down once per lighting)
		for (size_t i = 0; i < queue.blocks.size();) {
			if (taken_set.find(queue.blocks[i]) != taken_set.end()) {
				task->blocks.push_back(queue.blocks[i]);
				queue.blocks[i] = queue.blocks.back();
				queue.blocks.pop_back();
			} else {
				++i;
			}
		}
		const size_t block_count = task->blocks.size();
		// From the top down: a block lit before the blocks below it saves relighting them as if under open sky
		std::sort(task->blocks.begin(), task->blocks.end(), [](const Vector3i &a, const Vector3i &b) {
			return a.y > b.y;
		});
		task->boxes = std::move(queue.boxes);
		queue.boxes.clear();
		// Blocks waiting for light in the task's columns: those of the task and those still queued (blocks of other
		// tasks are outside, as footprints don't overlap)
		task->unlit_blocks.insert(task->blocks.begin(), task->blocks.end());
		for (int rz = footprint.position.z >> LIGHT_REGION_SIZE_PO2;
			 rz <= (footprint.position.z + footprint.size.z - 1) >> LIGHT_REGION_SIZE_PO2;
			 ++rz) {
			for (int rx = footprint.position.x >> LIGHT_REGION_SIZE_PO2;
				 rx <= (footprint.position.x + footprint.size.x - 1) >> LIGHT_REGION_SIZE_PO2;
				 ++rx) {
				auto rit = _light_queues.find(Vector3i(rx, 0, rz));
				if (rit == _light_queues.end()) {
					continue;
				}
				for (const Vector3i bpos : rit->second.blocks) {
					if (bpos.x >= footprint.position.x && bpos.z >= footprint.position.z &&
						bpos.x < footprint.position.x + footprint.size.x &&
						bpos.z < footprint.position.z + footprint.size.z) {
						task->unlit_blocks.insert(bpos);
					}
				}
			}
		}
		_light_queued_count -= block_count + task->boxes.size();
		task->output = make_shared_instance<VoxelTerrainLightTaskOutput>();
		_light_tasks.push_back(LightRunningTask{ task->output, footprint, std::move(queue.edits_to_mesh) });
		queue.edits_to_mesh.clear();
		queue.times_passed_by_edits = 0;
		if (candidate.type == CANDIDATE_EDITED) {
			started_edit_footprints.push_back(footprint);
		} else if (candidate.type == CANDIDATE_WAITING) {
			found_nearest_regions[candidate.nearest_viewer_index] = true;
		}
		if (queue.blocks.empty()) {
			_light_queues.erase(it);
		}
		VoxelEngine::get_singleton().push_async_task(task);
	}

	if (started_edit_footprints.empty()) {
		return;
	}
	// Count the regions that edits passed: those whose blocks would be next if there were no edits, but have to wait
	// for the edits just started. Regions that wait for nearer ones are not counted, so loading does not delay edits
	// more often than needed. Without this, regions beside one that is edited all the time would never be lit.
	const auto overlaps_any = [](const StdVector<Box3i> &footprints, const Box3i &footprint) {
		for (const Box3i &other : footprints) {
			if (light_footprints_overlap(other, footprint)) {
				return true;
			}
		}
		return false;
	};
	StdVector<Box3i> running_footprints;
	for (const LightRunningTask &running : _light_tasks) {
		running_footprints.push_back(running.footprint);
	}
	StdVector<Box3i> next_footprints;
	for (const Candidate &candidate : candidates) {
		if (next_footprints.size() >= max_tasks) {
			break;
		}
		if (candidate.type == CANDIDATE_EDITED) {
			continue;
		}
		auto it = _light_queues.find(candidate.key);
		if (it == _light_queues.end()) {
			continue;
		}
		const Box3i footprint = get_region_footprint(candidate.key);
		if (overlaps_any(next_footprints, footprint)) {
			continue;
		}
		LightRegionQueue &queue = it->second;
		if (!has_ready_blocks(queue)) {
			continue;
		}
		next_footprints.push_back(footprint);
		// Either edits are lit in its way, or they took the last task it could have had
		if (overlaps_any(started_edit_footprints, footprint) ||
			(_light_tasks.size() >= max_tasks && !overlaps_any(running_footprints, footprint))) {
			++queue.times_passed_by_edits;
		}
	}
}

// Emits `block_light_changed` for the blocks lit by finished tasks, within a time budget per frame.
void VoxelTerrain::emit_queued_light_signals() {
	ZN_PROFILE_SCOPE();
	if (_light_signal_queue_head >= _light_signal_queue.size()) {
		return;
	}
	const uint64_t budget_usec = VoxelEngine::get_singleton().get_main_thread_time_budget_usec() / 16;
	ProfilingClock clock;
	const StringName &signal_name = VoxelStringNames::get_singleton().block_light_changed;
	while (_light_signal_queue_head < _light_signal_queue.size()) {
		const Vector3i bpos = _light_signal_queue[_light_signal_queue_head];
		++_light_signal_queue_head;
		if (_data->has_block(bpos, 0)) {
			emit_signal(signal_name, bpos);
			if (clock.get_elapsed_microseconds() >= budget_usec) {
				break;
			}
		}
	}
	if (_light_signal_queue_head >= _light_signal_queue.size()) {
		_light_signal_queue.clear();
		_light_signal_queue_head = 0;
	}
}

void VoxelTerrain::try_schedule_mesh_update(VoxelMeshBlockVT &mesh_block) {
	ZN_PROFILE_SCOPE();
	if (mesh_block.is_in_update_list) {
		// Already in the list
		return;
	}
	if (mesh_block.mesh_viewers.get() == 0 && mesh_block.collision_viewers.get() == 0) {
		// No viewers want mesh on this block (why even call this function then?)
		return;
	}

	const int render_to_data_factor = get_mesh_block_size() / get_data_block_size();

	const Box3i data_box =
			Box3i(mesh_block.position * render_to_data_factor, Vector3iUtil::create(render_to_data_factor)).padded(1);

	// If we get an empty box at this point, something is wrong with the caller
	ZN_ASSERT_RETURN(!data_box.is_empty());

	const bool data_available = _data->has_all_blocks_in_area(data_box, 0);

	if (data_available && _light_enabled && is_light_pending_in_area(data_box)) {
		// Fork patch: mesh once the light is computed. The lighting task schedules it when done.
		mesh_block.is_waiting_for_light = true;
		return;
	}

	if (data_available) {
		// Regardless of if the updater is updating the block already,
		// the block could have been modified again so we schedule another update
		mesh_block.is_in_update_list = true;
		mesh_block.is_waiting_for_light = false;
		_blocks_pending_update.push_back(mesh_block.position);
	}
}

// Fork patch: when bounds shrink, light and meshes at the new edge were made with voxels that no longer exist, or
// meshes still wait for voxels that will not be loaded. When bounds grow, they update when the voxels around them are
// loaded.
void VoxelTerrain::update_blocks_at_changed_bounds() {
	const Box3i bounds_in_voxels = _data->get_bounds();
	if (bounds_in_voxels == _last_bounds_in_voxels) {
		return;
	}
	ZN_PROFILE_SCOPE();
	if (_last_bounds_in_voxels.is_empty()) {
		// First update, nothing was made with other bounds
		_last_bounds_in_voxels = bounds_in_voxels;
		return;
	}
	const Box3i old_bounds_in_blocks = _last_bounds_in_voxels.downscaled(get_data_block_size());
	const Box3i new_bounds_in_blocks = bounds_in_voxels.downscaled(get_data_block_size());
	_last_bounds_in_voxels = bounds_in_voxels;

	if (_light_enabled) {
		// Before meshes, so they wait for it. Lighting a block also updates the light that came through it.
		_data->for_each_block_position([this, old_bounds_in_blocks, new_bounds_in_blocks](const Vector3i bpos) {
			const Box3i old_box = Box3i(bpos, Vector3i(1, 1, 1)).padded(1).clipped(old_bounds_in_blocks);
			if (!new_bounds_in_blocks.contains(old_box)) {
				queue_light_block(bpos);
			}
		});
	}

	if (_mesher.is_null()) {
		return;
	}
	const int factor = get_mesh_block_size() / get_data_block_size();

	_mesh_map.for_each_block([this, old_bounds_in_blocks, new_bounds_in_blocks, factor](VoxelMeshBlockVT &block) {
		const Box3i data_box = Box3i(block.position * factor, Vector3iUtil::create(factor)).padded(1);
		if (data_box.clipped(old_bounds_in_blocks) != data_box.clipped(new_bounds_in_blocks)) {
			// Instances depend on the mesh, and some can be outside, or missing in the area that was added
			block.instancer_mesh_request = VoxelMeshBlockVT::NO_MESH_REQUEST;
#ifdef VOXEL_ENABLE_INSTANCER
			// If a part was cut off, instances have to go before edits see no ground there. Otherwise they stay until
			// the new mesh is there.
			// Without a mesh, there are no instances, unless they are kept since the last change.
			const Box3i old_box = data_box.padded(-1).clipped(old_bounds_in_blocks);
			if (_instancer != nullptr && block.mesh_viewers.get() > 0 &&
				(block.has_mesh() || _instancer->is_mesh_block_reloading(block.position, 0)) && !old_box.is_empty() &&
				!new_bounds_in_blocks.contains(old_box)) {
				_instancer->on_mesh_block_exit_before_reload(block.position, 0);
				block.is_instancer_exited = true;
			}
#endif
			try_schedule_mesh_update(block);
		}
	});
}

void VoxelTerrain::view_mesh_block(Vector3i bpos, bool mesh_flag, bool collision_flag) {
	if (mesh_flag == false && collision_flag == false) {
		// Why even call the function?
		return;
	}

	VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);

	if (block == nullptr) {
		// Create if not found
		block = ZN_NEW(VoxelMeshBlockVT(bpos, get_mesh_block_size()));
		block->set_world(get_world_3d());
		_mesh_map.set_block(bpos, block);
		// Fork patch: occlusion culling
		update_occlusion_culling_block(*block);
	}
	CRASH_COND(block == nullptr);

	if (mesh_flag) {
		block->mesh_viewers.add();
		if (block->mesh_viewers.get() == 1) {
			// Fork patch: occlusion culling. It can hide other blocks from now on
			update_occlusion_culling_block(*block);
		}
	}
	if (collision_flag) {
		if (block->collision_viewers.get() == 0 && _generate_collisions && !block->is_collision_enabled()) {
			// Fork patch: not usable until the next mesh update
			block->is_collision_outdated = true;
			block->collision_mesh_request = VoxelMeshBlockVT::NO_MESH_REQUEST;
		}
		block->collision_viewers.add();
	}

	// This is needed in case a viewer wants to view meshes in places data blocks are already present.
	// Before that, meshes were updated only when a data block was loaded or modified,
	// so changing block size or viewer flags did not make meshes appear.
	try_schedule_mesh_update(*block);

	// TODO this logic schedules a mesh update even if there is a mesh already. It hides the fact that mixing up
	// viewers with collisions and viewers without will not actually create colliders/meshes individually.

	// TODO viewers with varying flags during the game is not supported at the moment.
	// They have to be re-created, which may cause world re-load...
}

void VoxelTerrain::unview_mesh_block(Vector3i bpos, bool mesh_flag, bool collision_flag) {
	VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);
	// Mesh blocks are created on first view call,
	// so that would mean we unview one without viewing it in the first place
	ERR_FAIL_COND(block == nullptr);

	// Fork patch: hide the mesh and disable the collision right away, but free them (and the block) later under a
	// time budget, in `process_queued_unloads`. A viewer box change can drop hundreds of blocks at once.
	bool queue = false;

	if (mesh_flag) {
		block->mesh_viewers.remove();
		if (block->mesh_viewers.get() == 0) {
			// Mesh no longer required
			block->set_visible(false);
			queue = true;
			// Fork patch: occlusion culling. It no longer hides other blocks
			update_occlusion_culling_block(*block);
#ifdef VOXEL_ENABLE_INSTANCER
			// Instances go with the visual mesh
			if (_instancer != nullptr) {
				_instancer->on_mesh_block_exit(bpos, 0);
			}
#endif
			block->is_instancer_exited = true;
		}
	}

	if (collision_flag) {
		block->collision_viewers.remove();
		if (block->collision_viewers.get() == 0) {
			// Collision no longer required
			block->set_collision_enabled(false);
			block->is_collision_outdated = false;
			queue = true;
		}
	}

	// It's possible the block was added as the viewer moved, but did not have the time to receive its first mesh update
	if (block->is_loaded && block->mesh_viewers.get() == 0 && block->collision_viewers.get() == 0) {
		// If it is viewed again before it is freed, it has to be meshed again to count as loaded
		block->is_loaded = false;
		_mesh_blocks_exited_signals.push_back(bpos);
	}

	if (queue && !block->is_in_unload_queue) {
		block->is_in_unload_queue = true;
		_mesh_blocks_to_unload.push_back(bpos);
	}
}

// Fork patch
void VoxelTerrain::emit_queued_mesh_block_exited_signals() {
	// Not using iterators, in case a handler leads to more blocks being added
	for (unsigned int i = 0; i < _mesh_blocks_exited_signals.size(); ++i) {
		const Vector3i bpos = _mesh_blocks_exited_signals[i];
		emit_mesh_block_exited(bpos);
	}
	_mesh_blocks_exited_signals.clear();
}

// Fork patch
void VoxelTerrain::process_queued_unloads() {
	ZN_PROFILE_SCOPE();

	if (_mesh_blocks_to_unload_begin == _mesh_blocks_to_unload.size() &&
		_data_blocks_unloaded_signals_begin == _data_blocks_unloaded_signals.size()) {
		return;
	}

	// A sixteenth of the main-thread budget (0.5 ms by default). At least one signal is emitted per frame.
	const uint64_t budget_usec = VoxelEngine::get_singleton().get_main_thread_time_budget_usec() / 16;
	ProfilingClock clock;

	while (_data_blocks_unloaded_signals_begin < _data_blocks_unloaded_signals.size()) {
		const Vector3i bpos = _data_blocks_unloaded_signals[_data_blocks_unloaded_signals_begin];
		++_data_blocks_unloaded_signals_begin;
		// Not due anymore if it was emitted early, because the block was loaded again
		if (_data_blocks_unloaded_signals_due.erase(bpos) != 0) {
			emit_data_block_unloaded(bpos);
		}
		if (clock.get_elapsed_microseconds() >= budget_usec) {
			break;
		}
	}
	if (_data_blocks_unloaded_signals_begin == _data_blocks_unloaded_signals.size()) {
		_data_blocks_unloaded_signals.clear();
		_data_blocks_unloaded_signals_begin = 0;
	}

	// Mesh blocks get what the signals left of the budget. Whatever is left, a part of the backlog (at least one block)
	// is processed each frame, so the queue drains even if the budget is 0 or if signal handlers are slow.
	const unsigned int backlog_divider = 64;
	const unsigned int min_count = (_mesh_blocks_to_unload.size() - _mesh_blocks_to_unload_begin) / backlog_divider + 1;

	for (unsigned int count = 0; _mesh_blocks_to_unload_begin < _mesh_blocks_to_unload.size() &&
		 (count < min_count || clock.get_elapsed_microseconds() < budget_usec);
		 ++count) {
		const Vector3i bpos = _mesh_blocks_to_unload[_mesh_blocks_to_unload_begin];
		++_mesh_blocks_to_unload_begin;

		VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);
		if (block == nullptr || !block->is_in_unload_queue) {
			continue;
		}
		block->is_in_unload_queue = false;

		// Viewers may have come back since it was queued
		const bool mesh_unused = block->mesh_viewers.get() == 0;
		const bool collision_unused = block->collision_viewers.get() == 0;
		if (mesh_unused && collision_unused) {
			unload_mesh_block(bpos);
		} else if (mesh_unused) {
			block->drop_mesh();
		} else if (collision_unused) {
			block->drop_collision();
		}
	}
	if (_mesh_blocks_to_unload_begin == _mesh_blocks_to_unload.size()) {
		_mesh_blocks_to_unload.clear();
		_mesh_blocks_to_unload_begin = 0;
	}
}

// Fork patch: a block loaded again before its queued `block_unloaded` signal gets that signal first.
void VoxelTerrain::flush_queued_data_block_unloaded(Vector3i bpos) {
	if (_data_blocks_unloaded_signals_due.erase(bpos) != 0) {
		emit_data_block_unloaded(bpos);
	}
}

void VoxelTerrain::unload_mesh_block(Vector3i bpos) {
	// Fork patch: if the block is in `_blocks_pending_update`, `process_meshing` skips its entry (it was a linear
	// search and removal here). `unview_mesh_block` already told the instancer and queued `mesh_block_exited`.
	_mesh_map.remove_block(bpos, [](const VoxelMeshBlockVT &block) {});
	// Fork patch: occlusion culling
	if (_occlusion_culling_enabled && !_occlusion_culling_dirty) {
		_occlusion_culling_grid.remove_block(bpos);
	}
}

void VoxelTerrain::save_all_modified_blocks(bool with_copy, std::shared_ptr<AsyncDependencyTracker> tracker) {
	ZN_PROFILE_SCOPE();
	Ref<VoxelStream> stream = get_stream();
	ERR_FAIL_COND_MSG(stream.is_null(), "Attempting to save modified blocks, but there is no stream to save them to.");

	BufferedTaskScheduler &task_scheduler = BufferedTaskScheduler::get_for_current_thread();

	// That may cause a stutter, so should be used when the player won't notice
	_data->consume_all_modifications(_blocks_to_save, with_copy);
	queue_failed_saves();

#ifdef VOXEL_ENABLE_INSTANCER
	if (stream.is_valid() && _instancer != nullptr && stream->supports_instance_blocks()) {
		_instancer->save_all_modified_blocks(task_scheduler, nullptr, false);
	}
#endif

	consume_block_data_save_requests(task_scheduler, nullptr, false);

	if (tracker != nullptr) {
		// Fork patch: also tracks saves that were already pending, for example of blocks that unloaded. Then requires
		// all data to be written to disk if the stream uses a cache. So if the game crashes or gets killed after all
		// tasks are done, data won't be lost.
		track_saves_and_flush(_streaming_dependency, tracker, task_scheduler);
	}

	// Schedule all tasks
	task_scheduler.flush();
}

const VoxelTerrain::Stats &VoxelTerrain::get_stats() const {
	return _stats;
}

Node3D *VoxelTerrain::convert_to_nodes(const BitField<NodeConversionFlags> flags) const {
	Node3D *root = memnew(Node3D);
	root->set_name(get_name());
	root->set_transform(get_transform());

	const GeometryInstance3D::GIMode gi_mode = get_gi_mode();
	const GeometryInstance3D::ShadowCastingSetting shadow_casting = get_shadow_casting();
	const int render_layers_mask = get_render_layers_mask();

	Ref<Material> non_shader_material = get_material_override();
	Ref<ShaderMaterial> shader_material = non_shader_material;
	if (shader_material.is_valid()) {
		non_shader_material = Ref<Material>();
	}

	const int block_size = get_mesh_block_size();

	_mesh_map.for_each_block(
			[root, flags, gi_mode, shadow_casting, render_layers_mask, non_shader_material, block_size](
					const VoxelMeshBlockVT &block
			) {
				if (!flags.has_flag(NODE_CONVERSION_INCLUDE_INVISIBLE_BLOCKS)) {
					if (!block.is_visible()) {
						return;
					}
				}
				Ref<Mesh> mesh = block.get_mesh();

				if (mesh.is_valid()) {
					MeshInstance3D *mi = memnew(MeshInstance3D);
					mi->set_name(String("Block_{0}_{1}_{2}")
										 .format(varray(block.position.x, block.position.y, block.position.z)));
					mi->set_mesh(mesh);
					const Transform3D transform(Basis(), Vector3(block.position * block_size));
					mi->set_transform(transform);
					mi->set_visible(block.is_visible());
					mi->set_gi_mode(gi_mode);
					mi->set_cast_shadows_setting(shadow_casting);
					mi->set_layer_mask(render_layers_mask);

					if (flags.has_flag(NODE_CONVERSION_INCLUDE_MATERIAL_OVERRIDES)) {
						if (non_shader_material.is_valid()) {
							mi->set_material_override(non_shader_material);
						}
					}

					root->add_child(mi);
				}
			}
	);

#ifdef VOXEL_ENABLE_INSTANCER
	if (flags.has_flag(NODE_CONVERSION_INCLUDE_INSTANCER) && _instancer != nullptr) {
		Node *instances_root = _instancer->convert_to_nodes(
				flags.has_flag(NODE_CONVERSION_INCLUDE_MATERIAL_OVERRIDES)
						? VoxelInstancer::NODE_CONVERSION_INCLUDE_MATERIAL_OVERRIDES
						: 0
		);
		if (instances_root != nullptr) {
			root->add_child(instances_root);
		}
	}
#endif

	return root;
}

#ifdef VOXEL_ENABLE_INSTANCER
void VoxelTerrain::set_instancer(VoxelInstancer *instancer) {
	if (_instancer != nullptr && instancer != nullptr) {
		ERR_FAIL_COND_MSG(_instancer != nullptr, "No more than one VoxelInstancer per terrain");
	}
	_instancer = instancer;
}
#endif

void VoxelTerrain::get_meshed_block_positions(StdVector<Vector3i> &out_positions) const {
	_mesh_map.for_each_block([&out_positions](const VoxelMeshBlockVT &mesh_block) {
		// Fork patch: blocks without mesh viewers are hidden, their mesh only waits to be freed. Blocks that
		// exited because bounds changed will enter again.
		if (mesh_block.has_mesh() && mesh_block.mesh_viewers.get() > 0 && !mesh_block.is_instancer_exited) {
			out_positions.push_back(mesh_block.position);
		}
	});
}

// This function is primarily intended for editor use cases at the moment.
// It will be slower than using the instancing generation events,
// because it has to query VisualServer, which then allocates and decodes vertex buffers (assuming they are cached).
Array VoxelTerrain::get_mesh_block_surface(Vector3i block_pos) const {
	ZN_PROFILE_SCOPE();

	Ref<Mesh> mesh;
	{
		const VoxelMeshBlockVT *block = _mesh_map.get_block(block_pos);
		if (block != nullptr) {
			mesh = block->get_mesh();
		}
	}

	if (mesh.is_valid()) {
		return mesh->surface_get_arrays(0);
	}

	return Array();
}

Dictionary VoxelTerrain::_b_get_statistics() const {
	Dictionary d;

	// Breakdown of time spent in _process
	d["time_detect_required_blocks"] = _stats.time_detect_required_blocks;
	d["time_request_blocks_to_load"] = _stats.time_request_blocks_to_load;
	d["time_process_load_responses"] = _stats.time_process_load_responses;
	d["time_request_blocks_to_update"] = _stats.time_request_blocks_to_update;
	// Fork patch: occlusion culling
	d["time_occlusion_culling"] = _stats.time_occlusion_culling;
	d["occlusion_culling_cells"] =
			_occlusion_culling_active ? Vector3iUtil::get_volume_u64(_occlusion_culling_grid.get_size()) : 0;
	// Fork patch: lighting
	d["time_process_light"] = _stats.time_process_light;
	d["light_tasks"] = _stats.light_tasks;
	d["light_task_usec_total"] = _stats.light_task_usec_total;
	d["light_task_usec_max"] = _stats.light_task_usec_max;
	d["light_blocks_lit"] = _stats.light_blocks_lit;
	d["light_queued_blocks"] = _light_queued_count;
	d["light_unlit_blocks"] = int64_t(_light_unlit_blocks.size());
	d["light_tasks_running"] = int64_t(_light_tasks.size());
	{
		// Counted when asked
		int meshed_blocks = 0;
		_mesh_map.for_each_block([&meshed_blocks](const VoxelMeshBlockVT &block) {
			if (block.has_mesh()) {
				++meshed_blocks;
			}
		});
		d["meshed_blocks"] = meshed_blocks;
	}
	// Counted here rather than in each pass: blocks get or lose meshes between passes
	int occlusion_culled_blocks = 0;
	int occlusion_culled_shadow_blocks = 0;
	if (_occlusion_culling_enabled) {
		_mesh_map.for_each_block([&occlusion_culled_blocks,
								  &occlusion_culled_shadow_blocks](const VoxelMeshBlockVT &block) {
			if (!block.occlusion_visible && block.has_mesh()) {
				++occlusion_culled_blocks;
				if (block.is_shadows_only()) {
					++occlusion_culled_shadow_blocks;
				}
			}
		});
	}
	d["occlusion_culled_blocks"] = occlusion_culled_blocks;
	d["occlusion_culled_shadow_blocks"] = occlusion_culled_shadow_blocks;

	// Fork patch
	d["unreadable_blocks"] = int64_t(_unreadable_blocks.size());
	d["dropped_block_loads"] = _stats.dropped_block_loads;
	d["dropped_block_meshs"] = _stats.dropped_block_meshs;
	d["updated_blocks"] = _stats.updated_blocks;

	return d;
}

#ifdef VOXEL_TESTS

Vector2i VoxelTerrain::_b_debug_get_shown_mesh_counts() const {
	Vector2i counts;
	_mesh_map.for_each_block([&counts](const VoxelMeshBlockVT &block) {
		counts.x += block.debug_is_mesh_shown() ? 1 : 0;
		counts.y += block.shadow_occluder.debug_is_shown() ? 1 : 0;
	});
	return counts;
}

#endif

void VoxelTerrain::start_updater() {
	Ref<VoxelMesherBlocky> blocky_mesher = _mesher;
	if (blocky_mesher.is_valid()) {
		Ref<VoxelBlockyLibraryBase> library = blocky_mesher->get_library();
		if (library.is_valid()) {
			// TODO Any way to execute this function just after the TRES resource loader has finished to load?
			// VoxelBlockyLibrary should be baked ahead of time, like MeshLibrary
			library->bake();
		}
	}

	// VoxelEngine::get_singleton().set_volume_mesher(_volume_id, _mesher);
}

void VoxelTerrain::stop_updater() {
	// Invalidate pending tasks
	MeshingDependency::reset(_meshing_dependency, _mesher, get_generator());

	// VoxelEngine::get_singleton().set_volume_mesher(_volume_id, Ref<VoxelMesher>());

	// TODO We can still receive a few mesh delayed mesh updates after this. Is it a problem?
	//_reception_buffers.mesh_output.clear();

	for (const Vector3i bpos : _blocks_pending_update) {
		VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);
		if (block != nullptr) {
			block->is_in_update_list = false;
		}
	}

	_blocks_pending_update.clear();
}

void VoxelTerrain::remesh_all_blocks() {
	_mesh_map.for_each_block([this](VoxelMeshBlockVT &block) { //
		try_schedule_mesh_update(block);
	});
}

// At the moment, this function is for client-side use case in multiplayer scenarios
void VoxelTerrain::generate_block_async(Vector3i block_position) {
	if (_data->has_block(block_position, 0)) {
		// Already exists
		return;
	}
	if (_loading_blocks.find(block_position) != _loading_blocks.end()) {
		// Already loading
		return;
	}

	// if (require_notification) {
	// 	new_loading_block.viewers_to_notify.push_back(viewer_id);
	// }

	LoadingBlock new_loading_block;
	const Box3i block_box(_data->block_to_voxel(block_position), Vector3iUtil::create(_data->get_block_size()));
	for (size_t i = 0; i < _paired_viewers.size(); ++i) {
		const PairedViewer &viewer = _paired_viewers[i];
		if (viewer.state.data_box.intersects(block_box)) {
			new_loading_block.viewers.add();
		}
	}

	if (new_loading_block.viewers.get() == 0) {
		return;
	}

	// Schedule a loading request
	// TODO This could also end up loading from stream
	new_loading_block.load_request_pending = true;
	_loading_blocks.insert({ block_position, new_loading_block });
	_blocks_pending_load.push_back(block_position);
}

void VoxelTerrain::start_streamer() {
	// VoxelEngine::get_singleton().set_volume_stream(_volume_id, _stream);
	// VoxelEngine::get_singleton().set_volume_generator(_volume_id, _generator);
}

void VoxelTerrain::stop_streamer() {
	// Invalidate pending tasks
	StreamingDependency::reset(_streaming_dependency, get_stream(), get_generator());
	// VoxelEngine::get_singleton().set_volume_stream(_volume_id, Ref<VoxelStream>());
	// VoxelEngine::get_singleton().set_volume_generator(_volume_id, Ref<VoxelGenerator>());
	_loading_blocks.clear();
	_unreadable_blocks.clear();
	_blocks_pending_load.clear();
	_quick_reloading_blocks.clear();

	// Fork patch: the stream is the same (otherwise `set_stream` cleared these lists), so schedule saves that were
	// requested, and keep blocks that are not saved yet. The stream would give an older version of them. If the format
	// changed, they keep theirs, like blocks loaded from the stream.
	if (get_stream().is_valid() && get_stream()->is_runnable()) {
		BufferedTaskScheduler &task_scheduler = BufferedTaskScheduler::get_for_current_thread();
		consume_block_data_save_requests(task_scheduler, nullptr, false);
		task_scheduler.flush();
	}
}

void VoxelTerrain::clear_mesh_map() {
#ifdef VOXEL_ENABLE_INSTANCER
	if (_instancer != nullptr) {
		VoxelInstancer &instancer = *_instancer;
		_mesh_map.for_each_block([&instancer, this](VoxelMeshBlockVT &block) { //
			// Fork patch: otherwise the instancer was already told
			if (block.mesh_viewers.get() > 0) {
				instancer.on_mesh_block_exit(block.position, 0);
			}
			if (block.is_loaded) {
				emit_mesh_block_exited(block.position);
			}
		});
	} else
#endif
	{
		_mesh_map.for_each_block([this](VoxelMeshBlockVT &block) { //
			if (block.is_loaded) {
				emit_mesh_block_exited(block.position);
			}
		});
	}

	_mesh_map.clear();
	// Fork patch
	_mesh_blocks_to_unload.clear();
	_occlusion_culling_dirty = true;
	_mesh_blocks_to_unload_begin = 0;
}

void VoxelTerrain::reset_map() {
	// Discard everything, to reload it all

	// Fork patch: queued signals first
	for (; _data_blocks_unloaded_signals_begin < _data_blocks_unloaded_signals.size();
		 ++_data_blocks_unloaded_signals_begin) {
		flush_queued_data_block_unloaded(_data_blocks_unloaded_signals[_data_blocks_unloaded_signals_begin]);
	}
	_data_blocks_unloaded_signals.clear();
	_data_blocks_unloaded_signals_begin = 0;

	_data->for_each_block_position([this](const Vector3i &bpos) { //
		emit_data_block_unloaded(bpos);
	});
	_data->reset_maps();

	clear_mesh_map();

	_loading_blocks.clear();
	_unreadable_blocks.clear();
	_blocks_pending_load.clear();
	_blocks_pending_update.clear();
	_blocks_to_save.clear();
	cancel_light();

	// No need to care about refcounts, we drop everything anyways. Will pair it back on next process.
	_paired_viewers.clear();

	// Fork patch: no blocks of a server are left. If this is still a client, `update_multiplayer_role` sets it again.
	_is_multiplayer_client = false;

	Ref<VoxelGenerator> generator = get_generator();
	if (generator.is_valid()) {
		generator->clear_cache();
	}
}

void VoxelTerrain::post_edit_voxel(Vector3i pos) {
	post_edit_area(Box3i(pos, Vector3i(1, 1, 1)), true);
}

void VoxelTerrain::try_schedule_mesh_update_from_data(const Box3i &box_in_voxels) {
	ZN_PROFILE_SCOPE();
	if (_mesher.is_null()) {
		// No mesher, can't do updates
		return;
	}
	// We pad by 1 because neighbor blocks might be affected visually (for example, baked ambient occlusion)
	const Box3i mesh_box = box_in_voxels.padded(1).downscaled(get_mesh_block_size());
	mesh_box.for_each_cell([this](Vector3i pos) {
		VoxelMeshBlockVT *block = _mesh_map.get_block(pos);
		// There isn't necessarily a mesh block, if the edit happens in a boundary,
		// or if it is done next to a viewer that doesn't need meshes
		if (block != nullptr) {
			try_schedule_mesh_update(*block);
		}
	});
}

// Fork patch: updates the meshes of an edit. `blocks_to_mesh` can be empty, then all in the box and beside it update.
void VoxelTerrain::schedule_mesh_updates_of_edit(const Box3i &box_in_voxels, Span<const Vector3i> blocks_to_mesh) {
	if (blocks_to_mesh.size() == 0) {
		try_schedule_mesh_update_from_data(box_in_voxels);
		return;
	}
	ZN_PROFILE_SCOPE();
	if (_mesher.is_null()) {
		return;
	}
	const int shift = get_mesh_block_size_pow2() - get_data_block_size_pow2();
	for (const Vector3i &data_block_position : blocks_to_mesh) {
		VoxelMeshBlockVT *block = _mesh_map.get_block(data_block_position >> shift);
		if (block != nullptr) {
			// Does nothing if the block is already in the list
			try_schedule_mesh_update(*block);
		}
	}
}

void VoxelTerrain::post_edit_area(Box3i box_in_voxels, bool update_mesh) {
	_data->mark_area_modified(box_in_voxels, nullptr, false);
	on_area_modified(box_in_voxels, update_mesh, StdVector<Vector3i>());
}

void VoxelTerrain::post_edit_blocks(
		const Box3i box_in_voxels,
		Span<const Vector3i> changed_blocks,
		StdVector<Vector3i> blocks_to_mesh
) {
	_data->mark_blocks_modified(box_in_voxels.downscaled(get_data_block_size()), changed_blocks);
	on_area_modified(box_in_voxels, true, std::move(blocks_to_mesh));
}

// Fork patch: what follows an edit, after its blocks were marked as modified
void VoxelTerrain::on_area_modified(Box3i box_in_voxels, bool update_mesh, StdVector<Vector3i> blocks_to_mesh) {
	box_in_voxels.clip(_data->get_bounds());

	if (_light_enabled && update_mesh && !box_in_voxels.is_empty()) {
		queue_light_box(box_in_voxels, blocks_to_mesh);
	}

	// TODO Maybe remove this in preference for multiplayer synchronizer virtual functions?
	if (_area_edit_notification_enabled) {
		GDVIRTUAL_CALL(_on_area_edited, box_in_voxels.position, box_in_voxels.size);
	}

	if (_multiplayer_synchronizer != nullptr && _multiplayer_synchronizer->is_server()) {
		// TODO This is not efficient when the user does many individual modifications in a specific area.
		// We would either have to batch modified areas somehow, or expose a transactional API to the user
		// (begin(area), edit in area, end(area))
		_multiplayer_synchronizer->send_area(box_in_voxels);
	}

	if (update_mesh) {
		// Fork patch: with light, the edit is meshed once its light is computed (see `queue_light_box`)
		if (!_light_enabled) {
			schedule_mesh_updates_of_edit(box_in_voxels, to_span(blocks_to_mesh));
		}

#ifdef VOXEL_ENABLE_INSTANCER
		if (_instancer != nullptr) {
			_instancer->on_area_edited(box_in_voxels);
		}
#endif
	}
}

void VoxelTerrain::_notification(int p_what) {
	struct SetWorldAction {
		World3D *world;
		SetWorldAction(World3D *w) : world(w) {}
		void operator()(VoxelMeshBlockVT &block) {
			block.set_world(world);
		}
	};

	struct SetParentVisibilityAction {
		bool visible;
		SetParentVisibilityAction(bool v) : visible(v) {}
		void operator()(VoxelMeshBlockVT &block) {
			block.set_parent_visible(visible);
		}
	};

	switch (p_what) {
		case NOTIFICATION_ENTER_TREE:
			set_process(true);
#ifdef TOOLS_ENABLED
#ifdef VOXEL_ENABLE_SMOOTH_MESHING
			// In the editor, auto-configure a default mesher, for convenience.
			// Because Godot has a property hint to automatically instantiate a resource, but if that resource is
			// abstract, it doesn't work... and it cannot be a default value because such practice was deprecated with a
			// warning in Godot 4.
			if (Engine::get_singleton()->is_editor_hint() && !get_mesher().is_valid()) {
				Ref<VoxelMesherTransvoxel> mesher;
				mesher.instantiate();
				set_mesher(mesher);
			}
#endif
#endif
			break;

		case NOTIFICATION_PROCESS:
			// Can't do that in enter tree because Godot is "still setting up children".
			// Can't do that in ready either because Godot says node state is locked.
			// This hack is quite miserable.
			VoxelEngineUpdater::ensure_existence(get_tree());

			process();
			break;

		case NOTIFICATION_EXIT_TREE:
			break;

		case NOTIFICATION_ENTER_WORLD: {
			World3D *world = *get_world_3d();
			// Fork: there is no notification if visibility changed outside of the tree, or because of a new parent
			_mesh_map.for_each_block(SetParentVisibilityAction(is_visible_in_tree()));
			_mesh_map.for_each_block(SetWorldAction(world));
#ifdef TOOLS_ENABLED
			if (debug_is_draw_enabled()) {
				_debug_renderer.set_world(is_visible_in_tree() ? world : nullptr);
			}
#endif
		} break;

		case NOTIFICATION_EXIT_WORLD:
			_mesh_map.for_each_block(SetWorldAction(nullptr));
#ifdef TOOLS_ENABLED
			_debug_renderer.set_world(nullptr);
#endif
			break;

		case NOTIFICATION_VISIBILITY_CHANGED:
			_mesh_map.for_each_block(SetParentVisibilityAction(is_visible_in_tree()));
#ifdef TOOLS_ENABLED
			if (debug_is_draw_enabled()) {
				_debug_renderer.set_world(is_visible_in_tree() ? *get_world_3d() : nullptr);
			}
#endif
			break;

		case NOTIFICATION_TRANSFORM_CHANGED: {
			const Transform3D transform = get_global_transform();
			// VoxelEngine::get_singleton().set_volume_transform(_volume_id, transform);

			if (!is_inside_tree()) {
				// The transform and other properties can be set by the scene loader,
				// before we enter the tree
				return;
			}

			_mesh_map.for_each_block([&transform](VoxelMeshBlockVT &block) { //
				block.set_parent_transform(transform);
			});

		} break;

		default:
			break;
	}
}

namespace {

Vector3i get_block_center(Vector3i pos, int bs) {
	return pos * bs + Vector3iUtil::create(bs / 2);
}

void init_sparse_grid_priority_dependency(
		PriorityDependency &dep,
		Vector3i block_position,
		int block_size,
		std::shared_ptr<PriorityDependency::ViewersData> &shared_viewers_data,
		const Transform3D &volume_transform
) {
	const Vector3i voxel_pos = get_block_center(block_position, block_size);
	const float block_radius = block_size / 2;
	dep.shared = shared_viewers_data;
	dep.world_position = to_vec3f(volume_transform.xform(voxel_pos));
	const float transformed_block_radius =
			volume_transform.basis.xform(Vector3(block_radius, block_radius, block_radius)).length();

	// Distance beyond which no field of view can overlap the block.
	// Doubling block radius to account for an extra margin of blocks,
	// since they are used to provide neighbors when meshing
	dep.drop_distance_squared =
			math::squared(shared_viewers_data->highest_view_distance + 2.f * transformed_block_radius);

	// Fork patch: corners of the area around a viewer can be further than that if the view distance is small
	dep.include_current_distance(2.f * transformed_block_radius);
}

void request_block_load(
		VolumeID volume_id,
		std::shared_ptr<StreamingDependency> stream_dependency,
		Vector3i block_pos,
		std::shared_ptr<PriorityDependency::ViewersData> &shared_viewers_data,
		const Transform3D volume_transform,
		BufferedTaskScheduler &scheduler,
		bool use_gpu,
		const std::shared_ptr<VoxelData> &voxel_data
) {
	ZN_ASSERT(stream_dependency != nullptr);

#ifdef VOXEL_ENABLE_GPU
	if (use_gpu && (stream_dependency->generator.is_null() || !stream_dependency->generator->supports_shaders())) {
		use_gpu = false;
	}
#endif

	const unsigned int data_block_size = voxel_data->get_block_size();

	if (stream_dependency->stream.is_valid()) {
		PriorityDependency priority_dependency;
		init_sparse_grid_priority_dependency(
				priority_dependency, block_pos, data_block_size, shared_viewers_data, volume_transform
		);

		const bool request_instances = false;
		LoadBlockDataTask *task = ZN_NEW(LoadBlockDataTask(
				volume_id,
				block_pos,
				0,
				data_block_size,
				request_instances,
				stream_dependency,
				priority_dependency,
				true,
				use_gpu,
				voxel_data,
				TaskCancellationToken()
		));

		scheduler.push_io_task(task);

	} else {
		// Directly generate the block without checking the stream
		ERR_FAIL_COND(stream_dependency->generator.is_null());

		VoxelGenerator::BlockTaskParams params;
		params.format = voxel_data->get_format();
		params.volume_id = volume_id;
		params.block_position = block_pos;
		params.block_size = data_block_size;
		params.stream_dependency = stream_dependency;
#ifdef VOXEL_ENABLE_GPU
		params.use_gpu = use_gpu;
#endif
		params.data = voxel_data;

		init_sparse_grid_priority_dependency(
				params.priority_dependency, block_pos, data_block_size, shared_viewers_data, volume_transform
		);

		IThreadedTask *task = stream_dependency->generator->create_block_task(params);

		scheduler.push_main_task(task);
	}
}

} // namespace

// Fork patch: requests again the blocks that the stream could not read, after a while
void VoxelTerrain::process_unreadable_blocks() {
	const uint64_t now = Time::get_singleton()->get_ticks_msec();
	_unreadable_blocks_report.process(now);

	if (_unreadable_blocks.size() == 0) {
		return;
	}
	_unreadable_blocks.remove_unneeded([this](const Vector3i bpos) { //
		return _loading_blocks.find(bpos) != _loading_blocks.end();
	});
	// While loading is off, these requests wait in `_blocks_pending_load`, like others
	_unreadable_blocks.process_due_blocks(now, [this](const Vector3i bpos) {
		LoadingBlock &loading_block = _loading_blocks.find(bpos)->second;
		if (!loading_block.load_request_pending) {
			loading_block.load_request_pending = true;
			_blocks_pending_load.push_back(bpos);
		}
	});
}

void VoxelTerrain::send_data_load_requests() {
	ZN_PROFILE_SCOPE();

	if (_blocks_pending_load.size() > 0) {
		std::shared_ptr<PriorityDependency::ViewersData> shared_viewers_data =
				VoxelEngine::get_singleton().get_shared_viewers_data_from_default_world();

		const Transform3D volume_transform = get_global_transform();

		BufferedTaskScheduler &scheduler = BufferedTaskScheduler::get_for_current_thread();

		// Blocks to load
		for (size_t i = 0; i < _blocks_pending_load.size(); ++i) {
			const Vector3i block_pos = _blocks_pending_load[i];

			// Fork patch: cancelled blocks stay in the list; skip them, and duplicates of a block cancelled and
			// requested again
			{
				auto loading_block_it = _loading_blocks.find(block_pos);
				if (loading_block_it == _loading_blocks.end() || !loading_block_it->second.load_request_pending) {
					continue;
				}
				loading_block_it->second.load_request_pending = false;
			}

			auto saving_block_it = _saving_blocks.find(block_pos);
			const bool quick_reloading = saving_block_it != _saving_blocks.end();

			if (quick_reloading) {
				ZN_PROFILE_SCOPE_NAMED("Quick reloading");
				// The block is unloaded and currently waiting to be saved but we already want it back. This simulates a
				// request and will complete on the next process.
				// Ideally this shouldn't happen often. This is a corner case that occurs if the player moves fast
				// back and forth or the task runner is overloaded.
				std::shared_ptr<VoxelBuffer> voxel_data =
						make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
				// Duplicating to make sure the saving version doesn't get altered by possible upcoming modifications.
				const VoxelBuffer &saving_voxels = *saving_block_it->second.voxels;
				if (may_light_be_written()) {
					// Fork patch: a lighting task may still be writing the light of the unloaded block. The copy is lit
					// again once loaded, like any other block.
					light::copy_without_light(saving_voxels, *voxel_data);
				} else {
					saving_voxels.copy_to(*voxel_data, true);
				}
				_quick_reloading_blocks.push_back(QuickReloadingBlock{ voxel_data, block_pos });
				// Don't erase it just yet, we may only do this once we know it is saved
				// _saving_blocks.erase(saving_block_it);

				// Notes:
				// Could we change the design so that saving tasks actually save a box of VoxelData?
				// To do that we would have to NOT remove data blocks of which refcount becomes 0. Instead, ownership
				// would sort of be given to a saving task. That task would make a copy of modified chunks and only then
				// remove them if they still have 0 viewers.
				// If a viewer moves back into the area, it would simply find the chunks again and no loading would be
				// needed. If those chunks get modified while saving is underway, it would still work fine as the saving
				// task would lock the saved regions for reading (which is currently a problem already, because no
				// locking actually occurs!).

			} else {
				request_block_load(
						_volume_id,
						_streaming_dependency,
						block_pos,
						shared_viewers_data,
						volume_transform,
						scheduler,
						_generator_use_gpu,
						_data
				);
			}
		}
		scheduler.flush();
		_blocks_pending_load.clear();
	}
}

// Fork patch: requests saving again the blocks of which the last save failed
void VoxelTerrain::queue_failed_saves() {
	const BlockSaveTracker &save_tracker = *_streaming_dependency->save_tracker;
	if (!save_tracker.has_failures()) {
		return;
	}
	// Versions waiting in this list are newer. They must not be followed by an older one, which would overwrite them.
	StdUnorderedSet<Vector3i> queued_positions;
	for (const VoxelData::BlockToSave &b : _blocks_to_save) {
		queued_positions.insert(b.position);
	}
	for (auto it = _saving_blocks.begin(); it != _saving_blocks.end(); ++it) {
		const Vector3i bpos = it->first;
		if (save_tracker.is_failed({ bpos, 0, false }, it->second.save_id) &&
			queued_positions.find(bpos) == queued_positions.end()) {
			_blocks_to_save.push_back(VoxelData::BlockToSave{ it->second.voxels, bpos, 0 });
		}
	}
}

void VoxelTerrain::consume_block_data_save_requests(
		BufferedTaskScheduler &task_scheduler,
		std::shared_ptr<AsyncDependencyTracker> saving_tracker,
		bool with_flush
) {
	ZN_PROFILE_SCOPE();

	// Blocks to save
	if (get_stream().is_valid()) {
		for (const VoxelData::BlockToSave &b : _blocks_to_save) {
			ZN_PRINT_VERBOSE(format("Requesting save of block {}", b.position));

			std::shared_ptr<VoxelBuffer> voxels = b.voxels;
			if (voxels != nullptr && may_light_be_written()) {
				// Fork patch: light is recomputed on load, not saved. Save a copy without it (the light channel may
				// be written by the lighting task meanwhile, so it is not read here).
				std::shared_ptr<VoxelBuffer> copy = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
				light::copy_without_light(*voxels, *copy);
				voxels = copy;
			}

			SaveBlockDataTask *task = ZN_NEW(SaveBlockDataTask(
					_volume_id, b.position, 0, voxels, _streaming_dependency, saving_tracker, with_flush
			));

			// Remember the block until this version is saved, in case it gets unloaded and requested again before that
			if (b.voxels != nullptr) {
				_saving_blocks[b.position] = SavingBlock{ b.voxels, task->get_save_id() };
			}

			// No priority data, saving doesn't need sorting.
			task_scheduler.push_io_task(task);
		}
	} else {
		if (_blocks_to_save.size() > 0) {
			ZN_PRINT_VERBOSE(format("Not saving {} blocks because no stream is assigned", _blocks_to_save.size()));
		}
	}

	// print_line(String("Sending {0} block requests").format(varray(input.blocks_to_emerge.size())));
	_blocks_to_save.clear();
}

void VoxelTerrain::emit_data_block_loaded(Vector3i bpos) {
	// Fork patch
	flush_queued_data_block_unloaded(bpos);
	// Not sure about exposing buffers directly... some stuff on them is useful to obtain directly,
	// but also it allows scripters to mess with voxels in a way they should not.
	// Example: modifying voxels without locking them first, while another thread may be reading them at the same
	// time. The same thing could happen the other way around (threaded task modifying voxels while you try to read
	// them). It isn't planned to expose VoxelBuffer locks because there are too many of them, it may likely shift
	// to another system in the future, and might even be changed to no longer inherit Reference. So unless this is
	// absolutely necessary, buffers aren't exposed. Workaround: use VoxelTool
	// const Variant vbuffer = block->voxels;
	// const Variant *args[2] = { &vpos, &vbuffer };
	emit_signal(VoxelStringNames::get_singleton().block_loaded, bpos);
}

void VoxelTerrain::emit_data_block_unloaded(Vector3i bpos) {
	emit_signal(VoxelStringNames::get_singleton().block_unloaded, bpos);
}

void VoxelTerrain::emit_mesh_block_entered(Vector3i bpos) {
	// Not sure about exposing buffers directly... some stuff on them is useful to obtain directly,
	// but also it allows scripters to mess with voxels in a way they should not.
	// Example: modifying voxels without locking them first, while another thread may be reading them at the same
	// time. The same thing could happen the other way around (threaded task modifying voxels while you try to read
	// them). It isn't planned to expose VoxelBuffer locks because there are too many of them, it may likely shift
	// to another system in the future, and might even be changed to no longer inherit Reference. So unless this is
	// absolutely necessary, buffers aren't exposed. Workaround: use VoxelTool
	// const Variant vbuffer = block->voxels;
	// const Variant *args[2] = { &vpos, &vbuffer };
	emit_signal(VoxelStringNames::get_singleton().mesh_block_entered, bpos);
}

void VoxelTerrain::emit_mesh_block_exited(Vector3i bpos) {
	emit_signal(VoxelStringNames::get_singleton().mesh_block_exited, bpos);
}

bool VoxelTerrain::try_get_paired_viewer_index(ViewerID id, size_t &out_i) const {
	for (size_t i = 0; i < _paired_viewers.size(); ++i) {
		const PairedViewer &p = _paired_viewers[i];
		if (p.id == id) {
			out_i = i;
			return true;
		}
	}
	return false;
}

// TODO It is unclear yet if this API will stay. I have a feeling it might consume a lot of CPU
void VoxelTerrain::notify_data_block_enter(const VoxelDataBlock &block, Vector3i bpos, ViewerID viewer_id) {
	if (!VoxelEngine::get_singleton().viewer_exists(viewer_id)) {
		// The viewer might have been removed between the moment we requested the block and the moment we finished
		// loading it
		return;
	}
	if (_data_block_enter_info_obj == nullptr) {
		_data_block_enter_info_obj = zylann::godot::make_unique<VoxelDataBlockEnterInfo>();
	}
	const int network_peer_id = VoxelEngine::get_singleton().get_viewer_network_peer_id(viewer_id);
	_data_block_enter_info_obj->network_peer_id = network_peer_id;
	_data_block_enter_info_obj->voxel_block = block;
	_data_block_enter_info_obj->block_position = bpos;

	if (!GDVIRTUAL_CALL(_on_data_block_entered, _data_block_enter_info_obj.get()) &&
		_multiplayer_synchronizer == nullptr) {
		WARN_PRINT_ONCE("VoxelTerrain::_on_data_block_entered is unimplemented!");
	}

	if (_multiplayer_synchronizer != nullptr && !Engine::get_singleton()->is_editor_hint() &&
		network_peer_id != MultiplayerPeer::TARGET_PEER_SERVER && _multiplayer_synchronizer->is_server()) {
		_multiplayer_synchronizer->send_block(network_peer_id, bpos);
	}
}

void VoxelTerrain::process() {
	ZN_PROFILE_SCOPE();

#ifdef VOXEL_ENABLE_GPU
	if (get_generator_use_gpu()) {
		Ref<VoxelGenerator> generator = get_generator();
		if (generator.is_valid() && generator->supports_shaders() &&
			generator->get_block_rendering_shader() == nullptr) {
			generator->compile_shaders();
		}
	}
#endif

	{
		for (const QuickReloadingBlock &qrb : _quick_reloading_blocks) {
			VoxelEngine::BlockDataOutput ob{
				VoxelEngine::BlockDataOutput::TYPE_LOADED, //
				qrb.voxels, //
#ifdef VOXEL_ENABLE_INSTANCER
				// TODO This doesn't work with VoxelInstancer because it unloads based on meshes...
				nullptr, //
#endif
				qrb.position, //
				0, // lod_index
				false, // dropped
				false, // max_lod_hint
				false, // initial_load
				false, // had_instances
				true // had_voxels
			};
			apply_data_block_response(ob);
		}
		_quick_reloading_blocks.clear();
	}

	process_viewers();
	// process_received_data_blocks();
	process_light();
	process_meshing();
	// Fork patch: last, so it sees this frame's mesh block changes
	process_occlusion_culling();

#ifdef TOOLS_ENABLED
	if (debug_is_draw_enabled() && is_visible_in_tree()) {
		process_debug_draw();
	}
#endif
}

void VoxelTerrain::process_viewers() {
	ProfilingClock profiling_clock;

	// Ordered by ascending index in paired viewers list
	StdVector<size_t> unpaired_viewer_indexes;

	// Sync here to make sure tasks evaluate a more up-to-date distance. Otherwise, a viewer could spawn (or teleport
	// far away), trigger tasks, but if sync still hasn't run by the time a task priority gets evaluated, the task could
	// cancel itself because "too far from viewers".
	// Not ideal since VoxelEngine already calls this, but it should be quick enough.
	// An alternative is to use explicit cancellation tokens, which are used in VLT Clipbox.
	VoxelEngine::get_singleton().sync_viewers_task_priority_data();

	update_multiplayer_role();

	// Update viewers
	{
		// Our node doesn't have bounds yet, so for now viewers are always paired.
		// TODO Update: the node has bounds now, need to change this

		// Destroyed viewers
		for (size_t i = 0; i < _paired_viewers.size(); ++i) {
			PairedViewer &p = _paired_viewers[i];
			if (!VoxelEngine::get_singleton().viewer_exists(p.id)) {
				ZN_PRINT_VERBOSE(format("Detected destroyed viewer {} in VoxelTerrain", p.id));
				// Interpret removal as nullified view distance so the same code handling loading of blocks
				// will be used to unload those viewed by this viewer.
				// We'll actually remove unpaired viewers in a second pass.
				p.state.vertical_view_distance_voxels = 0;
				p.state.horizontal_view_distance_voxels = 0;
				// Also update boxes, they won't be updated since the viewer has been removed.
				// Assign prev state, otherwise in some cases resetting boxes would make them equal to prev state,
				// therefore causing no unload
				p.prev_state = p.state;
				p.state.data_box = Box3i();
				p.state.mesh_box = Box3i();
				unpaired_viewer_indexes.push_back(i);
			}
		}

		const Transform3D local_to_world_transform = get_global_transform();
		const Transform3D world_to_local_transform = local_to_world_transform.affine_inverse();

		// Note, this does not support non-uniform scaling
		// TODO There is probably a better way to do this
		const float view_distance_scale = world_to_local_transform.basis.xform(Vector3(1, 0, 0)).length();

		const Box3i bounds_in_voxels = _data->get_bounds();

		const Box3i bounds_in_data_blocks = bounds_in_voxels.downscaled(get_data_block_size());
		const Box3i bounds_in_mesh_blocks = bounds_in_voxels.downscaled(get_mesh_block_size());

		struct UpdatePairedViewer {
			VoxelTerrain &self;
			const Box3i bounds_in_data_blocks;
			const Box3i bounds_in_mesh_blocks;
			const Transform3D world_to_local_transform;
			const float view_distance_scale;

			inline void operator()(ViewerID viewer_id, const VoxelEngine::Viewer &viewer) {
				size_t paired_viewer_index;
				if (!self.try_get_paired_viewer_index(viewer_id, paired_viewer_index)) {
					// New viewer
					PairedViewer p;
					p.id = viewer_id;
					paired_viewer_index = self._paired_viewers.size();
					self._paired_viewers.push_back(p);
					ZN_PRINT_VERBOSE(format("Pairing viewer {} to VoxelTerrain", viewer_id));
				}

				PairedViewer &paired_viewer = self._paired_viewers[paired_viewer_index];
				paired_viewer.prev_state = paired_viewer.state;
				PairedViewer::State &state = paired_viewer.state;

				const unsigned int view_distance_voxels_h = math::to_int32_saturated(
						static_cast<float>(viewer.view_distances.horizontal) * view_distance_scale
				);
				const unsigned int view_distance_voxels_v = math::to_int32_saturated(
						static_cast<float>(viewer.view_distances.vertical) * view_distance_scale
				);

				const Vector3 local_position = world_to_local_transform.xform(viewer.world_position);

				state.horizontal_view_distance_voxels =
						math::min(view_distance_voxels_h, self._max_view_distance_voxels);
				state.vertical_view_distance_voxels = math::min(view_distance_voxels_v, self._max_view_distance_voxels);

				state.local_position_voxels = get_viewer_position_in_voxels(local_position);
				state.requires_collisions = VoxelEngine::get_singleton().is_viewer_requiring_collisions(viewer_id);
				state.requires_meshes =
						VoxelEngine::get_singleton().is_viewer_requiring_visuals(viewer_id) && self._mesher.is_valid();

				// Update data and mesh view boxes

				const int data_block_size = self.get_data_block_size();
				const int mesh_block_size = self.get_mesh_block_size();

				int view_distance_data_blocks_h;
				int view_distance_data_blocks_v;
				Vector3i data_block_pos;

				if (state.requires_meshes || state.requires_collisions) {
					const int view_distance_mesh_blocks_h =
							math::ceildiv(state.horizontal_view_distance_voxels, mesh_block_size);
					const int view_distance_mesh_blocks_v =
							math::ceildiv(state.vertical_view_distance_voxels, mesh_block_size);

					const int render_to_data_factor = (mesh_block_size / data_block_size);
					const Vector3i mesh_block_pos = math::floordiv(state.local_position_voxels, mesh_block_size);

					// Adding one block of padding because meshing requires neighbors
					view_distance_data_blocks_h = view_distance_mesh_blocks_h * render_to_data_factor + 1;
					view_distance_data_blocks_v = view_distance_mesh_blocks_v * render_to_data_factor + 1;

					data_block_pos = mesh_block_pos * render_to_data_factor;
					state.mesh_box = Box3i::from_center_extents(
											 mesh_block_pos,
											 Vector3i(
													 view_distance_mesh_blocks_h,
													 view_distance_mesh_blocks_v,
													 view_distance_mesh_blocks_h
											 )
					)
											 .clipped(bounds_in_mesh_blocks);

				} else {
					view_distance_data_blocks_h = math::ceildiv(state.horizontal_view_distance_voxels, data_block_size);
					view_distance_data_blocks_v = math::ceildiv(state.vertical_view_distance_voxels, data_block_size);

					data_block_pos = math::floordiv(state.local_position_voxels, data_block_size);
					state.mesh_box = Box3i();
				}

				state.data_box = Box3i::from_center_extents(
										 data_block_pos,
										 Vector3i(
												 view_distance_data_blocks_h,
												 view_distance_data_blocks_v,
												 view_distance_data_blocks_h
										 )
				)
										 .clipped(bounds_in_data_blocks);
			}
		};

		// New viewers and updates. Removed viewers won't be iterated but are still paired until later.
		UpdatePairedViewer u{
			*this, bounds_in_data_blocks, bounds_in_mesh_blocks, world_to_local_transform, view_distance_scale
		};
		VoxelEngine::get_singleton().for_each_viewer(u);
	}

	const bool can_load_blocks =
			((_automatic_loading_enabled &&
			  (_multiplayer_synchronizer == nullptr || _multiplayer_synchronizer->is_server())) &&
			 ((get_stream().is_valid() && get_stream()->is_runnable()) ||
			  (get_generator().is_valid() && get_generator()->is_runnable())));

	// Find out which blocks need to appear and which need to be unloaded
	{
		ZN_PROFILE_SCOPE();

		for (size_t i = 0; i < _paired_viewers.size(); ++i) {
			const PairedViewer &viewer = _paired_viewers[i];

			{
				const Box3i &new_data_box = viewer.state.data_box;
				const Box3i &prev_data_box = viewer.prev_state.data_box;

				if (prev_data_box != new_data_box) {
					process_viewer_data_box_change(viewer.id, prev_data_box, new_data_box, can_load_blocks);
				}
			}

			{
				const Box3i &new_mesh_box = viewer.state.mesh_box;
				const Box3i &prev_mesh_box = viewer.prev_state.mesh_box;

				if (prev_mesh_box != new_mesh_box) {
					ZN_PROFILE_SCOPE();

					// TODO Any reason to unview old blocks before viewing new blocks?
					// Because if a viewer is removed and another is added, it will reload the whole area even if their
					// box is the same.

					// Unview blocks that just fell out of range
					prev_mesh_box.difference(new_mesh_box, [this, &viewer](Box3i out_of_range_box) {
						out_of_range_box.for_each_cell([this, &viewer](Vector3i bpos) {
							unview_mesh_block(
									bpos, viewer.prev_state.requires_meshes, viewer.prev_state.requires_collisions
							);
						});
					});

					// View blocks that just entered the range
					new_mesh_box.difference(prev_mesh_box, [this, &viewer](Box3i box_to_load) {
						box_to_load.for_each_cell([this, &viewer](Vector3i bpos) {
							// Load or update block
							view_mesh_block(bpos, viewer.state.requires_meshes, viewer.state.requires_collisions);
						});
					});
				}

				// Blocks that remained within range of the viewer may need some changes too if viewer flags were
				// modified. This operates on a DISTINCT set of blocks than the one above.

				if (viewer.state.requires_collisions != viewer.prev_state.requires_collisions) {
					const Box3i box = new_mesh_box.clipped(prev_mesh_box);
					if (viewer.state.requires_collisions) {
						box.for_each_cell([this](Vector3i bpos) { //
							view_mesh_block(bpos, false, true);
						});

					} else {
						box.for_each_cell([this](Vector3i bpos) { //
							unview_mesh_block(bpos, false, true);
						});
					}
				}

				if (viewer.state.requires_meshes != viewer.prev_state.requires_meshes) {
					const Box3i box = new_mesh_box.clipped(prev_mesh_box);
					if (viewer.state.requires_meshes) {
						box.for_each_cell([this](Vector3i bpos) { //
							view_mesh_block(bpos, true, false);
						});

					} else {
						box.for_each_cell([this](Vector3i bpos) { //
							unview_mesh_block(bpos, true, false);
						});
					}
				}
			}
		}
	}

	update_blocks_at_changed_bounds();

	// We no longer need unpaired viewers.
	for (size_t i = 0; i < unpaired_viewer_indexes.size(); ++i) {
		// Iterating backward so indexes of paired viewers that need removal will not change because of the removal
		// itself
		const size_t vi = unpaired_viewer_indexes[unpaired_viewer_indexes.size() - i - 1];
		ZN_PRINT_VERBOSE(format("Unpairing viewer {} from VoxelTerrain", _paired_viewers[vi].id));
		_paired_viewers[vi] = _paired_viewers.back();
		_paired_viewers.pop_back();
	}

	// Fork patch: counted in `time_detect_required_blocks`, since it is the rest of the viewer box changes. Done once
	// viewers are no longer iterated, because signal handlers can change them (by resetting the terrain for example).
	emit_queued_mesh_block_exited_signals();
	process_queued_unloads();

	_stats.time_detect_required_blocks = profiling_clock.restart();

	// Fork patch: saving doesn't depend on `can_load_blocks`, otherwise blocks to save would pile up when automatic
	// loading is off. Without a stream, this only clears the list.
	// Saving first, because loading has to know which blocks are being saved.
	if (get_stream().is_null() || get_stream()->is_runnable()) {
		BufferedTaskScheduler &task_scheduler = BufferedTaskScheduler::get_for_current_thread();
		consume_block_data_save_requests(task_scheduler, nullptr, false);
		task_scheduler.flush();
	}

	process_unreadable_blocks();

	// It's possible the user didn't set a stream yet, or it is turned off
	if (can_load_blocks) {
		send_data_load_requests();
	}

	_stats.time_request_blocks_to_load = profiling_clock.restart();
}

void VoxelTerrain::process_viewer_data_box_change(
		const ViewerID viewer_id,
		const Box3i prev_data_box,
		const Box3i new_data_box,
		const bool can_load_blocks
) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(prev_data_box != new_data_box);

	static thread_local StdVector<Vector3i> tls_missing_blocks;
	static thread_local StdVector<Vector3i> tls_found_blocks_positions;

	Ref<VoxelGenerator> generator = get_generator();
	if (generator.is_valid()) {
		generator->process_viewer_diff(viewer_id, new_data_box, prev_data_box);
	}

	// Unview blocks that just fell out of range
	//
	// TODO Any reason to unview old blocks before viewing new blocks?
	// Because if a viewer is removed and another is added, it will reload the whole area even if their box is the same.
	{
		// Fork patch: multiplayer clients don't save blocks they unload, because the server owns them
		const bool may_save = get_stream().is_valid() && get_stream()->is_runnable() && !_is_multiplayer_client;

		tls_missing_blocks.clear();
		tls_found_blocks_positions.clear();

		// Decrement refcounts from loaded blocks, and unload them
		prev_data_box.difference(new_data_box, [this, may_save](Box3i out_of_range_box) {
			// ZN_PRINT_VERBOSE(format("Unview data box {}", out_of_range_box));
			_data->unview_area(
					out_of_range_box,
					0,
					&tls_found_blocks_positions,
					&tls_missing_blocks,
					may_save ? &_blocks_to_save : nullptr
			);
		});

		{
			ZN_PROFILE_SCOPE_NAMED("Unload signals");
			// Remove loading blocks (those were loaded and had their refcount reach zero)
			for (const Vector3i bpos : tls_found_blocks_positions) {
				// Fork patch: the signal is emitted later, under a time budget (`process_queued_unloads`)
				if (_data_blocks_unloaded_signals_due.insert(bpos).second) {
					_data_blocks_unloaded_signals.push_back(bpos);
				}
				// TODO If they were loaded, why would they be in loading blocks?
				// Probably in case we move so fast that blocks haven't even finished loading
				_loading_blocks.erase(bpos);
			}
		}

		// Remove refcount from loading blocks, and cancel loading if it reaches zero
		{
			ZN_PROFILE_SCOPE_NAMED("Cancel missing blocks");
			for (const Vector3i bpos : tls_missing_blocks) {
				auto loading_block_it = _loading_blocks.find(bpos);
				if (loading_block_it == _loading_blocks.end()) {
					ZN_PRINT_VERBOSE("Request to unview a loading block that was never requested");
					// Not expected, but fine I guess
					continue;
				}

				LoadingBlock &loading_block = loading_block_it->second;
				loading_block.viewers.remove();

				if (loading_block.viewers.get() == 0) {
					// No longer want to load it
					// Fork patch: its entry in `_blocks_pending_load`, if any, is skipped by `send_data_load_requests`
					_loading_blocks.erase(loading_block_it);
				}
			}
		}
	}

	// View blocks coming into range
	if (can_load_blocks) {
		const bool require_notifications =
				(_block_enter_notification_enabled ||
				 (_multiplayer_synchronizer != nullptr && _multiplayer_synchronizer->is_server())) &&
				VoxelEngine::get_singleton().viewer_exists(viewer_id) && // Could be a destroyed viewer
				VoxelEngine::get_singleton().is_viewer_requiring_data_block_notifications(viewer_id);

		static thread_local StdVector<VoxelDataBlock> tls_found_blocks;

		tls_missing_blocks.clear();
		tls_found_blocks.clear();
		tls_found_blocks_positions.clear();

		new_data_box.difference(prev_data_box, [this](Box3i box_to_load) {
			// ZN_PRINT_VERBOSE(format("View data box {}", box_to_load));
			_data->view_area(box_to_load, 0, &tls_missing_blocks, &tls_found_blocks_positions, &tls_found_blocks);
		});

		// Schedule loading of missing blocks
		{
			ZN_PROFILE_SCOPE_NAMED("Gather missing blocks");
			for (const Vector3i missing_bpos : tls_missing_blocks) {
				auto loading_block_it = _loading_blocks.find(missing_bpos);

				if (loading_block_it == _loading_blocks.end()) {
					// First viewer to request it
					LoadingBlock new_loading_block;
					new_loading_block.viewers.add();

					if (require_notifications) {
						new_loading_block.viewers_to_notify.push_back(viewer_id);
					}

					new_loading_block.load_request_pending = true;
					_loading_blocks.insert({ missing_bpos, new_loading_block });
					_blocks_pending_load.push_back(missing_bpos);

				} else {
					// More viewers
					LoadingBlock &loading_block = loading_block_it->second;
					loading_block.viewers.add();

					if (require_notifications) {
						loading_block.viewers_to_notify.push_back(viewer_id);
					}
				}
			}
		}

		if (require_notifications) {
			ZN_PROFILE_SCOPE_NAMED("Enter notifications");
			// Notifications for blocks that were already loaded
			for (unsigned int i = 0; i < tls_found_blocks.size(); ++i) {
				const Vector3i bpos = tls_found_blocks_positions[i];
				const VoxelDataBlock &block = tls_found_blocks[i];
				notify_data_block_enter(block, bpos, viewer_id);
			}
		}

		// Make sure to clear this because it holds refcounted stuff. If we don't, it could crash on exit because the
		// voxel engine deinitializes its stuff before thread_locals get destroyed
		tls_found_blocks.clear();

		// TODO viewers with varying flags during the game is not supported at the moment.
		// They have to be re-created, which may cause world re-load...
	}
}

void VoxelTerrain::apply_data_block_response(VoxelEngine::BlockDataOutput &ob) {
	ZN_PROFILE_SCOPE();

	// print_line(String("Receiving {0} blocks").format(varray(output.emerged_blocks.size())));

	if (ob.type == VoxelEngine::BlockDataOutput::TYPE_SAVED) {
		if (ob.dropped) {
			ERR_PRINT(String("Could not save block {0}").format(varray(ob.position)));

		} else if (ob.had_voxels) {
			// Keep the block if a newer version is still waiting to be saved
			auto saving_block_it = _saving_blocks.find(ob.position);
			if (saving_block_it != _saving_blocks.end() && saving_block_it->second.save_id == ob.save_id) {
				_saving_blocks.erase(saving_block_it);
			}

		}
#ifdef VOXEL_ENABLE_INSTANCER
		else if (ob.had_instances && _instancer != nullptr) {
			_instancer->on_data_block_saved(ob.position, ob.lod_index, ob.save_id);
		}
#endif
		return;
	}

	CRASH_COND(
			ob.type != VoxelEngine::BlockDataOutput::TYPE_LOADED &&
			ob.type != VoxelEngine::BlockDataOutput::TYPE_GENERATED
	);

	const Vector3i block_pos = ob.position;

	// Fork patch: the block stays in `_loading_blocks`, so it is not loaded for anyone
	if (ob.read_failed) {
		if (_loading_blocks.find(block_pos) != _loading_blocks.end() &&
			_unreadable_blocks.add_failure(block_pos, Time::get_singleton()->get_ticks_msec())) {
			_unreadable_blocks_report.add(block_pos, ob.lod_index);
		}
		return;
	}

	if (ob.dropped) {
		if (_loading_blocks.find(block_pos) == _loading_blocks.end()) {
			// We are no longer expecting this block, ignore
			return;
		}
		// That block was cancelled, but we are still expecting it.
		// We'll have to request it again.
		ZN_PRINT_VERBOSE(
				format("Received a block loading drop while we were still expecting it: "
					   "lod{} ({}, {}, {}), re-requesting it",
					   int(ob.lod_index),
					   ob.position.x,
					   ob.position.y,
					   ob.position.z)
		);

		++_stats.dropped_block_loads;

		// Fork patch
		LoadingBlock &loading_block = _loading_blocks.find(block_pos)->second;
		if (!loading_block.load_request_pending) {
			loading_block.load_request_pending = true;
			_blocks_pending_load.push_back(ob.position);
		}
		return;
	}

	LoadingBlock loading_block;
	{
		auto loading_block_it = _loading_blocks.find(block_pos);

		if (loading_block_it == _loading_blocks.end()) {
			// That block was not requested or is no longer needed, drop it.
			++_stats.dropped_block_loads;
			return;
		}

		// Using move semantics because it can contain an allocated vector
		loading_block = std::move(loading_block_it->second);

		// Now we got the block. If we still have to drop it, the cause will be an error.
		_loading_blocks.erase(loading_block_it);
		_unreadable_blocks.remove(block_pos);
	}

	ZN_ASSERT_RETURN(ob.voxels != nullptr);

	VoxelDataBlock block(ob.voxels, ob.lod_index);
	block.set_edited(ob.type == VoxelEngine::BlockDataOutput::TYPE_LOADED);
	// Viewers will be set only if the block doesn't already exist
	block.viewers = loading_block.viewers;

	if (block.has_voxels() && block.get_voxels_const().get_size() != Vector3iUtil::create(_data->get_block_size())) {
		// Voxel block size is incorrect, drop it
		ZN_PRINT_ERROR(
				format("Block is different from expected size. Expected {}, got {}",
					   Vector3iUtil::create(_data->get_block_size()),
					   block.get_voxels_const().get_size())
		);
		++_stats.dropped_block_loads;
		return;
	}

	_data->try_set_block(
			block_pos,
			block,
			[
#ifdef DEBUG_ENABLED
					block_pos
#endif
	](VoxelDataBlock &existing_block, const VoxelDataBlock &incoming_block) {
#ifdef DEBUG_ENABLED
				ZN_PRINT_VERBOSE(format("Replacing existing data block {}", block_pos));
#endif
				existing_block.set_voxels(incoming_block.get_voxels_shared());
				existing_block.set_edited(incoming_block.is_edited());
			}
	);

	emit_data_block_loaded(block_pos);

	if (_light_enabled) {
		queue_light_block(block_pos);
	}

	for (unsigned int i = 0; i < loading_block.viewers_to_notify.size(); ++i) {
		const ViewerID viewer_id = loading_block.viewers_to_notify[i];
		notify_data_block_enter(block, block_pos, viewer_id);
	}

	// The block itself might not be suitable for meshing yet, but blocks surrounding it might be now
	// TODO Optimize: initial loading can hang for a while here.
	// Because lots of blocks are loaded at once, which leads to many block queries.
	try_schedule_mesh_update_from_data(
			Box3i(_data->block_to_voxel(block_pos), Vector3iUtil::create(get_data_block_size()))
	);

	// We might have requested some blocks again (if we got a dropped one while we still need them)
	// if (stream_enabled) {
	// 	send_block_data_requests();
	// }

	// if (_instancer != nullptr && ob.instances != nullptr) {
	// 	_instancer->on_data_block_loaded(ob.position, ob.lod_index, std::move(ob.instances));
	// }
}

// Sets voxel data of a block, discarding existing data if any.
// If the given block coordinates are not inside any viewer's area, this function won't do anything and return
// false. If a block is already loading or generating at this position, it will be cancelled.
bool VoxelTerrain::try_set_block_data(Vector3i position, std::shared_ptr<VoxelBuffer> &voxel_data) {
	ZN_PROFILE_SCOPE();
	ERR_FAIL_COND_V(voxel_data == nullptr, false);

	const Vector3i expected_block_size = Vector3iUtil::create(_data->get_block_size());
	ERR_FAIL_COND_V_MSG(
			voxel_data->get_size() != expected_block_size,
			false,
			String("Block size is different from expected size. "
				   "Expected {0}, got {1}")
					.format(varray(expected_block_size, voxel_data->get_size()))
	);

	// Setup viewers count intersecting with this block
	RefCount refcount;
	for (unsigned int i = 0; i < _paired_viewers.size(); ++i) {
		const PairedViewer &viewer = _paired_viewers[i];
		if (viewer.state.data_box.contains(position)) {
			refcount.add();
		}
	}

	if (refcount.get() == 0) {
		// Actually, this block is not even in range. So we may ignore it.
		// If we don't want this behavior, we could introduce a fake viewer that adds a reference to all blocks in
		// this volume as long as it is enabled?
		ZN_PRINT_VERBOSE("Trying to set a data block outside of any viewer range");
		return false;
	}

	// Cancel loading version if any
	_loading_blocks.erase(position);
	_unreadable_blocks.remove(position);

	VoxelDataBlock block(voxel_data, 0);
	// TODO How to set the `edited` flag? Does it matter in use cases for this function?
	block.set_edited(true);
	block.viewers = refcount;

	// Create or update block data
	const bool is_new = _data->try_set_block(
			position, block, [](VoxelDataBlock &existing_block, const VoxelDataBlock &incoming_block) {
				existing_block.set_voxels(incoming_block.get_voxels_shared());
				existing_block.set_edited(incoming_block.is_edited());
			}
	);

	// Fork patch: also sends the block's queued `block_unloaded` first, if any
	if (is_new) {
		emit_data_block_loaded(position);
	}

	if (_light_enabled) {
		queue_light_block(position);
	}

	// The block itself might not be suitable for meshing yet, but blocks surrounding it might be now
	try_schedule_mesh_update_from_data(
			Box3i(_data->block_to_voxel(position), Vector3iUtil::create(get_data_block_size()))
	);

	return true;
}

bool VoxelTerrain::has_data_block(Vector3i position) const {
	return _data->has_block(position, 0);
}

// Fork patch: returns `true` if the pending mesh request of the block can be used instead of sending a new one
bool VoxelTerrain::try_merge_mesh_request(
		const VoxelMeshBlockVT &mesh_block,
		const Span<const std::shared_ptr<VoxelBuffer>> buffers,
		const bool require_visual,
		const bool collision_hint
) const {
	const VoxelMeshBlockVT::PendingMeshRequest &request = mesh_block.pending_mesh_request;
	if (request.started == nullptr) {
		return false;
	}
	if ((require_visual && !request.require_visual) || (collision_hint && !request.collision_hint)) {
		return false;
	}
	if (request.meshing_dependency != _meshing_dependency.get() || request.buffers.size() != buffers.size()) {
		return false;
	}
	for (unsigned int i = 0; i < buffers.size(); ++i) {
		// Blocks can be unloaded, loaded or replaced, but the task only knows those it was created with
		if (request.buffers[i] != buffers[i].get()) {
			return false;
		}
	}
	// Checked last: if the task has not started, what we compared was alive, so no address was reused.
	// Voxels are modified under a lock, which the task takes after setting this, so it can't miss an edit made before.
	if (*request.started) {
		return false;
	}
	return true;
}

void VoxelTerrain::process_meshing() {
	ZN_PROFILE_SCOPE();
	ProfilingClock profiling_clock;

	_stats.dropped_block_meshs = 0;

	// Send mesh updates

	const Transform3D volume_transform = get_global_transform();
	std::shared_ptr<PriorityDependency::ViewersData> shared_viewers_data =
			VoxelEngine::get_singleton().get_shared_viewers_data_from_default_world();

	// const int used_channels_mask = get_used_channels_mask();
	const int mesh_to_data_factor = get_mesh_block_size() / get_data_block_size();

	BufferedTaskScheduler &scheduler = BufferedTaskScheduler::get_for_current_thread();

	for (size_t bi = 0; bi < _blocks_pending_update.size(); ++bi) {
		ZN_PROFILE_SCOPE_NAMED("Block");
		const Vector3i mesh_block_pos = _blocks_pending_update[bi];

		VoxelMeshBlockVT *mesh_block = _mesh_map.get_block(mesh_block_pos);

		// Fork patch: unloaded blocks are not removed from the list, skip them (and duplicates of a block unloaded
		// and scheduled again)
		if (mesh_block == nullptr || !mesh_block->is_in_update_list) {
			continue;
		}
		// Fork patch: waiting to be freed. It is scheduled again if it is viewed again.
		if (mesh_block->mesh_viewers.get() == 0 && mesh_block->collision_viewers.get() == 0) {
			mesh_block->is_in_update_list = false;
			continue;
		}

		// Pad by 1 because meshing requires neighbors
		const Box3i data_box =
				Box3i(mesh_block_pos * mesh_to_data_factor, Vector3iUtil::create(mesh_to_data_factor)).padded(1);

#ifdef DEBUG_ENABLED
		// We must have picked up a valid data block
		{
			// Fork patch: any of them, because bounds can start in the middle of the mesh block
			bool has_data_block = false;
			data_box.padded(-1).for_each_cell([this, &has_data_block](const Vector3i bpos) {
				has_data_block = has_data_block || _data->has_block(bpos, 0);
			});
			ZN_ASSERT_CONTINUE(has_data_block);
		}
#endif

		const bool require_visual = mesh_block->mesh_viewers.get() > 0;
		const bool collision_hint = _generate_collisions && mesh_block->collision_viewers.get() > 0;

		// This iteration order is specifically chosen to match VoxelEngine and threaded access
		FixedArray<std::shared_ptr<VoxelBuffer>, constants::MAX_BLOCK_COUNT_PER_REQUEST> blocks;
		_data->get_blocks_with_voxel_data(data_box, 0, to_span(blocks));
		const unsigned int blocks_count = Vector3iUtil::get_volume_u64(data_box.size);

		// Fork patch
		VoxelMeshBlockVT::PendingMeshRequest &request = mesh_block->pending_mesh_request;
		const bool merged = try_merge_mesh_request(
				*mesh_block, to_span_const(blocks, blocks_count), require_visual, collision_hint
		);
		const uint64_t request_number = merged ? request.number : ++_last_mesh_request;
		if (mesh_block->is_collision_outdated &&
			mesh_block->collision_mesh_request == VoxelMeshBlockVT::NO_MESH_REQUEST) {
			mesh_block->collision_mesh_request = request_number;
		}
		if (mesh_block->instancer_mesh_request == VoxelMeshBlockVT::NO_MESH_REQUEST && require_visual &&
			_data->has_all_blocks_in_area(data_box, 0)) {
			mesh_block->instancer_mesh_request = request_number;
		}
		if (merged) {
			mesh_block->is_in_update_list = false;
			continue;
		}

		// print_line(String("DDD request {0}").format(varray(mesh_request.render_block_position.to_vec3())));
		// We'll allocate this quite often. If it becomes a problem, it should be easy to pool.
		MeshBlockTask *task = ZN_NEW(MeshBlockTask);
		task->volume_id = _volume_id;
		task->mesh_block_position = mesh_block_pos;
		task->lod_index = 0;
		task->meshing_dependency = _meshing_dependency;
		task->require_visual = require_visual;
		task->collision_hint = collision_hint;
		task->data = _data;
		task->blocks = blocks;
		task->blocks_count = blocks_count;

#ifdef DEBUG_ENABLED
		{
			unsigned int count = 0;
			for (unsigned int i = 0; i < task->blocks_count; ++i) {
				if (task->blocks[i] != nullptr) {
					++count;
				}
			}
			// Blocks that were in the list must have been scheduled because we have data for them!
			if (count == 0) {
				ZN_PRINT_ERROR("Unexpected empty block list in meshing block task");
				ZN_DELETE(task);
				continue;
			}
		}
#endif

		init_sparse_grid_priority_dependency(
				task->priority_dependency,
				task->mesh_block_position,
				get_mesh_block_size(),
				shared_viewers_data,
				volume_transform
		);

		// Fork patch
		task->request_number = request_number;
		task->started = make_shared_instance<std::atomic_bool>(false);
		request.started = task->started;
		request.number = request_number;
		request.require_visual = require_visual;
		request.collision_hint = collision_hint;
		request.meshing_dependency = _meshing_dependency.get();
		request.buffers.clear();
		for (unsigned int i = 0; i < blocks_count; ++i) {
			request.buffers.push_back(blocks[i].get());
		}

		scheduler.push_main_task(task);

		mesh_block->is_in_update_list = false;
	}

	scheduler.flush();

	_blocks_pending_update.clear();

	_stats.time_request_blocks_to_update = profiling_clock.restart();

	// print_line(String("d:") + String::num(_dirty_blocks.size()) + String(", q:") +
	// String::num(_block_update_queue.size()));
}

void VoxelTerrain::apply_mesh_update(const VoxelEngine::BlockMeshOutput &ob) {
	ZN_PROFILE_SCOPE();
	// print_line(String("DDD receive {0}").format(varray(ob.position.to_vec3())));

	VoxelMeshBlockVT *block = _mesh_map.get_block(ob.position);
	if (block == nullptr) {
		// print_line("- no longer loaded");
		// That block is no longer loaded, drop the result
		++_stats.dropped_block_meshs;
		return;
	}

	// Fork patch
	bool is_last_request = false;
	if (block->pending_mesh_request.started != nullptr && block->pending_mesh_request.number == ob.request_number) {
		is_last_request = true;
		block->pending_mesh_request = VoxelMeshBlockVT::PendingMeshRequest();
	}

	// Fork patch: the block is waiting to be freed
	if (block->mesh_viewers.get() == 0 && block->collision_viewers.get() == 0) {
		++_stats.dropped_block_meshs;
		return;
	}

	if (ob.type == VoxelEngine::BlockMeshOutput::TYPE_DROPPED) {
		// That block is loaded, but its meshing request was dropped.
		ZN_PRINT_VERBOSE("Received a block mesh drop while we were still expecting it");
		++_stats.dropped_block_meshs;
		// Fork patch: request it again. It can't be dropped again unless viewers move further away. If there is a more
		// recent request, it is enough.
		if (is_last_request && _mesher.is_valid()) {
			try_schedule_mesh_update(*block);
		}
		return;
	}

	// There is a slim chance for some updates to come up just after setting the mesher to null. Avoids a crash.
	if (_mesher.is_null()) {
		++_stats.dropped_block_meshs;
		return;
	}

	// Fork patch: tasks can finish in a different order than they were requested
	if (ob.request_number < block->applied_mesh_request) {
		++_stats.dropped_block_meshs;
		return;
	}
	block->applied_mesh_request = ob.request_number;

	if (block->connectivity_mask != ob.surfaces.connectivity_mask) {
		block->connectivity_mask = ob.surfaces.connectivity_mask;
		// Fork patch: occlusion culling
		update_occlusion_culling_block(*block);
	}

	Ref<ArrayMesh> mesh;
	Ref<Mesh> shadow_occluder_mesh;
	StdVector<uint16_t> material_indices;
	// Fork patch: mesh viewers may have left since the update was requested
	if (ob.visual_was_required && block->mesh_viewers.get() > 0) {
		if (ob.has_mesh_resource) {
			// The mesh was already built as part of the threaded task
			mesh = ob.mesh;
			shadow_occluder_mesh = ob.shadow_occluder_mesh;
			// It can be empty
			material_indices = std::move(ob.mesh_material_indices);
		} else {
			// Can't build meshes in threads, do it here
			material_indices.clear();
			mesh = build_mesh(
					to_span_const(ob.surfaces.surfaces),
					ob.surfaces.primitive_type,
					ob.surfaces.mesh_flags,
					material_indices
			);
			shadow_occluder_mesh = build_mesh(ob.surfaces.shadow_occluder);
		}
	}
	if (mesh.is_valid()) {
		const unsigned int surface_count = mesh->get_surface_count();
		for (unsigned int surface_index = 0; surface_index < surface_count; ++surface_index) {
			const unsigned int material_index = material_indices[surface_index];
			Ref<Material> material = _mesher->get_material_by_index(material_index);
			mesh->surface_set_material(surface_index, material);
		}
	}

	if (mesh.is_null() && block->has_mesh() && !block->is_instancer_exited) {
		// No surface anymore in this block
#ifdef VOXEL_ENABLE_INSTANCER
		if (_instancer != nullptr) {
			_instancer->on_mesh_block_exit(ob.position, ob.lod);
		}
#endif
	}
	// Fork patch: when bounds changed, instances load again, but not with a mesh from before
	const bool is_mesh_in_bounds = ob.request_number >= block->instancer_mesh_request;
#ifdef VOXEL_ENABLE_INSTANCER
	const bool is_mesh_up_to_date = is_last_request && !block->is_in_update_list && !block->is_waiting_for_light;
	if (_instancer != nullptr && mesh.is_null() && ob.visual_was_required && is_mesh_in_bounds && is_mesh_up_to_date &&
		_instancer->is_mesh_block_reloading(ob.position, ob.lod) && block->is_instancer_exited) {
		// No surface is left, and no edit is about to make one. Same as if the ground was removed.
		_instancer->on_mesh_block_reload_canceled(ob.position, ob.lod);
		block->is_instancer_reload_canceled = true;
	}
#endif
	if (is_mesh_in_bounds) {
#ifdef VOXEL_ENABLE_INSTANCER
		if (_instancer != nullptr && block->instancer_mesh_request != 0 && mesh.is_valid() && block->has_mesh() &&
			!block->is_instancer_exited) {
			_instancer->on_mesh_block_exit_before_reload(ob.position, ob.lod);
			block->is_instancer_exited = true;
		}
#endif
		block->instancer_mesh_request = 0;
	} else if (!block->has_mesh()) {
		block->is_instancer_exited = true;
	}
	if (ob.surfaces.surfaces.size() > 0 && mesh.is_valid() && is_mesh_in_bounds &&
		(!block->has_mesh() || block->is_instancer_exited)) {
		block->is_instancer_exited = false;
		// TODO The mesh could come from an edited region!
		// We would have to know if specific voxels got edited, or different from the generator
		// TODO Support multi-surfaces in VoxelInstancer
#ifdef VOXEL_ENABLE_INSTANCER
		if (_instancer != nullptr) {
			_instancer->on_mesh_block_enter(
					ob.position,
					ob.lod,
					ob.surfaces.surfaces[0].arrays,
					ob.surfaces.collision_surface.submesh_vertex_end,
					ob.surfaces.collision_surface.submesh_index_end
			);
			if (block->is_instancer_reload_canceled && !is_mesh_up_to_date) {
				// Ground of this mesh can be gone already
				_instancer->on_mesh_block_edited_before_enter(ob.position, ob.lod);
			}
			block->is_instancer_reload_canceled = false;
		}
#endif
	}

#ifdef TOOLS_ENABLED
	const RenderingServerEnums::ShadowCastingSetting shadow_occluder_mode = _debug_draw_shadow_occluders
			? RenderingServerEnums::SHADOW_CASTING_SETTING_ON
			: RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY;
#endif

	// Fork patch: before `set_mesh`, which applies it to new instances
	block->set_visibility_range_end(get_mesh_visibility_range_end());

	block->set_mesh(
			mesh,
			get_gi_mode(),
			static_cast<RenderingServerEnums::ShadowCastingSetting>(get_shadow_casting()),
			get_render_layers_mask(),
			shadow_occluder_mesh
#ifdef TOOLS_ENABLED
			,
			shadow_occluder_mode
#endif
	);

	if (_material_override.is_valid()) {
		block->set_material_override(_material_override);
	}

	// Fork patch: collision viewers may have come back since the update was requested without collisions. The collision
	// remains disabled until the result of a newer request.
	const bool gen_collisions = _generate_collisions && block->collision_viewers.get() > 0 &&
			(ob.collision_was_required || !block->is_collision_outdated);
	if (gen_collisions) {
		Ref<Shape3D> collision_shape = make_collision_shape_from_mesher_output(ob.surfaces, **_mesher);

		bool debug_collisions = false;
		if (is_inside_tree()) {
			const SceneTree *scene_tree = get_tree();
#if DEBUG_ENABLED
			if (collision_shape.is_valid()) {
				const Color debug_color = zylann::godot::get_shape_3d_default_color(*scene_tree);
				zylann::godot::set_shape_3d_debug_color(**collision_shape, debug_color);
			}
#endif
			debug_collisions = scene_tree->is_debugging_collisions_hint();
		}

		block->set_collision_shape(collision_shape, debug_collisions, this, _collision_margin);

		block->set_collision_layer(_collision_layer);
		block->set_collision_mask(_collision_mask);
	}

	// Fork patch: occlusion culling may keep the block hidden
	update_mesh_block_visibility(*block);
	block->set_collision_enabled(gen_collisions);
	if (ob.request_number >= block->collision_mesh_request) {
		block->is_collision_outdated = false;
	}
	block->set_parent_visible(is_visible_in_tree());
	block->set_parent_transform(get_global_transform());
	// TODO We don't set MESH_UP_TO_DATE anywhere, but it seems to work?
	// Can't set the state because there could be more than one update in progress. Perhaps it needs refactoring.
	// block->set_mesh_state(VoxelMeshBlockVT::MESH_UP_TO_DATE);

	if (block->is_loaded == false) {
		block->is_loaded = true;
		emit_mesh_block_entered(ob.position);
	}
}

Ref<VoxelTool> VoxelTerrain::get_voxel_tool() {
	Ref<VoxelTool> vt = memnew(VoxelToolTerrain(this));
	const int used_channels_mask = get_used_channels_mask();
	// Auto-pick first used channel
	for (int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		if ((used_channels_mask & (1 << channel)) != 0) {
			vt->set_channel(VoxelBuffer::ChannelId(channel));
			break;
		}
	}
	return vt;
}

void VoxelTerrain::set_bounds(Box3i box) {
	Box3i bounds_in_voxels =
			box.clipped(Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(constants::MAX_VOLUME_EXTENT)));

	const int smallest_dimension = get_data_block_size();
	bounds_in_voxels.size = math::max(bounds_in_voxels.size, Vector3iUtil::create(smallest_dimension));

	// Round to block size
	bounds_in_voxels = bounds_in_voxels.snapped(get_data_block_size());

	_data->set_bounds(bounds_in_voxels);

	const unsigned int largest_dimension =
			static_cast<unsigned int>(math::max(math::max(box.size.x, box.size.y), box.size.z));
	if (largest_dimension > MAX_VIEW_DISTANCE_FOR_LARGE_VOLUME) {
		// Cap view distance to make sure you don't accidentally blow up memory when changing parameters
		if (_max_view_distance_voxels > MAX_VIEW_DISTANCE_FOR_LARGE_VOLUME) {
			_max_view_distance_voxels = math::min(_max_view_distance_voxels, MAX_VIEW_DISTANCE_FOR_LARGE_VOLUME);
			notify_property_list_changed();
		}
	}
	// TODO Editor gizmo bounds

	update_configuration_warnings();
}

Box3i VoxelTerrain::get_bounds() const {
	return _data->get_bounds();
}

void VoxelTerrain::set_multiplayer_synchronizer(VoxelTerrainMultiplayerSynchronizer *synchronizer) {
	_multiplayer_synchronizer = synchronizer;
}

const VoxelTerrainMultiplayerSynchronizer *VoxelTerrain::get_multiplayer_synchronizer() const {
	return _multiplayer_synchronizer;
}

void VoxelTerrain::update_multiplayer_role() {
	typedef VoxelTerrainMultiplayerSynchronizer Synchronizer;

	const Synchronizer::PeerRole role = _multiplayer_synchronizer == nullptr
			? Synchronizer::PEER_ROLE_OWNER
			: _multiplayer_synchronizer->get_peer_role();

	if (role == Synchronizer::PEER_ROLE_UNKNOWN) {
		// Keep the last known role: edits of a server that closed its peer must be saved, and those of a client that
		// lost its connection must not
		return;
	}

	const bool is_client = role == Synchronizer::PEER_ROLE_CLIENT;
	if (is_client == _is_multiplayer_client) {
		return;
	}
	_is_multiplayer_client = is_client;

	if (is_client) {
		// Loaded blocks were edited offline or as server. Save them now, since they won't be when they unload.
		if (get_stream().is_valid()) {
			_data->consume_all_modifications(_blocks_to_save, true);
		}
	} else {
		// The client went offline or hosts. Edits so far belong to the server, only the next ones have to be saved.
		StdVector<VoxelData::BlockToSave> discarded_blocks;
		_data->consume_all_modifications(discarded_blocks, false);
	}
}

bool VoxelTerrain::is_area_meshed(const Box3i &box_in_voxels) const {
	// This assumes we store mesh blocks even when there is no mesh
	const Box3i mesh_box = box_in_voxels.downscaled(get_mesh_block_size());
	return mesh_box.all_cells_match([this](Vector3i bpos) {
		const VoxelMeshBlockVT *block = _mesh_map.get_block(bpos);
		return block != nullptr && block->is_loaded && !block->is_collision_outdated;
	});
}

#ifdef TOOLS_ENABLED

void VoxelTerrain::get_configuration_warnings(PackedStringArray &warnings) const {
	VoxelNode::get_configuration_warnings(warnings);

#ifdef VOXEL_ENABLE_GPU
	if (get_generator_use_gpu()) {
		Ref<VoxelGenerator> generator = get_generator();
		if (generator.is_valid() && !generator->supports_shaders()) {
			warnings.append(String("`use_gpu_generation` is enabled, but {0} does not support running on the GPU.")
									.format(varray(generator->get_class())));
		}
	}
#endif

	if (get_bounds().is_empty()) {
		warnings.append(String("Terrain bounds have an empty size."));
	}

	if (has_colored_light_mismatch()) {
		warnings.append(
				ZN_TTR("`colored_light_enabled` must be the same in the terrain and in the mesher, otherwise block "
					   "light in meshes has no color.")
		);
	}
}

#endif

void VoxelTerrain::on_format_changed() {
	_on_stream_params_changed();
}

// DEBUG LAND

void VoxelTerrain::debug_set_draw_enabled(bool enabled) {
#ifdef TOOLS_ENABLED
	_debug_draw_enabled = enabled;
	if (_debug_draw_enabled) {
		if (is_inside_tree()) {
			_debug_renderer.set_world(is_visible_in_tree() ? *get_world_3d() : nullptr);
		}
	} else {
		_debug_renderer.clear();
		// _debug_mesh_update_items.clear();
		// _debug_edit_items.clear();
	}
#endif
}

bool VoxelTerrain::debug_is_draw_enabled() const {
#ifdef TOOLS_ENABLED
	return _debug_draw_enabled;
#else
	return false;
#endif
}

void VoxelTerrain::debug_set_draw_flag(DebugDrawFlag flag_index, bool enabled) {
#ifdef TOOLS_ENABLED
	ERR_FAIL_INDEX(flag_index, DEBUG_DRAW_FLAGS_COUNT);
	if (enabled) {
		_debug_draw_flags |= (1 << flag_index);
	} else {
		_debug_draw_flags &= ~(1 << flag_index);
	}
#endif
}

bool VoxelTerrain::debug_get_draw_flag(DebugDrawFlag flag_index) const {
#ifdef TOOLS_ENABLED
	ERR_FAIL_INDEX_V(flag_index, DEBUG_DRAW_FLAGS_COUNT, false);
	return (_debug_draw_flags & (1 << flag_index)) != 0;
#else
	return false;
#endif
}

void VoxelTerrain::debug_set_draw_shadow_occluders(bool enable) {
#ifdef TOOLS_ENABLED
	if (enable == _debug_draw_shadow_occluders) {
		return;
	}
	_debug_draw_shadow_occluders = enable;
	const RenderingServerEnums::ShadowCastingSetting mode = enable
			? RenderingServerEnums::SHADOW_CASTING_SETTING_ON
			: RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY;
	_mesh_map.for_each_block([mode](VoxelMeshBlockVT &block) {
		if (block.shadow_occluder.is_valid()) {
			block.shadow_occluder.set_cast_shadows_setting(mode);
		}
	});
#endif
}

bool VoxelTerrain::debug_get_draw_shadow_occluders() const {
#ifdef TOOLS_ENABLED
	return _debug_draw_shadow_occluders;
#else
	return false;
#endif
}

#ifdef TOOLS_ENABLED

void VoxelTerrain::process_debug_draw() {
	ZN_PROFILE_SCOPE();

	zylann::godot::DebugRenderer &dr = _debug_renderer;
	dr.begin();

	const Transform3D parent_transform = get_global_transform();

	// Volume bounds
	if (debug_get_draw_flag(DEBUG_DRAW_VOLUME_BOUNDS)) {
		const Box3i bounds_in_voxels = get_bounds();
		const float bounds_in_voxels_len = Vector3(bounds_in_voxels.size).length();

		if (bounds_in_voxels_len < 10000) {
			const Vector3 margin = Vector3(1, 1, 1) * bounds_in_voxels_len * 0.0025f;
			const Vector3 size = bounds_in_voxels.size;
			const Transform3D local_transform(
					Basis().scaled(size + margin * 2.f), Vector3(bounds_in_voxels.position) - margin
			);
			dr.draw_box(parent_transform * local_transform, Color(1, 1, 1));
		}
	}

	if (debug_get_draw_flag(DEBUG_DRAW_VISUAL_AND_COLLISION_BLOCKS)) {
		const int mesh_block_size = get_mesh_block_size();
		_mesh_map.for_each_block([&parent_transform, &dr, mesh_block_size](const VoxelMeshBlockVT &block) {
			Color8 color;
			const bool visual = block.is_visible();
			const bool collision = block.is_collision_enabled();
			if (visual && collision) {
				color = Color8(255, 255, 0, 255);
			} else if (visual) {
				color = Color8(0, 255, 0, 255);
			} else if (collision) {
				color = Color8(255, 0, 0, 255);
			} else {
				return;
			}
			const Vector3i voxel_pos = block.position * mesh_block_size;
			const Transform3D local_transform(
					Basis().scaled(Vector3(mesh_block_size, mesh_block_size, mesh_block_size)), voxel_pos
			);
			const Transform3D t = parent_transform * local_transform;
			dr.draw_box(t, color);
		});
	}

	if (debug_get_draw_flag(DEBUG_DRAW_VOXEL_METADATA)) {
		const int data_block_size = get_data_block_size();
		_data->for_each_block_at_lod_r(
				[&dr, parent_transform, data_block_size](const Vector3i &bpos, const VoxelDataBlock &block) {
					if (block.has_voxels()) {
						const VoxelBuffer &vb = block.get_voxels_const();
						const FlatMapMoveOnly<Vector3i, VoxelMetadata> &meta_map = vb.get_voxel_metadata();
						const Vector3i block_origin = bpos * data_block_size;

						for (auto it = meta_map.begin(); it != meta_map.end(); ++it) {
							const Vector3i rpos = it->key;
							const Transform3D local_transform(Basis(), to_vec3(block_origin + rpos));
							const Transform3D t = parent_transform * local_transform;
							dr.draw_box(t, Color8(255, 255, 0, 255));
						}
					}
				},
				0
		);
	}

	dr.end();
}

#endif

// BINDING LAND

Vector3i VoxelTerrain::_b_voxel_to_data_block(Vector3 pos) const {
	return _data->voxel_to_block(math::floor_to_int(pos));
}

Vector3i VoxelTerrain::_b_data_block_to_voxel(Vector3i pos) const {
	return _data->block_to_voxel(pos);
}

// Explicitly ask to save a block if it was modified
void VoxelTerrain::_b_save_block(Vector3i p_block_pos) {
	VoxelData::BlockToSave to_save;
	if (_data->consume_block_modifications(p_block_pos, to_save)) {
		_blocks_to_save.push_back(to_save);
		return;
	}

	// Fork patch: save it again if its last save failed, unless a newer version is already in the list
	auto saving_block_it = _saving_blocks.find(p_block_pos);
	if (saving_block_it == _saving_blocks.end() ||
		!_streaming_dependency->save_tracker->is_failed({ p_block_pos, 0, false }, saving_block_it->second.save_id)) {
		return;
	}
	for (const VoxelData::BlockToSave &b : _blocks_to_save) {
		if (b.position == p_block_pos) {
			return;
		}
	}
	_blocks_to_save.push_back(VoxelData::BlockToSave{ saving_block_it->second.voxels, p_block_pos, 0 });
}

void VoxelTerrain::_b_set_bounds(AABB aabb) {
	ERR_FAIL_COND(!math::is_valid_size(aabb.size));
	set_bounds(Box3i(math::round_to_int(aabb.position), math::round_to_int(aabb.size)));
}

AABB VoxelTerrain::_b_get_bounds() const {
	const Box3i b = get_bounds();
	return AABB(b.position, b.size);
}

bool VoxelTerrain::_b_try_set_block_data(Vector3i position, Ref<godot::VoxelBuffer> voxel_data) {
	ERR_FAIL_COND_V(voxel_data.is_null(), false);
	std::shared_ptr<VoxelBuffer> buffer = voxel_data->get_buffer_shared();

#ifdef DEBUG_ENABLED
	// It is not allowed to call this function at two different positions with the same voxel buffer
	const StringName &key = VoxelStringNames::get_singleton()._voxel_debug_vt_position;
	if (voxel_data->has_meta(key)) {
		const Vector3i meta_pos = voxel_data->get_meta(key);
		ERR_FAIL_COND_V_MSG(
				meta_pos != position,
				false,
				String("Setting the same {0} at different positions is not supported")
						.format(varray(godot::VoxelBuffer::get_class_static()))
		);
	} else {
		voxel_data->set_meta(key, position);
	}
#endif

	return try_set_block_data(position, buffer);
}

PackedInt32Array VoxelTerrain::_b_get_viewer_network_peer_ids_in_area(Vector3i area_origin, Vector3i area_size) const {
	static thread_local StdVector<ViewerID> s_ids;
	StdVector<ViewerID> &viewer_ids = s_ids;
	viewer_ids.clear();
	get_viewers_in_area(viewer_ids, Box3i(area_origin, area_size));

	PackedInt32Array peer_ids;
	if (viewer_ids.size() == 0) {
		// Fork patch: the pointer of an empty array is null, which is not an error here
		return peer_ids;
	}
	peer_ids.resize(viewer_ids.size());
	// Using direct access because when compiling with GodotCpp the array access syntax is different, also it is a bit
	// faster
	int32_t *peer_ids_data = peer_ids.ptrw();
	ZN_ASSERT_RETURN_V(peer_ids_data != nullptr, peer_ids);
	for (size_t i = 0; i < viewer_ids.size(); ++i) {
		const int peer_id = VoxelEngine::get_singleton().get_viewer_network_peer_id(viewer_ids[i]);
		peer_ids_data[i] = peer_id;
	}

	return peer_ids;
}

bool VoxelTerrain::_b_is_area_meshed(AABB aabb) const {
	return is_area_meshed(Box3i(aabb.position, aabb.size));
}

void VoxelTerrain::_bind_methods() {
	using Self = VoxelTerrain;

	ClassDB::bind_method(D_METHOD("set_material_override", "material"), &Self::set_material_override);
	ClassDB::bind_method(D_METHOD("get_material_override"), &Self::get_material_override);

	ClassDB::bind_method(D_METHOD("set_max_view_distance", "distance_in_voxels"), &Self::set_max_view_distance);
	ClassDB::bind_method(D_METHOD("get_max_view_distance"), &Self::get_max_view_distance);

	// Fork patch
	ClassDB::bind_method(D_METHOD("set_mesh_visibility_range", "distance_in_blocks"), &Self::set_mesh_visibility_range);
	ClassDB::bind_method(D_METHOD("get_mesh_visibility_range"), &Self::get_mesh_visibility_range);

	ClassDB::bind_method(
			D_METHOD("set_block_enter_notification_enabled", "enabled"), &Self::set_block_enter_notification_enabled
	);
	ClassDB::bind_method(D_METHOD("is_block_enter_notification_enabled"), &Self::is_block_enter_notification_enabled);

	ClassDB::bind_method(
			D_METHOD("set_area_edit_notification_enabled", "enabled"), &Self::set_area_edit_notification_enabled
	);
	ClassDB::bind_method(D_METHOD("is_area_edit_notification_enabled"), &Self::is_area_edit_notification_enabled);

	ClassDB::bind_method(D_METHOD("get_generate_collisions"), &Self::get_generate_collisions);
	ClassDB::bind_method(D_METHOD("set_generate_collisions", "enabled"), &Self::set_generate_collisions);

	ClassDB::bind_method(D_METHOD("get_collision_layer"), &Self::get_collision_layer);
	ClassDB::bind_method(D_METHOD("set_collision_layer", "layer"), &Self::set_collision_layer);

	ClassDB::bind_method(D_METHOD("get_collision_mask"), &Self::get_collision_mask);
	ClassDB::bind_method(D_METHOD("set_collision_mask", "mask"), &Self::set_collision_mask);

	ClassDB::bind_method(D_METHOD("get_collision_margin"), &Self::get_collision_margin);
	ClassDB::bind_method(D_METHOD("set_collision_margin", "margin"), &Self::set_collision_margin);

	ClassDB::bind_method(D_METHOD("voxel_to_data_block", "voxel_pos"), &Self::_b_voxel_to_data_block);
	ClassDB::bind_method(D_METHOD("data_block_to_voxel", "block_pos"), &Self::_b_data_block_to_voxel);

	ClassDB::bind_method(D_METHOD("get_data_block_size"), &Self::get_data_block_size);

	ClassDB::bind_method(D_METHOD("get_mesh_block_size"), &Self::get_mesh_block_size);
	ClassDB::bind_method(D_METHOD("set_mesh_block_size", "size"), &Self::set_mesh_block_size);

	ClassDB::bind_method(D_METHOD("get_statistics"), &Self::_b_get_statistics);
#ifdef VOXEL_TESTS
	ClassDB::bind_method(D_METHOD("_debug_get_shown_mesh_counts"), &Self::_b_debug_get_shown_mesh_counts);
#endif

	ClassDB::bind_method(D_METHOD("save_block", "position"), &Self::_b_save_block);

	ClassDB::bind_method(D_METHOD("set_automatic_loading_enabled", "enable"), &Self::set_automatic_loading_enabled);
	ClassDB::bind_method(
			D_METHOD("set_light_surface_heights_enabled", "enabled"), &VoxelTerrain::set_light_surface_heights_enabled
	);
	ClassDB::bind_method(D_METHOD("is_light_surface_heights_enabled"), &VoxelTerrain::is_light_surface_heights_enabled);
	ClassDB::bind_method(D_METHOD("set_light_enabled", "enabled"), &VoxelTerrain::set_light_enabled);
	ClassDB::bind_method(D_METHOD("is_light_enabled"), &VoxelTerrain::is_light_enabled);

	ClassDB::bind_method(D_METHOD("set_colored_light_enabled", "enabled"), &VoxelTerrain::set_colored_light_enabled);
	ClassDB::bind_method(D_METHOD("is_colored_light_enabled"), &VoxelTerrain::is_colored_light_enabled);

	ClassDB::bind_method(
			D_METHOD("set_occlusion_culling_enabled", "enabled"), &VoxelTerrain::set_occlusion_culling_enabled
	);
	ClassDB::bind_method(D_METHOD("is_occlusion_culling_enabled"), &VoxelTerrain::is_occlusion_culling_enabled);
	ClassDB::bind_method(
			D_METHOD("set_occlusion_culling_keep_shadows", "enabled"), &VoxelTerrain::set_occlusion_culling_keep_shadows
	);
	ClassDB::bind_method(
			D_METHOD("is_occlusion_culling_keep_shadows"), &VoxelTerrain::is_occlusion_culling_keep_shadows
	);
	ClassDB::bind_method(
			D_METHOD("set_occlusion_culling_camera_path", "path"), &VoxelTerrain::set_occlusion_culling_camera_path
	);
	ClassDB::bind_method(
			D_METHOD("get_occlusion_culling_camera_path"), &VoxelTerrain::get_occlusion_culling_camera_path
	);

	ClassDB::bind_method(D_METHOD("is_automatic_loading_enabled"), &Self::is_automatic_loading_enabled);

#ifdef VOXEL_ENABLE_GPU
	ClassDB::bind_method(D_METHOD("set_generator_use_gpu", "enable"), &Self::set_generator_use_gpu);
	ClassDB::bind_method(D_METHOD("get_generator_use_gpu"), &Self::get_generator_use_gpu);
#endif

	// TODO Rename `_voxel_bounds`
	ClassDB::bind_method(D_METHOD("set_bounds", "bounds"), &Self::_b_set_bounds);
	ClassDB::bind_method(D_METHOD("get_bounds"), &Self::_b_get_bounds);

	ClassDB::bind_method(D_METHOD("try_set_block_data", "position", "voxels"), &Self::_b_try_set_block_data);

	ClassDB::bind_method(
			D_METHOD("get_viewer_network_peer_ids_in_area", "area_origin", "area_size"),
			&Self::_b_get_viewer_network_peer_ids_in_area
	);

	ClassDB::bind_method(D_METHOD("has_data_block", "block_position"), &Self::has_data_block);
	ClassDB::bind_method(D_METHOD("is_area_meshed", "area_in_voxels"), &Self::_b_is_area_meshed);

	ClassDB::bind_method(D_METHOD("debug_set_draw_enabled", "enabled"), &Self::debug_set_draw_enabled);
	ClassDB::bind_method(D_METHOD("debug_is_draw_enabled"), &Self::debug_is_draw_enabled);
	ClassDB::bind_method(D_METHOD("debug_set_draw_flag", "flag_index", "enabled"), &Self::debug_set_draw_flag);
	ClassDB::bind_method(D_METHOD("debug_get_draw_flag", "flag_index"), &Self::debug_get_draw_flag);

	ClassDB::bind_method(
			D_METHOD("debug_set_draw_shadow_occluders", "enabled"), &Self::debug_set_draw_shadow_occluders
	);
	ClassDB::bind_method(D_METHOD("debug_get_draw_shadow_occluders"), &Self::debug_get_draw_shadow_occluders);

#ifdef ZN_GODOT
	GDVIRTUAL_BIND(_on_data_block_entered, "info");
	GDVIRTUAL_BIND(_on_area_edited, "area_origin", "area_size");
#endif

	ADD_GROUP("Bounds", "");

	ADD_PROPERTY(PropertyInfo(Variant::AABB, "bounds"), "set_bounds", "get_bounds");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_view_distance"), "set_max_view_distance", "get_max_view_distance");
	// Fork patch
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "mesh_visibility_range", PROPERTY_HINT_RANGE, "0,64,1,or_greater"),
			"set_mesh_visibility_range",
			"get_mesh_visibility_range"
	);

	ADD_GROUP("Collisions", "");

	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "generate_collisions"), "set_generate_collisions", "get_generate_collisions"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "collision_layer", PROPERTY_HINT_LAYERS_3D_PHYSICS),
			"set_collision_layer",
			"get_collision_layer"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS),
			"set_collision_mask",
			"get_collision_mask"
	);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "collision_margin"), "set_collision_margin", "get_collision_margin");

	ADD_GROUP("Materials", "");

	ADD_PROPERTY(
			PropertyInfo(
					Variant::OBJECT,
					"material_override",
					PROPERTY_HINT_RESOURCE_TYPE,
					zylann::godot::MATERIAL_3D_PROPERTY_HINT_STRING
			),
			"set_material_override",
			"get_material_override"
	);

	ADD_GROUP("Networking", "");

	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "block_enter_notification_enabled"),
			"set_block_enter_notification_enabled",
			"is_block_enter_notification_enabled"
	);

	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "area_edit_notification_enabled"),
			"set_area_edit_notification_enabled",
			"is_area_edit_notification_enabled"
	);

	// This may be set to false in multiplayer designs where the server is the one sending the blocks
	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "automatic_loading_enabled"),
			"set_automatic_loading_enabled",
			"is_automatic_loading_enabled"
	);

	// Fork patch
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "light_enabled"), "set_light_enabled", "is_light_enabled");
	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "colored_light_enabled"),
			"set_colored_light_enabled",
			"is_colored_light_enabled"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "occlusion_culling_enabled"),
			"set_occlusion_culling_enabled",
			"is_occlusion_culling_enabled"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "light_surface_heights_enabled"),
			"set_light_surface_heights_enabled",
			"is_light_surface_heights_enabled"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "occlusion_culling_keep_shadows"),
			"set_occlusion_culling_keep_shadows",
			"is_occlusion_culling_keep_shadows"
	);
	ADD_PROPERTY(
			PropertyInfo(
					Variant::NODE_PATH, "occlusion_culling_camera_path", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Camera3D"
			),
			"set_occlusion_culling_camera_path",
			"get_occlusion_culling_camera_path"
	);

	ADD_GROUP("Advanced", "");

	ADD_PROPERTY(PropertyInfo(Variant::INT, "mesh_block_size"), "set_mesh_block_size", "get_mesh_block_size");
#ifdef VOXEL_ENABLE_GPU
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "use_gpu_generation"), "set_generator_use_gpu", "get_generator_use_gpu");
#endif

	ADD_GROUP("Debug", "debug_");

	// Debug drawing is not persistent

	BIND_ENUM_CONSTANT(DEBUG_DRAW_VOLUME_BOUNDS);
	BIND_ENUM_CONSTANT(DEBUG_DRAW_VISUAL_AND_COLLISION_BLOCKS);
	BIND_ENUM_CONSTANT(DEBUG_DRAW_VOXEL_METADATA);
	BIND_ENUM_CONSTANT(DEBUG_DRAW_FLAGS_COUNT);

	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "debug_draw_enabled", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR),
			"debug_set_draw_enabled",
			"debug_is_draw_enabled"
	);

#define ADD_DEBUG_DRAW_FLAG(m_name, m_flag)                                                                            \
	ADD_PROPERTYI(                                                                                                     \
			PropertyInfo(Variant::BOOL, m_name, PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR),                        \
			"debug_set_draw_flag",                                                                                     \
			"debug_get_draw_flag",                                                                                     \
			m_flag                                                                                                     \
	);

	ADD_DEBUG_DRAW_FLAG("debug_draw_volume_bounds", DEBUG_DRAW_VOLUME_BOUNDS);
	ADD_DEBUG_DRAW_FLAG("debug_draw_visual_and_collision_blocks", DEBUG_DRAW_VISUAL_AND_COLLISION_BLOCKS);
	ADD_DEBUG_DRAW_FLAG("debug_draw_voxel_metadata", DEBUG_DRAW_VOXEL_METADATA);

	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "debug_draw_shadow_occluders", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR),
			"debug_set_draw_shadow_occluders",
			"debug_get_draw_shadow_occluders"
	);

	// TODO Add back access to block, but with an API securing multithreaded access
	ADD_SIGNAL(MethodInfo("block_loaded", PropertyInfo(Variant::VECTOR3I, "position")));
	ADD_SIGNAL(MethodInfo("block_unloaded", PropertyInfo(Variant::VECTOR3I, "position")));
	// Fork patch
	ADD_SIGNAL(MethodInfo("block_light_changed", PropertyInfo(Variant::VECTOR3I, "position")));

	ADD_SIGNAL(MethodInfo("mesh_block_entered", PropertyInfo(Variant::VECTOR3I, "position")));
	ADD_SIGNAL(MethodInfo("mesh_block_exited", PropertyInfo(Variant::VECTOR3I, "position")));
}

} // namespace zylann::voxel
