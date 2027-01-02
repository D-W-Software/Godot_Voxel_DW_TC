#include "voxel_volume.h"
#include "../../constants/voxel_constants.h"
#include "../../constants/voxel_string_names.h"
#include "../../edition/voxel_tool_volume.h"
#include "../../engine/voxel_engine_updater.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_data_block.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/display_server.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/mesh_instance_3d.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/object_weak_ref.h"
#include "../../util/profiling.h"
#include "volume_serializer.h"

using namespace zylann::godot;

namespace zylann::voxel {

namespace {

SceneTree *get_scene_tree() {
#if defined(ZN_GODOT)
	return Object::cast_to<SceneTree>(OS::get_singleton()->get_main_loop());
#elif defined(ZN_GODOT_EXTENSION)
	return Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
#endif
}

bool is_headless() {
	const DisplayServer *display_server = DisplayServer::get_singleton();
	return display_server == nullptr || display_server->get_name() == "headless";
}

} // namespace

VoxelVolume::VoxelVolume() {
	set_notify_transform(true);
	_meshes.set_enabled(!is_headless(), _blocks);

	_data = make_shared_instance<VoxelData>();
	_data->set_bounds(Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(constants::MAX_VOLUME_EXTENT)));
	// Blocks that are not in the storage are known to be air
	_data->set_streaming_enabled(false);
	_data->set_full_load_completed(true);
}

void VoxelVolume::set_mesher(Ref<VoxelMesher> mesher) {
	if (mesher == _mesher) {
		return;
	}
	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	// Deferred, because resources can be changed by other threads.
	// The name of the method is used in all connections of volumes, because volumes can be freed between a signal and
	// the call of the handler. In extensions, `callable_mp` would access the freed volume.
	const Callable changed_handler(this, sn._on_mesher_changed);
	if (_mesher.is_valid()) {
		_mesher->disconnect(sn.changed, changed_handler);
	}
	_mesher = mesher;
	if (_mesher.is_valid()) {
		_mesher->connect(sn.changed, changed_handler, Object::CONNECT_DEFERRED);
	}
	on_mesher_changed();
	update_configuration_warnings();
}

void VoxelVolume::on_mesher_changed() {
	update_library_connection();
	_meshes.set_mesher(_mesher, _blocks);
	schedule_meshing();
}

void VoxelVolume::update_library_connection() {
	Ref<VoxelBlockyLibraryBase> library;
	Ref<VoxelMesherBlocky> blocky_mesher = _mesher;
	if (blocky_mesher.is_valid()) {
		library = blocky_mesher->get_library();
	}
	if (library == _library) {
		return;
	}
	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	const Callable baked_handler(this, sn._on_library_baked);
	if (_library.is_valid()) {
		_library->disconnect(sn.baked, baked_handler);
	}
	_library = library;
	if (_library.is_null()) {
		return;
	}
	bool is_baked;
	{
		RWLockRead rlock(_library->get_baked_data_rw_lock());
		is_baked = _library->get_baked_data().bake_id != 0;
	}
	if (!is_baked) {
		// Terrains do the same. Libraries loaded from files are not baked yet.
		_library->bake();
	}
	_library->connect(sn.baked, baked_handler, Object::CONNECT_DEFERRED);
}

void VoxelVolume::on_library_baked() {
	remesh_all_blocks();
}

void VoxelVolume::remesh_all_blocks() {
	if (_mesher.is_null()) {
		return;
	}
	_meshes.update_all(_blocks);
	schedule_meshing();
}

void VoxelVolume::set_material_override(Ref<Material> material) {
	_material_override = material;
	_meshes.set_material_override(material);
}

Ref<Material> VoxelVolume::get_material_override() const {
	return _material_override;
}

void VoxelVolume::_on_gi_mode_changed() {
	const GeometryInstance3D::GIMode mode = get_gi_mode();
	_meshes.for_each_chunk([mode](VoxelMeshBlockVT &chunk) { chunk.set_gi_mode(mode); });
}

