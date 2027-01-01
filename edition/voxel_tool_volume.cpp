#include "voxel_tool_volume.h"
#include "../storage/voxel_data.h"
#include "../storage/voxel_data_grid.h"
#include "../storage/voxel_light.h"
#include "../terrain/volume/voxel_volume.h"
#include "../util/containers/std_vector.h"
#include "../util/godot/core/packed_arrays.h"
#include "../util/math/conv.h"
#include "../util/profiling.h"
#include "raycast.h"

using namespace zylann::godot;

namespace zylann::voxel {

namespace {

static constexpr const char *TOO_LARGE_MESSAGE = "The edit would make the volume larger than its maximum size";

struct FullShape {
	inline bool is_inside(const Vector3f) const {
		return true;
	}
};

// Smallest box with all voxels inside of a sphere. The box of the shape has a margin.
Box3i get_sphere_voxels_box(const ops::SdfSphere &sphere) {
	const Vector3f r(sphere.radius, sphere.radius, sphere.radius);
	const Box3i box = Box3i::from_min_max_clamped(
			math::floor_to_int(sphere.center - r), math::ceil_to_int(sphere.center + r) + Vector3i(1, 1, 1)
	);
	if (sphere.radius <= 0.f || box.is_empty()) {
		return Box3i();
	}
	// The voxels that are the farthest on an axis are on the line nearest to the center
	const Vector3i center = math::round_to_int(to_vec3(sphere.center));
	Vector3i min_pos = box.position;
	Vector3i max_pos = box.position + box.size - Vector3i(1, 1, 1);
	for (unsigned int axis = 0; axis < 3; ++axis) {
		Vector3i pos = center;
		for (pos[axis] = min_pos[axis]; pos[axis] <= max_pos[axis] && !sphere.is_inside(to_vec3f(pos)); ++pos[axis]) {
		}
		min_pos[axis] = pos[axis];
		for (pos[axis] = max_pos[axis]; pos[axis] >= min_pos[axis] && !sphere.is_inside(to_vec3f(pos)); --pos[axis]) {
		}
		max_pos[axis] = pos[axis];
	}
	return Box3i::from_min_max(min_pos, max_pos + Vector3i(1, 1, 1));
}

} // namespace

VoxelToolVolume::VoxelToolVolume(VoxelVolume *volume) {
	_volume.set(volume);
}

uint64_t VoxelToolVolume::get_edit_value() const {
	return _mode == MODE_REMOVE ? _eraser_value : _value;
}

bool VoxelToolVolume::adds_matter(const VoxelVolume &volume, const uint64_t value) const {
	if (((1 << _channel) & VOLUME_MATTER_CHANNELS_MASK) == 0) {
		return false;
	}
	const unsigned int bits = VoxelBuffer::get_depth_bit_count(volume.get_storage().get_format().depths[_channel]);
	return bits >= 64 ? value != 0 : (value & ((uint64_t(1) << bits) - 1)) != 0;
}

bool VoxelToolVolume::begin_edit(const VoxelVolume &volume, Box3i &box, const uint64_t value) const {
	ERR_FAIL_COND_V_MSG(_channel == VoxelBuffer::CHANNEL_SDF, false, "VoxelVolume does not support smooth voxels");
	if (box.is_empty()) {
		return false;
	}
	if (adds_matter(volume, value)) {
		ERR_FAIL_COND_V_MSG(!volume.can_add_box(box), false, TOO_LARGE_MESSAGE);
		return true;
	}
	// There is only air outside. The box can be huge.
	box.clip(volume.get_used_box());
	return !box.is_empty();
}

bool VoxelToolVolume::begin_paste(
		const VoxelVolume &volume,
		const Vector3i pos,
		const VoxelBuffer &src,
		const uint8_t channels_mask,
		const VolumeContentsMask *mask,
		bool &out_creates_blocks
) const {
	if (Vector3iUtil::is_empty_size(src.get_size())) {
		return false;
	}
	ERR_FAIL_COND_V_MSG(!volume.get_storage().get_bounds().contains(pos), false, TOO_LARGE_MESSAGE);
	Box3i added_box = get_volume_contents(src, channels_mask, mask).box;
	out_creates_blocks = !added_box.is_empty();
	added_box.position += pos;
	ERR_FAIL_COND_V_MSG(out_creates_blocks && !volume.can_add_box(added_box), false, TOO_LARGE_MESSAGE);
	return true;
}

template <typename TShape>
void VoxelToolVolume::write_shape(VoxelVolume &volume, const TShape &shape, const Box3i box, const uint64_t value) {
	VoxelData &data = volume.get_storage();
	if (adds_matter(volume, value)) {
		// Creates missing blocks
		data.pre_generate_box(box);
	}
	VoxelDataGrid grid;
	data.get_blocks_grid(grid, box, 0);
	ops::BlockySetOperation<uint32_t, TShape> op;
	op.shape = shape;
	op.value = static_cast<uint32_t>(value);
	grid.write_box(box, _channel, op);
}

void VoxelToolVolume::set_voxel(Vector3i pos, uint64_t v) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	Box3i box(pos, Vector3i(1, 1, 1));
	if (begin_edit(*volume, box, v)) {
		volume->get_storage().try_set_voxel(v, pos, _channel);
		volume->post_edit(box);
	}
}

