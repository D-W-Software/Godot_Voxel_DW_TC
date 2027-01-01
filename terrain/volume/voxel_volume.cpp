#include "voxel_volume.h"
#include "../../constants/voxel_constants.h"
#include "../../constants/voxel_string_names.h"
#include "../../edition/voxel_tool_volume.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_data_block.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/core/callable_mp.h"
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

} // namespace

VoxelVolume::VoxelVolume() {
	_data = make_shared_instance<VoxelData>();
	_data->set_bounds(Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(constants::MAX_VOLUME_EXTENT)));
	// Blocks that are not in the storage are known to be air
	_data->set_streaming_enabled(false);
	_data->set_full_load_completed(true);
}

void VoxelVolume::set_mesher(Ref<VoxelMesher> mesher) {
	_mesher = mesher;
}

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
	_chunk_size = size;
}

int VoxelVolume::get_chunk_size() const {
	return _chunk_size;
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
	if (_signals_scheduled) {
		return;
	}
	// Deferred calls can run several times in a frame, and nodes only process inside the tree
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	tree->connect(
			VoxelStringNames::get_singleton().process_frame,
			callable_mp(this, &VoxelVolume::on_process_frame),
			Object::CONNECT_ONE_SHOT
	);
	_signals_scheduled = true;
}

void VoxelVolume::on_process_frame() {
	const AABB changed_box(_changed_box.position, _changed_box.size);
	const bool emptied = _emptied;
	// Handlers can make edits, and free the volume
	ObjectWeakRef<VoxelVolume> self;
	self.set(this);
	_signals_scheduled = false;
	_changed_box = Box3i();
	_emptied = false;

	const VoxelStringNames &sn = VoxelStringNames::get_singleton();
	emit_signal(sn.changed, changed_box);
	// It can have been filled again since
	if (emptied && self.get() != nullptr && is_empty()) {
		emit_signal(sn.emptied);
	}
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
	ClassDB::bind_method(D_METHOD("get_used_box"), &VoxelVolume::_b_get_used_box);
	ClassDB::bind_method(D_METHOD("get_voxel_count"), &VoxelVolume::get_voxel_count);
	ClassDB::bind_method(D_METHOD("is_empty"), &VoxelVolume::is_empty);
	ClassDB::bind_method(D_METHOD("clear"), &VoxelVolume::clear);
	ClassDB::bind_method(D_METHOD("set_origin", "origin"), &VoxelVolume::set_origin);
	ClassDB::bind_method(D_METHOD("get_origin"), &VoxelVolume::get_origin);
	ClassDB::bind_method(D_METHOD("save_to_bytes"), &VoxelVolume::save_to_bytes);
	ClassDB::bind_method(D_METHOD("load_from_bytes", "bytes"), &VoxelVolume::load_from_bytes);

	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_size", PROPERTY_HINT_RANGE, "1,1024,1"), "set_max_size", "get_max_size"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "chunk_size", PROPERTY_HINT_ENUM, "8:8,16:16"),
			"set_chunk_size",
			"get_chunk_size"
	);
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3I, "origin"), "set_origin", "get_origin");

	ADD_SIGNAL(MethodInfo("changed", PropertyInfo(Variant::AABB, "box")));
	ADD_SIGNAL(MethodInfo("emptied"));
}

} // namespace zylann::voxel