void VoxelVolume::_on_shadow_casting_changed() {
	const RenderingServerEnums::ShadowCastingSetting mode =
			static_cast<RenderingServerEnums::ShadowCastingSetting>(get_shadow_casting());
	_meshes.for_each_chunk([mode](VoxelMeshBlockVT &chunk) { chunk.set_shadow_casting(mode); });
}

void VoxelVolume::_on_render_layers_mask_changed() {
	const int mask = get_render_layers_mask();
	_meshes.for_each_chunk([mask](VoxelMeshBlockVT &chunk) { chunk.set_render_layers_mask(mask); });
}

Node3D *VoxelVolume::convert_to_nodes(const BitField<NodeConversionFlags> flags) const {
	if (!_meshes.is_enabled() && _mesher.is_valid() && !is_empty()) {
		ZN_PRINT_WARNING(
				"The nodes have no meshes, because Godot runs without a screen. Enable `build_meshes_when_headless` "
				"and wait for the signal `meshed` before."
		);
	}
	Node3D *root = memnew(Node3D);
	if (!get_name().is_empty()) {
		root->set_name(get_name());
	}
	root->set_transform(get_transform());

	const VolumeMeshes::Chunks &chunks = _meshes.get_chunks();
	for (auto it = chunks.begin(); it != chunks.end(); ++it) {
		const Vector3i position = it->first;
		Ref<Mesh> mesh = it->second->get_mesh();
		if (mesh.is_null()) {
			continue;
		}
		MeshInstance3D *mi = memnew(MeshInstance3D);
		mi->set_name(String("Chunk_{0}_{1}_{2}").format(varray(position.x, position.y, position.z)));
		mi->set_mesh(mesh);
		mi->set_position(Vector3(position * _chunk_size));
		mi->set_gi_mode(get_gi_mode());
		mi->set_cast_shadows_setting(get_shadow_casting());
		mi->set_layer_mask(get_render_layers_mask());
		if (flags.has_flag(NODE_CONVERSION_INCLUDE_MATERIAL_OVERRIDES)) {
			mi->set_material_override(_material_override);
		}
		root->add_child(mi);
	}
	return root;
}

void VoxelVolume::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD:
			reset_shown_transform();
			_meshes.update_visibility(*this);
			_meshes.update_world(*this);
			if (_meshes.get_body() != nullptr) {
				_meshes.get_body()->enter_world(*this);
				schedule_waking();
			}
			break;
		case NOTIFICATION_EXIT_WORLD:
			set_interpolating(false);
			if (_meshes.get_body() != nullptr) {
				_meshes.get_body()->exit_world();
			}
			_meshes.for_each_chunk([](VoxelMeshBlockVT &chunk) { chunk.set_world(Ref<World3D>()); });
			break;
		case NOTIFICATION_VISIBILITY_CHANGED:
			_meshes.update_visibility(*this);
			break;
		case NOTIFICATION_TRANSFORM_CHANGED:
			if (is_inside_tree()) {
				on_transform_changed();
			}
			break;
		case NOTIFICATION_RESET_PHYSICS_INTERPOLATION:
			// Also comes when the node was added to the tree, after it got its position
			if (is_inside_tree()) {
				reset_shown_transform();
				if (_meshes.get_body() != nullptr) {
					_meshes.get_body()->jump(get_global_transform());
					schedule_waking();
				}
			}
			break;
		default:
			break;
	}
}

void VoxelVolume::reset_shown_transform() {
	_shown_transform.reset(get_global_transform(), Engine::get_singleton()->get_physics_frames());
	_meshes.update_transform(*this);
}

void VoxelVolume::on_transform_changed() {
	const Engine &engine = *Engine::get_singleton();
	VolumeBody *body = _meshes.get_body();
	if (body != nullptr) {
		if (engine.is_in_physics_frame()) {
			body->move(get_global_transform());
		} else {
			body->jump(get_global_transform());
		}
		schedule_waking();
	}
	// Moves made in other frames are shown immediately, like without interpolation
	if (!engine.is_in_physics_frame() || !is_physics_interpolated_and_enabled()) {
		set_interpolating(false);
		reset_shown_transform();
		return;
	}
	_shown_transform.move(get_global_transform(), engine.get_physics_frames());
	set_interpolating(true);
}