void VoxelToolVolume::do_point(Vector3i pos) {
	set_voxel(pos, get_edit_value());
}

void VoxelToolVolume::do_box(Vector3i begin, Vector3i end) {
	ZN_PROFILE_SCOPE();
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	Vector3iUtil::sort_min_max(begin, end);
	end = math::min(end, Vector3iUtil::create(Box3i::MAX_CLAMPED_COORDINATE)) + Vector3i(1, 1, 1);
	Box3i box = Box3i::from_min_max_clamped(begin, end);
	const uint64_t value = get_edit_value();
	if (begin_edit(*volume, box, value)) {
		write_shape(*volume, FullShape(), box, value);
		volume->post_edit(box);
	}
}

void VoxelToolVolume::do_sphere(Vector3 center, float radius) {
	ZN_PROFILE_SCOPE();
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	ops::SdfSphere sphere;
	sphere.center = to_vec3f(center);
	sphere.radius = radius;
	sphere.sdf_scale = 1.f;
	Box3i box = get_sphere_voxels_box(sphere);
	const uint64_t value = get_edit_value();
	if (begin_edit(*volume, box, value)) {
		write_shape(*volume, sphere, box, value);
		volume->post_edit(box);
	}
}

void VoxelToolVolume::do_path(Span<const Vector3> positions, Span<const float> radii) {
	ZN_PROFILE_SCOPE();
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	ERR_FAIL_COND(positions.size() < 2);
	ERR_FAIL_COND(positions.size() != radii.size());

	StdVector<ops::SdfRoundCone> shapes;
	Box3i path_box;
	for (unsigned int i = 1; i < positions.size(); ++i) {
		ops::SdfRoundCone shape;
		shape.cone.a = to_vec3f(positions[i - 1]);
		shape.cone.b = to_vec3f(positions[i]);
		shape.cone.r1 = radii[i - 1];
		shape.cone.r2 = radii[i];
		shape.cone.update();
		shape.sdf_scale = 1.f;
		shapes.push_back(shape);
		path_box = merge_volume_boxes(path_box, shape.get_box());
	}
	const uint64_t value = get_edit_value();
	if (!begin_edit(*volume, path_box, value)) {
		return;
	}
	for (const ops::SdfRoundCone &shape : shapes) {
		Box3i box = shape.get_box();
		box.clip(path_box);
		if (!box.is_empty()) {
			write_shape(*volume, shape, box, value);
		}
	}
	volume->post_edit(path_box);
}

void VoxelToolVolume::copy(
		const Vector3i pos,
		VoxelBuffer &dst,
		const uint8_t p_channels_mask,
		const bool with_metadata
) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	const uint8_t channels_mask = (p_channels_mask == 0) ? (1 << _channel) : p_channels_mask;
	volume->get_storage().copy(pos, dst, channels_mask, with_metadata);
}

void VoxelToolVolume::paste(Vector3i pos, const VoxelBuffer &src, uint8_t channels_mask) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	bool creates_blocks;
	if (begin_paste(*volume, pos, src, channels_mask, nullptr, creates_blocks)) {
		volume->get_storage().paste(pos, src, channels_mask, creates_blocks, true);
		volume->post_edit(Box3i(pos, src.get_size()));
	}
}

void VoxelToolVolume::paste_masked(
		Vector3i pos,
		Ref<godot::VoxelBuffer> p_voxels,
		uint8_t channels_mask,
		uint8_t mask_channel,
		uint64_t mask_value
) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	ERR_FAIL_COND(p_voxels.is_null());
	ERR_FAIL_INDEX(mask_channel, VoxelBuffer::MAX_CHANNELS);
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	const VoxelBuffer &src = p_voxels->get_buffer();
	const VolumeContentsMask mask{ mask_channel, mask_value };
	bool creates_blocks;
	if (begin_paste(*volume, pos, src, channels_mask, &mask, creates_blocks)) {
		volume->get_storage().paste_masked(pos, src, channels_mask, mask_channel, mask_value, creates_blocks);
		volume->post_edit(Box3i(pos, src.get_size()));
	}
}

