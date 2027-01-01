#include "voxel_tool_volume.h"
#include "../meshers/blocky/voxel_blocky_library_base.h"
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
static constexpr const char *SMOOTH_MESSAGE = "VoxelVolume does not support smooth voxels";

struct FullShape {
	inline bool is_inside(const Vector3f) const {
		return true;
	}
};

// Box with all voxels between two corners, and maybe one more. It is never empty: far away it is clamped, but remains
// outside of the bounds of volumes, so edits there are still refused.
Box3i get_clamped_box(const Vector3f min_pos, const Vector3f max_pos) {
	const Vector3i limit = Vector3iUtil::create(Box3i::MAX_CLAMPED_COORDINATE - 1);
	return Box3i::from_min_max(
			math::clamp(math::floor_to_int(min_pos), -limit, limit),
			math::clamp(math::ceil_to_int(max_pos), -limit, limit) + Vector3i(1, 1, 1)
	);
}

// Smallest box with all voxels inside of a sphere. The box of the shape has a margin.
Box3i get_sphere_voxels_box(const ops::SdfSphere &sphere) {
	if (sphere.radius <= 0.f) {
		return Box3i();
	}
	const Vector3f r(sphere.radius, sphere.radius, sphere.radius);
	const Box3i box = get_clamped_box(sphere.center - r, sphere.center + r);
	if (box.size.x > 2 * VoxelVolume::MAX_MAX_SIZE) {
		// Nothing of this size can be added, and for erasing it doesn't have to be exact
		return box;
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

bool VoxelToolVolume::check_shape_settings() const {
	ERR_FAIL_COND_V_MSG(_mode == MODE_TEXTURE_PAINT, false, SMOOTH_MESSAGE);
	return true;
}

bool VoxelToolVolume::adds_matter(const VoxelVolume &volume, const uint64_t value) const {
	if (((1 << _channel) & VOLUME_MATTER_CHANNELS_MASK) == 0) {
		return false;
	}
	const unsigned int bits = VoxelBuffer::get_depth_bit_count(volume.get_storage().get_format().depths[_channel]);
	return bits >= 64 ? value != 0 : (value & ((uint64_t(1) << bits) - 1)) != 0;
}

bool VoxelToolVolume::begin_edit(const VoxelVolume &volume, Box3i &box, const uint64_t value) const {
	ERR_FAIL_COND_V_MSG(_channel == VoxelBuffer::CHANNEL_SDF, false, SMOOTH_MESSAGE);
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
		uint8_t &channels_mask,
		const VolumeContentsMask *mask,
		bool &out_creates_blocks
) const {
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	// Buffers are often pasted with all of their channels, so the others must still work
	channels_mask &= ~(1 << VoxelBuffer::CHANNEL_SDF);
	ERR_FAIL_COND_V_MSG(channels_mask == 0, false, SMOOTH_MESSAGE);
	if (Vector3iUtil::is_empty_size(src.get_size())) {
		return false;
	}
	// Also when it only has air there, because blocks outside of the bounds would never be removed
	const Box3i bounds = volume.get_storage().get_bounds();
	ERR_FAIL_COND_V_MSG(
			!bounds.contains(pos) || !bounds.contains(Box3i(pos, src.get_size())), false, TOO_LARGE_MESSAGE
	);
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
	if (check_shape_settings()) {
		set_voxel(pos, get_blocky_edit_value());
	}
}

void VoxelToolVolume::do_box(Vector3i begin, Vector3i end) {
	ZN_PROFILE_SCOPE();
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	if (!check_shape_settings()) {
		return;
	}
	Vector3iUtil::sort_min_max(begin, end);
	// Never empty, and still outside of the bounds of the volume if it was
	const Vector3i limit = Vector3iUtil::create(Box3i::MAX_CLAMPED_COORDINATE - 1);
	Box3i box =
			Box3i::from_min_max(math::clamp(begin, -limit, limit), math::clamp(end, -limit, limit) + Vector3i(1, 1, 1));
	const uint64_t value = get_blocky_edit_value();
	if (begin_edit(*volume, box, value)) {
		write_shape(*volume, FullShape(), box, value);
		volume->post_edit(box);
	}
}

void VoxelToolVolume::do_sphere(Vector3 center, float radius) {
	ZN_PROFILE_SCOPE();
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
	ERR_FAIL_COND(!center.is_finite() || !Math::is_finite(radius));
	if (!check_shape_settings()) {
		return;
	}
	ops::SdfSphere sphere;
	sphere.center = to_vec3f(center);
	sphere.radius = radius;
	sphere.sdf_scale = 1.f;
	Box3i box = get_sphere_voxels_box(sphere);
	const uint64_t value = get_blocky_edit_value();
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
	for (unsigned int i = 0; i < positions.size(); ++i) {
		ERR_FAIL_COND(!positions[i].is_finite() || !Math::is_finite(radii[i]));
	}
	if (!check_shape_settings()) {
		return;
	}

	StdVector<ops::SdfRoundCone> shapes;
	StdVector<Box3i> boxes;
	Box3i path_box;
	for (unsigned int i = 1; i < positions.size(); ++i) {
		ops::SdfRoundCone shape;
		shape.cone.a = to_vec3f(positions[i - 1]);
		shape.cone.b = to_vec3f(positions[i]);
		shape.cone.r1 = radii[i - 1];
		shape.cone.r2 = radii[i];
		shape.cone.update();
		shape.sdf_scale = 1.f;
		Box3i box = shape.get_box();
		if (box.is_empty()) {
			if (shape.cone.r1 <= 0.f && shape.cone.r2 <= 0.f) {
				continue;
			}
			// Too far away
			box = get_clamped_box(math::min(shape.cone.a, shape.cone.b), math::max(shape.cone.a, shape.cone.b));
		}
		shapes.push_back(shape);
		boxes.push_back(box);
		path_box = merge_volume_boxes(path_box, box);
	}
	const uint64_t value = get_blocky_edit_value();
	if (!begin_edit(*volume, path_box, value)) {
		return;
	}
	for (unsigned int i = 0; i < shapes.size(); ++i) {
		Box3i box = boxes[i];
		box.clip(path_box);
		if (!box.is_empty()) {
			write_shape(*volume, shapes[i], box, value);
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
	ERR_FAIL_COND_MSG(channels_mask == (1 << VoxelBuffer::CHANNEL_SDF), SMOOTH_MESSAGE);
	// There is only air outside of the bounds, so clamping changes nothing, but it avoids overflows
	const Vector3i limit = Vector3iUtil::create(Box3i::MAX_CLAMPED_COORDINATE);
	volume->get_storage().copy(math::clamp(pos, -limit, limit), dst, channels_mask, with_metadata);
}

void VoxelToolVolume::paste(Vector3i pos, const VoxelBuffer &src, uint8_t channels_mask) {
	VoxelVolume *volume = _volume.get();
	ERR_FAIL_COND(volume == nullptr);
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
	VoxelBoxShapes shapes;
	bool can_hit;
	ERR_FAIL_COND_V_MSG(
			!shapes.set(volume->get_mesher(), can_hit),
			Ref<VoxelRaycastResult>(),
			"Raycasts need the mesher of the volume to be VoxelMesherBlocky or VoxelMesherCubes"
	);
	ERR_FAIL_COND_V(!pos.is_finite() || !dir.is_finite() || Math::is_nan(max_distance), Ref<VoxelRaycastResult>());
	VoxelBoxRay ray;
	VoxelBoxLocalRay local_ray;
	VoxelBoxRayHit hit;
	// Nodes only have a global transform inside the tree
	const Transform3D to_world = volume->is_inside_tree() ? volume->get_global_transform() : volume->get_transform();
	if (!can_hit || !ray.set(pos, dir, max_distance) || !local_ray.set(ray, to_world) ||
		!raycast_boxes_volume(
				volume->get_storage(),
				volume->get_used_box(),
				shapes,
				local_ray,
				ray.max_distance,
				collision_mask,
				hit
		)) {
		return Ref<VoxelRaycastResult>();
	}
	Ref<VoxelRaycastResult> result = make_raycast_result(hit);
	if (!_raycast_normal_enabled) {
		result->normal = Vector3();
	}
	return result;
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
	ERR_FAIL_COND_V_MSG(_channel == VoxelBuffer::CHANNEL_SDF, 0, SMOOTH_MESSAGE);
	VoxelSingleValue defval;
	defval.i = 0;
	return volume->get_storage().get_voxel(pos, _channel, defval).i;
}

// Functions for smooth voxels

float VoxelToolVolume::_get_voxel_f(Vector3i pos) const {
	ERR_FAIL_V_MSG(constants::SDF_FAR_OUTSIDE, SMOOTH_MESSAGE);
}

float VoxelToolVolume::get_voxel_f_interpolated(const Vector3 pos) const {
	ERR_FAIL_V_MSG(constants::SDF_FAR_OUTSIDE, SMOOTH_MESSAGE);
}

void VoxelToolVolume::set_voxel_f(Vector3i pos, float v) {
	ERR_FAIL_MSG(SMOOTH_MESSAGE);
}

#ifdef VOXEL_ENABLE_MESH_SDF
void VoxelToolVolume::do_mesh(const VoxelMeshSDF &mesh_sdf, const Transform3D &transform, const float isolevel) {
	ERR_FAIL_MSG(SMOOTH_MESSAGE);
}
#endif

void VoxelToolVolume::sdf_stamp_erase(const VoxelBuffer &stamp, Vector3i pos) {
	ERR_FAIL_MSG(SMOOTH_MESSAGE);
}

void VoxelToolVolume::smooth_sphere(Vector3 sphere_center, float sphere_radius, int blur_radius) {
	ERR_FAIL_MSG(SMOOTH_MESSAGE);
}

void VoxelToolVolume::grow_sphere(Vector3 sphere_center, float sphere_radius, float strength) {
	ERR_FAIL_MSG(SMOOTH_MESSAGE);
}

} // namespace zylann::voxel