void VoxelVolume::on_interpolation_frame() {
	const Engine &engine = *Engine::get_singleton();
	if (!_shown_transform.update(engine.get_physics_frames(), engine.get_physics_interpolation_fraction())) {
		set_interpolating(false);
	}
	_meshes.update_transform(*this);
}

void VoxelVolume::set_interpolating(const bool enabled) {
	if (_is_interpolating == enabled) {
		return;
	}
	SceneTree *tree = get_scene_tree();
	ZN_ASSERT_RETURN(tree != nullptr);
	_is_interpolating = enabled;
	// Unlike processing of the node, this also works while the node is paused
	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	const Callable handler(this, sn._on_interpolation_frame);
	if (enabled) {
		tree->connect(sn.process_frame, handler);
	} else {
		tree->disconnect(sn.process_frame, handler);
	}
}

void VoxelVolume::teleport(const Transform3D global_transform) {
	ERR_FAIL_COND(!is_inside_tree());
	set_global_transform(global_transform);
	// The notification about the new transform comes later. Nothing is left to do then.
	reset_shown_transform();
	set_interpolating(false);
	if (_meshes.get_body() != nullptr) {
		_meshes.get_body()->jump(get_global_transform());
		schedule_waking();
	}
}

void VoxelVolume::schedule_waking() {
	VolumeBody *body = _meshes.get_body();
	if (_waking_scheduled || body == nullptr || !body->is_waking_pending()) {
		return;
	}
	SceneTree *tree = get_scene_tree();
	ZN_ASSERT_RETURN(tree != nullptr);
	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	tree->connect(sn.physics_frame, Callable(this, sn._on_physics_frame), Object::CONNECT_ONE_SHOT);
	_waking_scheduled = true;
}

void VoxelVolume::on_physics_frame() {
	_waking_scheduled = false;
	if (_meshes.get_body() != nullptr) {
		_meshes.get_body()->wake_pending_bodies();
	}
}

const Transform3D &VoxelVolume::get_shown_transform() const {
	return _shown_transform.get_shown();
}

#ifdef VOXEL_TESTS

Transform3D VoxelVolume::_b_test_get_shown_transform() const {
	return get_shown_transform();
}

// Shapes of the body, chunks that have some, and how many times shapes of a chunk were requested
Vector3i VoxelVolume::_b_test_get_body_stats() const {
	const VolumeBody *body = _meshes.get_body();
	return Vector3i(
			body != nullptr ? body->get_shape_count() : 0,
			body != nullptr ? body->get_chunks().size() : 0,
			_meshes.get_shapes_request_count()
	);
}

#endif

Ref<VoxelMesher> VoxelVolume::get_mesher() const {
	return _mesher;
}

void VoxelVolume::set_stream(Ref<VoxelStream> stream) {
	ERR_FAIL_COND_MSG(stream.is_valid(), "VoxelVolume can't have a stream");
}

void VoxelVolume::set_generator(Ref<VoxelGenerator> generator) {
	ERR_FAIL_COND_MSG(generator.is_valid(), "VoxelVolume can't have a generator");
}

VoxelData &VoxelVolume::get_storage() const {
	return *_data;
}

Ref<VoxelTool> VoxelVolume::get_voxel_tool() {
	Ref<VoxelTool> tool = memnew(VoxelToolVolume(this));
	// Like terrains, start with the first channel the mesher uses
	const int used_channels_mask = get_used_channels_mask();
	for (int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		if ((used_channels_mask & (1 << channel)) != 0) {
			tool->set_channel(VoxelBuffer::ChannelId(channel));
			break;
		}
	}
	return tool;
}