void VoxelToolVolume::paste_masked_writable_list(
		Vector3i pos,
		Ref<godot::VoxelBuffer> p_voxels,
		uint8_t channels_mask,
		uint8_t src_mask_channel,
		uint64_t src_mask_value,
		uint8_t dst_mask_channel,
		PackedInt32Array dst_writable_list
) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	ERR_FAIL_COND(p_voxels.is_null());
	ERR_FAIL_INDEX(src_mask_channel, VoxelBuffer::MAX_CHANNELS);
	ERR_FAIL_INDEX(dst_mask_channel, VoxelBuffer::MAX_CHANNELS);
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	const VoxelBuffer &src = p_voxels->get_buffer();
	// Doesn't look at the destination, so it is refused if it would be too large without the list
	const VolumeContentsMask mask{ src_mask_channel, src_mask_value };
	bool creates_blocks;
	if (begin_paste(*volume, pos, src, channels_mask, &mask, creates_blocks)) {
		volume->get_storage().paste_masked_writable_list(
				pos,
				src,
				channels_mask,
				src_mask_channel,
				src_mask_value,
				dst_mask_channel,
				to_span(dst_writable_list),
				creates_blocks
		);
		volume->post_edit(Box3i(pos, src.get_size()));
	}
}

Ref<VoxelRaycastResult> VoxelToolVolume::raycast(
		Vector3 pos,
		Vector3 dir,
		float max_distance,
		uint32_t collision_mask
) {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, Ref<VoxelRaycastResult>());
	return raycast_generic_world(
			volume->get_storage(),
			volume->get_mesher(),
			// Nodes only have a global transform inside the tree
			volume->is_inside_tree() ? volume->get_global_transform() : volume->get_transform(),
			pos,
			dir,
			max_distance,
			collision_mask,
			0,
			_raycast_normal_enabled
	);
}

bool VoxelToolVolume::is_area_editable(const Box3i &box) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, false);
	return volume->can_add_box(box);
}

void VoxelToolVolume::set_voxel_metadata(const Vector3i pos, const Variant &meta) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	const Box3i box(pos, Vector3i(1, 1, 1));
	if (meta.get_type() != Variant::NIL) {
		ERR_FAIL_COND_MSG(!volume->can_add_box(box), TOO_LARGE_MESSAGE);
	} else if (!volume->get_used_box().contains(pos)) {
		return;
	}
	volume->get_storage().set_voxel_metadata(pos, meta);
	volume->post_edit(box);
}

Variant VoxelToolVolume::get_voxel_metadata(const Vector3i pos) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, Variant());
	return volume->get_storage().get_voxel_metadata(pos);
}

Vector2i VoxelToolVolume::get_voxel_light(const Vector3i pos) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, Vector2i());
	const light::Levels levels = light::get_levels(volume->get_storage(), pos);
	return Vector2i(levels.sky, levels.get_block());
}

Color VoxelToolVolume::get_voxel_light_color(const Vector3i pos) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, Color(0, 0, 0));
	return get_block_light_color(light::get_levels(volume->get_storage(), pos));
}

VoxelFormat VoxelToolVolume::get_format() const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, VoxelFormat());
	return volume->get_storage().get_format();
}

uint64_t VoxelToolVolume::_get_voxel(Vector3i pos) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, 0);
	VoxelSingleValue defval;
	defval.i = 0;
	return volume->get_storage().get_voxel(pos, _channel, defval).i;
}

float VoxelToolVolume::_get_voxel_f(Vector3i pos) const {
	const VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND_V(volume == nullptr, 0.f);
	return volume->get_storage().get_voxel_f(pos, _channel);
}

// The functions below are only used by functions of the base class for smooth voxels

void VoxelToolVolume::_set_voxel(Vector3i pos, uint64_t v) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	volume->get_storage().try_set_voxel(v, pos, _channel);
}

void VoxelToolVolume::_set_voxel_f(Vector3i pos, float v) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	volume->get_storage().try_set_voxel_f(v, pos, _channel);
}

void VoxelToolVolume::_post_edit(const Box3i &box) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	volume->post_edit(box);
}

} // namespace zylann::voxel