void VoxelVolume::on_format_changed() {
	const VoxelFormat format = get_internal_format();
	if (format == _data->get_format()) {
		return;
	}
	if (!_blocks.empty()) {
		ZN_PRINT_WARNING("Changing the format of a VoxelVolume removes its voxels");
		clear();
	}
	_data->set_format(format);
}

void VoxelVolume::set_max_size(const int size) {
	ERR_FAIL_COND_MSG(size < 1 || size > MAX_MAX_SIZE, "The maximum size must be between 1 and 1024");
	ERR_FAIL_COND_MSG(
			_used_box.size.x > size || _used_box.size.y > size || _used_box.size.z > size,
			"The volume is already larger than this maximum size"
	);
	_max_size = size;
}

int VoxelVolume::get_max_size() const {
	return _max_size;
}

void VoxelVolume::set_chunk_size(const int size) {
	ERR_FAIL_COND_MSG(size != 8 && size != 16, "The chunk size must be 8 or 16");
	if (size == _chunk_size) {
		return;
	}
	_chunk_size = size;
	_meshes.set_chunk_size(size, _blocks);
	schedule_meshing();
}

int VoxelVolume::get_chunk_size() const {
	return _chunk_size;
}

void VoxelVolume::set_build_meshes_when_headless(const bool enabled) {
	_build_meshes_when_headless = enabled;
	_meshes.set_enabled(enabled || !is_headless(), _blocks);
	schedule_meshing();
}

bool VoxelVolume::get_build_meshes_when_headless() const {
	return _build_meshes_when_headless;
}

void VoxelVolume::set_body_enabled(const bool enabled) {
	_meshes.set_body_enabled(enabled, *this, _blocks);
	schedule_meshing();
}

bool VoxelVolume::is_body_enabled() const {
	return _meshes.get_body() != nullptr;
}

RID VoxelVolume::get_body_rid() const {
	return _meshes.get_body() != nullptr ? _meshes.get_body()->get_rid() : RID();
}

void VoxelVolume::set_collision_layer(const int layer) {
	_collision_layer = layer;
	if (_meshes.get_body() != nullptr) {
		_meshes.get_body()->set_collision_layer(layer);
	}
}

int VoxelVolume::get_collision_layer() const {
	return _collision_layer;
}

void VoxelVolume::set_collision_mask(const int mask) {
	_collision_mask = mask;
	if (_meshes.get_body() != nullptr) {
		_meshes.get_body()->set_collision_mask(mask);
	}
}

int VoxelVolume::get_collision_mask() const {
	return _collision_mask;
}

void VoxelVolume::set_collision_voxel_mask(const uint32_t mask) {
	_meshes.set_collision_voxel_mask(mask, _blocks);
	schedule_meshing();
}

uint32_t VoxelVolume::get_collision_voxel_mask() const {
	return _meshes.get_collision_voxel_mask();
}

Box3i VoxelVolume::get_used_box() const {
	return _used_box;
}

int64_t VoxelVolume::get_voxel_count() const {
	return static_cast<int64_t>(_voxel_count);
}

bool VoxelVolume::is_empty() const {
	return _voxel_count == 0;
}

void VoxelVolume::clear() {
	if (_blocks.empty()) {
		return;
	}
	_data->reset_maps();
	_blocks.clear();
	_emptied = _emptied || _voxel_count > 0;
	_voxel_count = 0;
	const Box3i box = _used_box;
	_used_box = Box3i();
	_meshes.update_box(box, _blocks);
	schedule_signals(box);
}

void VoxelVolume::set_origin(const Vector3i origin) {
	_origin = origin;
}

Vector3i VoxelVolume::get_origin() const {
	return _origin;
}

PackedByteArray VoxelVolume::save_to_bytes() const {
	StdVector<Vector3i> positions;
	positions.reserve(_blocks.size());
	for (auto it = _blocks.begin(); it != _blocks.end(); ++it) {
		positions.push_back(it->first);
	}
	StdVector<uint8_t> encoded;
	PackedByteArray bytes;
	if (VolumeSerializer::save(*_data, std::move(positions), _origin, encoded)) {
		copy_to(bytes, to_span_const(encoded));
	}
	return bytes;
}

Error VoxelVolume::load_from_bytes(const PackedByteArray bytes) {
	ZN_PROFILE_SCOPE();

	VolumeSerializer::LoadedVolume loaded;
	const Error error =
			VolumeSerializer::load(to_span(bytes), _data->get_format(), _data->get_bounds(), _max_size, loaded);
	if (error != OK) {
		return error;
	}

	clear();
	for (VolumeSerializer::Block &block : loaded.blocks) {
		_data->try_set_block(block.position, VoxelDataBlock(block.voxels, 0));
	}
	if (!loaded.used_box.is_empty()) {
		post_edit(loaded.used_box);
	}
	_origin = loaded.origin;
	return OK;
}

bool VoxelVolume::can_add_box(const Box3i box) const {
	// Checking the position first keeps the calculations after it within the range of integers
	const Box3i bounds = _data->get_bounds();
	if (box.is_empty() || !bounds.contains(box.position) || !bounds.contains(box)) {
		return false;
	}
	const Vector3i size = merge_volume_boxes(_used_box, box).size;
	return size.x <= _max_size && size.y <= _max_size && size.z <= _max_size;
}

void VoxelVolume::post_edit(const Box3i box) {
	ZN_PROFILE_SCOPE();

	StdVector<Vector3i> positions;
	_data->get_block_positions_in_voxel_area(box, 0, positions);
	if (positions.empty()) {
		// There was only air, and there still is
		return;
	}

	const uint64_t prev_voxel_count = _voxel_count;
	bool shrunk = false;
	for (const Vector3i bpos : positions) {
		update_block(bpos, shrunk);
	}
	if (shrunk) {
		_used_box = Box3i();
		for (auto it = _blocks.begin(); it != _blocks.end(); ++it) {
			_used_box = merge_volume_boxes(_used_box, it->second.box);
		}
	}
	_emptied = _emptied || (prev_voxel_count > 0 && _voxel_count == 0);
	_meshes.update_box(box, _blocks);
	schedule_signals(box);
}

void VoxelVolume::update_block(const Vector3i bpos, bool &out_shrunk) {
	VolumeContents contents;
	{
		SpatialLock3D::Read srlock(_data->get_spatial_lock(0), BoxBounds3i::from_position(bpos));
		const std::shared_ptr<VoxelBuffer> voxels = _data->try_get_block_voxels(bpos);
		if (voxels != nullptr) {
			contents = get_volume_contents(*voxels, VOLUME_MATTER_CHANNELS_MASK, nullptr);
		}
	}
	if (!contents.box.is_empty()) {
		contents.box.position += _data->block_to_voxel(bpos);
	}

	VolumeContents prev_contents;
	auto it = _blocks.find(bpos);
	if (it != _blocks.end()) {
		prev_contents = it->second;
	}

	if (contents.box.is_empty()) {
		_data->unload_blocks(Box3i(bpos, Vector3i(1, 1, 1)), 0, nullptr);
		if (it != _blocks.end()) {
			_blocks.erase(it);
		}
	} else {
		_blocks[bpos] = contents;
	}

	_voxel_count = _voxel_count - prev_contents.voxel_count + contents.voxel_count;
	// Blocks that don't touch a side of the used box can't make it smaller
	if (!prev_contents.box.is_empty() && !_used_box.padded(-1).contains(prev_contents.box) &&
		(contents.box.is_empty() || !contents.box.contains(prev_contents.box))) {
		out_shrunk = true;
	} else {
		_used_box = merge_volume_boxes(_used_box, contents.box);
	}
}

void VoxelVolume::schedule_signals(const Box3i box) {
	_changed_box = merge_volume_boxes(_changed_box, box);
	_meshed_pending = true;
	schedule_process_frame();
}

void VoxelVolume::schedule_meshing() {
	// If nothing has to be meshed, as in volumes that are being created, `meshed` is not emitted
	if (!_meshes.is_up_to_date()) {
		_meshed_pending = true;
	}
	if (_meshed_pending) {
		schedule_process_frame();
	}
	schedule_waking();
}

void VoxelVolume::schedule_process_frame() {
	if (_process_frame_scheduled) {
		return;
	}
	// Deferred calls can run several times in a frame, and nodes only process inside the tree
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	tree->connect(sn.process_frame, Callable(this, sn._on_process_frame), Object::CONNECT_ONE_SHOT);
	_process_frame_scheduled = true;
}

void VoxelVolume::on_process_frame() {
	_process_frame_scheduled = false;
	process_changes();
}

void VoxelVolume::process_changes() {
	const AABB changed_box(_changed_box.position, _changed_box.size);
	const bool emptied = _emptied;
	// Handlers can make edits, and free the volume
	ObjectWeakRef<VoxelVolume> self;
	self.set(this);
	_changed_box = Box3i();
	_emptied = false;

	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	if (changed_box.has_volume()) {
		emit_signal(sn.changed, changed_box);
	}
	// It can have been filled again since
	if (emptied && self.get() != nullptr && is_empty()) {
		emit_signal(sn.emptied);
	}
	if (self.get() == nullptr) {
		return;
	}
	if (!_meshes.is_building() && !_meshes.is_up_to_date()) {
		VoxelEngineUpdater::ensure_existence(get_scene_tree());
		_meshes.start_batch(*this, _data, _blocks);
		// If there was nothing to build, changes are already there
		schedule_waking();
	}
	// If a handler made edits, `changed` has to come first
	if (_meshed_pending && _meshes.is_up_to_date() && _changed_box.is_empty()) {
		_meshed_pending = false;
		emit_signal(sn.meshed);
		// Handlers can free the volume, so nothing can be done after this
	}
}

void VoxelVolume::on_mesh_batch_finished(const std::shared_ptr<VolumeMeshBatch> &batch) {
	if (_meshes.finish_batch(batch, *this)) {
		schedule_waking();
		// Signals can't be emitted here, because handlers could do things that are not possible while `VoxelEngine`
		// processes its tasks, such as freeing the last terrain. Also, if there is more to build, edits of the same
		// frame have to be in the same batch.
		schedule_process_frame();
	}
}

bool VoxelVolume::is_meshed() const {
	return !_meshed_pending;
}

const VolumeMeshes &VoxelVolume::get_meshes() const {
	return _meshes;
}

void VoxelVolume::_validate_property(PropertyInfo &p_property) const {
	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	if (p_property.name == sn.stream || p_property.name == sn.generator) {
		p_property.usage = PROPERTY_USAGE_NONE;
	}
}

AABB VoxelVolume::_b_get_used_box() const {
	return AABB(_used_box.position, _used_box.size);
}

void VoxelVolume::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_max_size", "size"), &VoxelVolume::set_max_size);
	ClassDB::bind_method(D_METHOD("get_max_size"), &VoxelVolume::get_max_size);
	ClassDB::bind_method(D_METHOD("set_chunk_size", "size"), &VoxelVolume::set_chunk_size);
	ClassDB::bind_method(D_METHOD("get_chunk_size"), &VoxelVolume::get_chunk_size);
	ClassDB::bind_method(
			D_METHOD("set_build_meshes_when_headless", "enabled"), &VoxelVolume::set_build_meshes_when_headless
	);
	ClassDB::bind_method(D_METHOD("get_build_meshes_when_headless"), &VoxelVolume::get_build_meshes_when_headless);
	ClassDB::bind_method(D_METHOD("set_body_enabled", "enabled"), &VoxelVolume::set_body_enabled);
	ClassDB::bind_method(D_METHOD("is_body_enabled"), &VoxelVolume::is_body_enabled);
	ClassDB::bind_method(D_METHOD("get_body_rid"), &VoxelVolume::get_body_rid);
	ClassDB::bind_method(D_METHOD("set_collision_layer", "layer"), &VoxelVolume::set_collision_layer);
	ClassDB::bind_method(D_METHOD("get_collision_layer"), &VoxelVolume::get_collision_layer);
	ClassDB::bind_method(D_METHOD("set_collision_mask", "mask"), &VoxelVolume::set_collision_mask);
	ClassDB::bind_method(D_METHOD("get_collision_mask"), &VoxelVolume::get_collision_mask);
	ClassDB::bind_method(D_METHOD("set_collision_voxel_mask", "mask"), &VoxelVolume::set_collision_voxel_mask);
	ClassDB::bind_method(D_METHOD("get_collision_voxel_mask"), &VoxelVolume::get_collision_voxel_mask);
	ClassDB::bind_method(D_METHOD("teleport", "global_transform"), &VoxelVolume::teleport);
	ClassDB::bind_method(D_METHOD("get_used_box"), &VoxelVolume::_b_get_used_box);
	ClassDB::bind_method(D_METHOD("get_voxel_count"), &VoxelVolume::get_voxel_count);
	ClassDB::bind_method(D_METHOD("is_empty"), &VoxelVolume::is_empty);
	ClassDB::bind_method(D_METHOD("clear"), &VoxelVolume::clear);
	ClassDB::bind_method(D_METHOD("is_meshed"), &VoxelVolume::is_meshed);
	ClassDB::bind_method(D_METHOD("remesh_all_blocks"), &VoxelVolume::remesh_all_blocks);
	ClassDB::bind_method(D_METHOD("set_material_override", "material"), &VoxelVolume::set_material_override);
	ClassDB::bind_method(D_METHOD("get_material_override"), &VoxelVolume::get_material_override);
	ClassDB::bind_method(D_METHOD("set_origin", "origin"), &VoxelVolume::set_origin);
	ClassDB::bind_method(D_METHOD("get_origin"), &VoxelVolume::get_origin);
	ClassDB::bind_method(D_METHOD("save_to_bytes"), &VoxelVolume::save_to_bytes);
	ClassDB::bind_method(D_METHOD("load_from_bytes", "bytes"), &VoxelVolume::load_from_bytes);

	// Internal
	ClassDB::bind_method(D_METHOD("_on_mesher_changed"), &VoxelVolume::on_mesher_changed);
	ClassDB::bind_method(D_METHOD("_on_library_baked"), &VoxelVolume::on_library_baked);
	ClassDB::bind_method(D_METHOD("_on_process_frame"), &VoxelVolume::on_process_frame);
	ClassDB::bind_method(D_METHOD("_on_interpolation_frame"), &VoxelVolume::on_interpolation_frame);
	ClassDB::bind_method(D_METHOD("_on_physics_frame"), &VoxelVolume::on_physics_frame);

	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_size", PROPERTY_HINT_RANGE, "1,1024,1"), "set_max_size", "get_max_size"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "chunk_size", PROPERTY_HINT_ENUM, "8:8,16:16"),
			"set_chunk_size",
			"get_chunk_size"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::BOOL, "build_meshes_when_headless"),
			"set_build_meshes_when_headless",
			"get_build_meshes_when_headless"
	);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3I, "origin"), "set_origin", "get_origin");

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

	ADD_GROUP("Collisions", "");

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "body_enabled"), "set_body_enabled", "is_body_enabled");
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
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "collision_voxel_mask"), "set_collision_voxel_mask", "get_collision_voxel_mask"
	);

	ADD_SIGNAL(MethodInfo("changed", PropertyInfo(Variant::AABB, "box")));
	ADD_SIGNAL(MethodInfo("emptied"));
	ADD_SIGNAL(MethodInfo("meshed"));

#ifdef VOXEL_TESTS
	ClassDB::bind_method(D_METHOD("_test_get_shown_transform"), &VoxelVolume::_b_test_get_shown_transform);
	ClassDB::bind_method(D_METHOD("_test_get_body_stats"), &VoxelVolume::_b_test_get_body_stats);
#endif
}

} // namespace zylann::voxel
