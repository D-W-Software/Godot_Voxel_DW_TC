#include "voxel_tool_terrain.h"
#include "../meshers/blocky/voxel_mesher_blocky.h"
#include "../meshers/cubes/voxel_mesher_cubes.h"
#include "../storage/connected_voxels.h"
#include "../storage/metadata/voxel_metadata_variant.h"
#include "../storage/voxel_area_reader.h"
#include "../storage/voxel_buffer_gd.h"
#include "../storage/voxel_data.h"
#include "../storage/voxel_light.h"
#include "../storage/voxel_transfer.h"
#include "../terrain/fixed_lod/voxel_terrain.h"
#include "../util/godot/classes/ref_counted.h"
#include "../util/godot/core/array.h"
#include "../util/godot/core/packed_arrays.h"
#include "../util/math/box3i_areas.h"
#include "../util/math/conv.h"
#include "../util/math/funcs.h"
#include "raycast.h"
#include <limits>
#include <utility>

using namespace zylann::godot;

namespace zylann::voxel {

VoxelToolTerrain::VoxelToolTerrain() {
	_random.randomize();
}

VoxelToolTerrain::VoxelToolTerrain(VoxelTerrain *terrain) {
	ERR_FAIL_COND(terrain == nullptr);
	_terrain = terrain;
	// Don't destroy the terrain while a voxel tool still references it
}

bool VoxelToolTerrain::is_area_editable(const Box3i &box) const {
	ERR_FAIL_COND_V(_terrain == nullptr, false);
	// TODO Take volume bounds into account
	return _terrain->get_storage().is_area_loaded(box);
}

Ref<VoxelRaycastResult> VoxelToolTerrain::raycast(
		Vector3 p_pos,
		Vector3 p_dir,
		float p_max_distance,
		uint32_t p_collision_mask
) {
	return raycast_generic_world(
			_terrain->get_storage(),
			_terrain->get_mesher(),
			_terrain->get_global_transform(),
			p_pos,
			p_dir,
			p_max_distance,
			p_collision_mask,
			0,
			_raycast_normal_enabled
	);
}

void VoxelToolTerrain::copy(
		const Vector3i pos,
		VoxelBuffer &dst,
		const uint8_t p_channels_mask,
		const bool with_metadata
) const {
	ERR_FAIL_COND(_terrain == nullptr);
	const uint8_t channels_mask = (p_channels_mask == 0) ? (1 << _channel) : p_channels_mask;
	_terrain->get_storage().copy(pos, dst, channels_mask, with_metadata);
}

void VoxelToolTerrain::paste(Vector3i pos, const VoxelBuffer &src, uint8_t channels_mask) {
	ERR_FAIL_COND(_terrain == nullptr);
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	channels_mask = _terrain->exclude_computed_light(channels_mask);
	_terrain->get_storage().paste(pos, src, channels_mask, false, true);
	_post_edit(Box3i(pos, src.get_size()));
}

void VoxelToolTerrain::paste_masked(
		Vector3i pos,
		Ref<godot::VoxelBuffer> p_voxels,
		uint8_t channels_mask,
		uint8_t mask_channel,
		uint64_t mask_value
) {
	ERR_FAIL_COND(_terrain == nullptr);
	ERR_FAIL_COND(p_voxels.is_null());
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	channels_mask = _terrain->exclude_computed_light(channels_mask);
	_terrain->get_storage().paste_masked(pos, p_voxels->get_buffer(), channels_mask, mask_channel, mask_value, false);
	_post_edit(Box3i(pos, p_voxels->get_buffer().get_size()));
}

void VoxelToolTerrain::paste_masked_writable_list(
		Vector3i pos,
		Ref<godot::VoxelBuffer> p_voxels,
		uint8_t channels_mask,
		uint8_t src_mask_channel,
		uint64_t src_mask_value,
		uint8_t dst_mask_channel,
		PackedInt32Array dst_writable_list
) {
	ERR_FAIL_COND(_terrain == nullptr);
	ERR_FAIL_COND(p_voxels.is_null());
	if (channels_mask == 0) {
		channels_mask = (1 << _channel);
	}
	channels_mask = _terrain->exclude_computed_light(channels_mask);
	_terrain->get_storage().paste_masked_writable_list(
			pos,
			p_voxels->get_buffer(),
			channels_mask,
			src_mask_channel,
			src_mask_value,
			dst_mask_channel,
			to_span(dst_writable_list),
			false
	);
	_post_edit(Box3i(pos, p_voxels->get_buffer().get_size()));
}

void VoxelToolTerrain::do_box(Vector3i begin, Vector3i end) {
	ZN_PROFILE_SCOPE();
	ERR_FAIL_COND(_terrain == nullptr);

	if (get_channel() != VoxelBuffer::CHANNEL_SDF) {
		// Fallback on generic do_box, which pretty much does a naive fill in the exact boundaries, though it's still
		// slower than necessary because it uses random access.
		// TODO Make it so generic ops can do that too without an extra margin and without superfluous calculations
		Vector3iUtil::sort_min_max(begin, end);
		const Box3i bounds = _terrain->get_bounds();
		begin = math::max(begin, bounds.position);
		end = math::min(end, bounds.position + bounds.size - Vector3i(1, 1, 1));
		if (begin.x <= end.x && begin.y <= end.y && begin.z <= end.z) {
			VoxelTool::do_box(begin, end);
		}
		return;
	}

	ops::DoShapeChunked<ops::SdfAxisAlignedBox, ops::VoxelDataGridAccess> op;
	op.shape.set_corners(begin, end);
	op.shape.sdf_scale = get_sdf_scale();
	op.box = op.shape.get_box().clipped(_terrain->get_bounds());
	op.mode = ops::Mode(get_mode());
	op.texture_params = _texture_params;
	op.blocky_value = get_blocky_edit_value();
	op.channel = get_channel();
	op.strength = get_sdf_strength();

	if (!is_area_editable(op.box)) {
		ZN_PRINT_WARNING("Area not editable");
		return;
	}

	VoxelData &data = _terrain->get_storage();

	VoxelDataGrid grid;
	data.get_blocks_grid(grid, op.box, 0);
	op.block_access.grid = &grid;

	{
		VoxelDataGrid::LockWrite wlock(grid);
		op();
	}

	_post_edit(op.box);
}

void VoxelToolTerrain::do_sphere(Vector3 center, float radius) {
	ZN_PROFILE_SCOPE();
	ERR_FAIL_COND(_terrain == nullptr);

	ops::DoSphere op;
	op.shape.center = to_vec3f(center);
	op.shape.radius = radius;
	op.shape.sdf_scale = get_sdf_scale();
	op.box = op.shape.get_box().clipped(_terrain->get_bounds());
	op.mode = ops::Mode(get_mode());
	op.texture_params = _texture_params;
	op.blocky_value = get_blocky_edit_value();
	op.channel = get_channel();
	op.strength = get_sdf_strength();

	if (!is_area_editable(op.box)) {
		ZN_PRINT_WARNING("Area not editable");
		return;
	}

	VoxelData &data = _terrain->get_storage();

	data.get_blocks_grid(op.blocks, op.box, 0);
	op();

	_post_edit(op.box);
}

void VoxelToolTerrain::do_hemisphere(Vector3 center, float radius, Vector3 flat_direction, float smoothness) {
	ZN_PROFILE_SCOPE();
	ERR_FAIL_COND(_terrain == nullptr);

	ops::DoShapeChunked<ops::SdfHemisphere, ops::VoxelDataGridAccess> op;
	op.shape.center = to_vec3f(center);
	op.shape.radius = radius;
	op.shape.flat_direction = to_vec3f(flat_direction);
	op.shape.plane_d = flat_direction.dot(center);
	op.shape.smoothness = smoothness;
	op.shape.sdf_scale = get_sdf_scale();
	op.box = op.shape.get_box().clipped(_terrain->get_bounds());
	op.mode = ops::Mode(get_mode());
	op.texture_params = _texture_params;
	op.blocky_value = get_blocky_edit_value();
	op.channel = get_channel();
	op.strength = get_sdf_strength();

	if (!is_area_editable(op.box)) {
		ZN_PRINT_WARNING("Area not editable");
		return;
	}

	VoxelData &data = _terrain->get_storage();

	VoxelDataGrid grid;
	data.get_blocks_grid(grid, op.box, 0);
	op.block_access.grid = &grid;

	{
		VoxelDataGrid::LockWrite wlock(grid);
		op();
	}

	_post_edit(op.box);
}

uint64_t VoxelToolTerrain::_get_voxel(Vector3i pos) const {
	ERR_FAIL_COND_V(_terrain == nullptr, 0);
	VoxelSingleValue defval;
	defval.i = 0;
	return _terrain->get_storage().get_voxel(pos, _channel, defval).i;
}

float VoxelToolTerrain::_get_voxel_f(Vector3i pos) const {
	ERR_FAIL_COND_V(_terrain == nullptr, 0);
	return _terrain->get_storage().get_voxel_f(pos, _channel);
}

void VoxelToolTerrain::_set_voxel(Vector3i pos, uint64_t v) {
	ERR_FAIL_COND(_terrain == nullptr);
	_terrain->get_storage().try_set_voxel(v, pos, _channel);
}

void VoxelToolTerrain::_set_voxel_f(Vector3i pos, float v) {
	ERR_FAIL_COND(_terrain == nullptr);
	_terrain->get_storage().try_set_voxel_f(v, pos, _channel);
}

void VoxelToolTerrain::_post_edit(const Box3i &box) {
	ERR_FAIL_COND(_terrain == nullptr);
	_terrain->post_edit_area(box, true);
}

void VoxelToolTerrain::set_voxel_metadata(const Vector3i pos, const Variant &meta) {
	ERR_FAIL_COND(_terrain == nullptr);
	VoxelData &data = _terrain->get_storage();
	data.set_voxel_metadata(pos, meta);
	_terrain->post_edit_area(Box3i(pos, Vector3i(1, 1, 1)), false);
}

Variant VoxelToolTerrain::get_voxel_metadata(const Vector3i pos) const {
	ERR_FAIL_COND_V(_terrain == nullptr, Variant());
	VoxelData &data = _terrain->get_storage();
	return data.get_voxel_metadata(pos);
}

// Fork patch
Vector2i VoxelToolTerrain::get_voxel_light(const Vector3i pos) const {
	ERR_FAIL_COND_V(_terrain == nullptr, Vector2i());
	const light::Levels levels = light::get_levels(_terrain->get_storage(), pos);
	return Vector2i(levels.sky, levels.get_block());
}

// Fork patch
Color VoxelToolTerrain::get_voxel_light_color(const Vector3i pos) const {
	ERR_FAIL_COND_V(_terrain == nullptr, Color(0, 0, 0));
	return get_block_light_color(light::get_levels(_terrain->get_storage(), pos));
}

namespace {
Ref<VoxelBlockyLibraryBase> get_voxel_library(const VoxelTerrain &terrain) {
	Ref<VoxelMesherBlocky> blocky_mesher = terrain.get_mesher();
	if (blocky_mesher.is_valid()) {
		return blocky_mesher->get_library();
	}
	return Ref<VoxelBlockyLibraryBase>();
}
} // namespace

// TODO This function snaps the given AABB to blocks, this is not intuitive. Should figure out a way to respect the
// area. Executes a function on random voxels in the provided area, using the type channel. This allows to implement
// slow "natural" cellular automata behavior, as can be seen in Minecraft.
void VoxelToolTerrain::run_blocky_random_tick(
		const AABB voxel_area,
		const int voxel_count,
		const Callable &callback,
		const int batch_count,
		const uint32_t tags_mask
) {
	ZN_PROFILE_SCOPE();

	ERR_FAIL_COND(_terrain == nullptr);
	ERR_FAIL_COND_MSG(
			get_voxel_library(*_terrain).is_null(),
			String("This function requires a volume using {0} with a valid library")
					.format(varray(VoxelMesherBlocky::get_class_static()))
	);
	ERR_FAIL_COND(callback.is_null());
	ERR_FAIL_COND(batch_count <= 0);
	ERR_FAIL_COND(voxel_count < 0);
	ERR_FAIL_COND(!math::is_valid_size(voxel_area.size));

	if (voxel_count == 0) {
		return;
	}

	const VoxelBlockyLibraryBase &lib = **get_voxel_library(*_terrain);
	VoxelData &data = _terrain->get_storage();

	zylann::voxel::run_blocky_random_tick(
			data, voxel_area, lib, _random, voxel_count, batch_count, tags_mask, callback
	);
}

void VoxelToolTerrain::for_each_voxel_metadata_in_area(AABB voxel_area, const Callable &callback) {
	ERR_FAIL_COND(_terrain == nullptr);
	ERR_FAIL_COND(callback.is_null());
	ERR_FAIL_COND(!math::is_valid_size(voxel_area.size));

	const Box3i voxel_box = aabb_to_box3i_clamped(voxel_area).clipped(_terrain->get_bounds());
	if (voxel_box.is_empty()) {
		return;
	}
	ERR_FAIL_COND(!is_area_editable(voxel_box));

	VoxelData &data = _terrain->get_storage();

	StdVector<Vector3i> block_positions;
	data.get_block_positions_in_voxel_area(voxel_box, 0, block_positions);

	for (const Vector3i &block_pos : block_positions) {
		std::shared_ptr<VoxelBuffer> voxels_ptr = data.try_get_block_voxels(block_pos);

		if (voxels_ptr == nullptr) {
			continue;
		}

		const Vector3i block_origin = block_pos * data.get_block_size();
		const Box3i rel_voxel_box(voxel_box.position - block_origin, voxel_box.size);
		// TODO Worth it locking blocks for metadata?
		// For read or write? We'd have to specify as argument and trust the user... since metadata can contain
		// reference types.

		voxels_ptr->for_each_voxel_metadata_in_area(
				rel_voxel_box, [&callback, block_origin](Vector3i rel_pos, const VoxelMetadata &meta) {
					const Variant v = godot::get_as_variant(meta);
					const Vector3i key = rel_pos + block_origin;
#ifdef ZN_GODOT
					const Variant key_v = key;
					const Variant *args[2] = { &key_v, &v };
					Callable::CallError err;
					Variant retval; // We don't care about the return value, Callable API requires it
					callback.callp(args, 2, retval, err);

					ERR_FAIL_COND_MSG(
							err.error != Callable::CallError::CALL_OK,
							String("Callable failed at {0}").format(varray(key))
					);
#elif defined(ZN_GODOT_EXTENSION)
					// TODO GDX: No way to detect or report errors when calling a Callable. Do I need to?
					callback.call(key, v);
#endif
				}
		);
	}
}

void VoxelToolTerrain::do_path(Span<const Vector3> positions, Span<const float> radii) {
	ZN_ASSERT_RETURN(_terrain != nullptr);
	do_path_chunked(_terrain->get_storage(), positions, radii, false);
}

#ifdef VOXEL_ENABLE_MESH_SDF
void VoxelToolTerrain::do_mesh(const VoxelMeshSDF &mesh_sdf, const Transform3D &transform, const float isolevel) {
	ZN_ASSERT_RETURN(_terrain != nullptr);
	do_mesh_chunked(mesh_sdf, _terrain->get_storage(), transform, isolevel, false);
}
#endif

PackedInt32Array VoxelToolTerrain::get_top_voxels(
		const Vector3i position,
		const Vector3i size,
		const PackedInt32Array ids
) const {
	static constexpr int64_t MAX_COLUMNS = 1024 * 1024;
	static constexpr int64_t MAX_COORDINATE = std::numeric_limits<int32_t>::max();

	ERR_FAIL_COND_V(_terrain == nullptr, PackedInt32Array());
	ERR_FAIL_COND_V_MSG(
			size.x <= 0 || size.y <= 0 || size.z <= 0, PackedInt32Array(), "The size of the area must be positive"
	);
	const int64_t column_count = static_cast<int64_t>(size.x) * size.z;
	ERR_FAIL_COND_V_MSG(column_count > MAX_COLUMNS, PackedInt32Array(), "The area has more than 1,048,576 columns");
	ERR_FAIL_COND_V_MSG(
			static_cast<int64_t>(position.x) + size.x > MAX_COORDINATE ||
					static_cast<int64_t>(position.y) + size.y > MAX_COORDINATE ||
					static_cast<int64_t>(position.z) + size.z > MAX_COORDINATE ||
					// The lowest heights stand for columns without a result
					position.y <= TOP_VOXEL_NOT_FOUND,
			PackedInt32Array(),
			"The area is outside of the range of coordinates"
	);
	ERR_FAIL_COND_V_MSG(
			ids.size() > static_cast<int64_t>(VoxelIdSet::ID_COUNT), PackedInt32Array(), "There are more than 65536 IDs"
	);
	VoxelData &data = _terrain->get_storage();
	ERR_FAIL_COND_V_MSG(
			VoxelBuffer::get_depth_bit_count(data.get_format().depths[_channel]) > 16,
			PackedInt32Array(),
			"Channels with more than 16 bits per voxel are not supported"
	);
	VoxelIdSet id_set;
	ERR_FAIL_COND_V_MSG(!id_set.add(to_span(ids)), PackedInt32Array(), "IDs must be from 0 to 65535");

	PackedInt32Array results;
	results.resize(2 * column_count);
	find_top_voxels(data, position, size, _channel, id_set, Span<int32_t>(results.ptrw(), results.size()));
	return results;
}

namespace {

// Asks a script
class ConnectedVoxelsCallback : public ConnectedVoxelsFilter {
public:
	ConnectedVoxelsCallback(const Callable &callback) : _callback(callback) {}

	Answer can_connect(
			const Vector3i from_position,
			const uint32_t from_id,
			const Vector3i to_position,
			const uint32_t to_id
	) override {
		// Its object can be freed between two calls
		ERR_FAIL_COND_V_MSG(!_callback.is_valid(), ANSWER_FAIL, "The callback is no longer valid");
		const Variant answer =
				_callback.call(from_position, static_cast<int64_t>(from_id), to_position, static_cast<int64_t>(to_id));
		// Functions that fail return nothing, or `false` if they are declared to return a bool, which can't be told
		// apart
		ERR_FAIL_COND_V_MSG(answer.get_type() != Variant::BOOL, ANSWER_FAIL, "The callback did not return a bool");
		return static_cast<bool>(answer) ? ANSWER_CONNECT : ANSWER_REFUSE;
	}

private:
	const Callable _callback;
};

} // namespace

Ref<VoxelConnectionResult> VoxelToolTerrain::find_connected_voxels(
		const Vector3i start,
		Ref<VoxelConnectionRules> rules,
		const int64_t max_voxel_count,
		const Vector3i max_size,
		const int64_t max_distance,
		const Callable callback
) const {
	static constexpr int64_t MAX_VOXEL_COUNT = 16 * 1024 * 1024;

	ERR_FAIL_COND_V(_terrain == nullptr, Ref<VoxelConnectionResult>());
	ERR_FAIL_COND_V_MSG(rules.is_null(), Ref<VoxelConnectionResult>(), "There are no rules");
	ERR_FAIL_COND_V_MSG(
			max_voxel_count <= 0 || max_voxel_count > MAX_VOXEL_COUNT,
			Ref<VoxelConnectionResult>(),
			"The largest number of voxels must be from 1 to 16,777,216"
	);
	ERR_FAIL_COND_V_MSG(
			max_size.x == 0 || max_size.y == 0 || max_size.z == 0,
			Ref<VoxelConnectionResult>(),
			"The largest size must be positive, or negative for no limit"
	);
	ERR_FAIL_COND_V_MSG(
			!callback.is_null() && !callback.is_valid(), Ref<VoxelConnectionResult>(), "The callback is not valid"
	);
	// The callback can free the terrain, and even this tool. So nothing of them is used from here on.
	const std::shared_ptr<VoxelData> data = _terrain->get_storage_shared();
	const unsigned int channel = _channel;
	ERR_FAIL_COND_V_MSG(
			VoxelBuffer::get_depth_bit_count(data->get_format().depths[channel]) > 16,
			Ref<VoxelConnectionResult>(),
			"Channels with more than 16 bits per voxel are not supported"
	);
	// Stays the same if the callback changes the rules
	const std::shared_ptr<const VoxelConnectionTable> table = rules->get_shared_table();

	ConnectedVoxelsLimits limits;
	limits.max_voxel_count = static_cast<int32_t>(max_voxel_count);
	limits.max_size = max_size;
	// Distances are smaller than the number of voxels
	limits.max_distance = static_cast<int32_t>(math::clamp<int64_t>(max_distance, -1, MAX_VOXEL_COUNT));

	ConnectedVoxelsCallback filter(callback);
	ConnectedVoxels voxels;
	zylann::voxel::find_connected_voxels(
			*data, channel, start, *table, limits, callback.is_null() ? nullptr : &filter, voxels
	);

	Ref<VoxelConnectionResult> result;
	result.instantiate();
	result->set_voxels(std::move(voxels));
	return result;
}

Ref<VoxelTransferResult> VoxelToolTerrain::lift_connected_voxels(
		Ref<VoxelConnectionResult> found_voxels,
		const int64_t replacement_value
) {
	ERR_FAIL_COND_V(_terrain == nullptr, Ref<VoxelTransferResult>());
	ERR_FAIL_COND_V_MSG(found_voxels.is_null(), Ref<VoxelTransferResult>(), "There are no voxels to lift");
	VoxelData &data = _terrain->get_storage();
	// The channel of the search can be another one than this tool has now
	const unsigned int channel = found_voxels->get_voxels().channel;
	const unsigned int bit_count = VoxelBuffer::get_depth_bit_count(data.get_format().depths[channel]);
	ERR_FAIL_COND_V_MSG(
			bit_count > 16, Ref<VoxelTransferResult>(), "Channels with more than 16 bits per voxel are not supported"
	);
	ERR_FAIL_COND_V_MSG(
			replacement_value < 0 || replacement_value >= (int64_t(1) << bit_count),
			Ref<VoxelTransferResult>(),
			"The channel can't have the replacement value"
	);
	// The bit of the channel is always set, because searches are also possible in light
	const unsigned int channels_mask =
			_terrain->exclude_computed_light(VoxelBuffer::ALL_CHANNELS_MASK) | (1u << channel);

	Ref<godot::VoxelBuffer> buffer;
	buffer.instantiate();
	VoxelTransfer transfer;
	lift_voxels(data, found_voxels->get_voxels(), channels_mask, replacement_value, buffer->get_buffer(), transfer);

	const bool is_ok = transfer.status == VoxelTransfer::STATUS_OK;
	if (is_ok) {
		post_edit_transfer(transfer);
	}
	Ref<VoxelTransferResult> result;
	result.instantiate();
	result->set_result(std::move(transfer), is_ok ? buffer : Ref<godot::VoxelBuffer>());
	return result;
}

Ref<VoxelTransferResult> VoxelToolTerrain::place_voxels(
		const Vector3i position,
		Ref<godot::VoxelBuffer> buffer,
		const PackedInt32Array replaceable_ids
) {
	return place_or_check_voxels(position, buffer, replaceable_ids, false);
}

Ref<VoxelTransferResult> VoxelToolTerrain::check_place_voxels(
		const Vector3i position,
		Ref<godot::VoxelBuffer> buffer,
		const PackedInt32Array replaceable_ids
) const {
	return place_or_check_voxels(position, buffer, replaceable_ids, true);
}

void VoxelToolTerrain::post_edit_transfer(VoxelTransfer &transfer) const {
	_terrain->post_edit_blocks(transfer.box, to_span(transfer.changed_blocks), std::move(transfer.blocks_to_mesh));
	// The result given to scripts does not need them
	transfer.changed_blocks = StdVector<Vector3i>();
}

Ref<VoxelTransferResult> VoxelToolTerrain::place_or_check_voxels(
		const Vector3i position,
		Ref<godot::VoxelBuffer> buffer,
		const PackedInt32Array &replaceable_ids,
		const bool check_only
) const {
	ERR_FAIL_COND_V(_terrain == nullptr, Ref<VoxelTransferResult>());
	ERR_FAIL_COND_V_MSG(buffer.is_null(), Ref<VoxelTransferResult>(), "There is no buffer to place");
	VoxelData &data = _terrain->get_storage();
	ERR_FAIL_COND_V_MSG(
			VoxelBuffer::get_depth_bit_count(data.get_format().depths[_channel]) > 16,
			Ref<VoxelTransferResult>(),
			"Channels with more than 16 bits per voxel are not supported"
	);
	ERR_FAIL_COND_V_MSG(
			replaceable_ids.size() > static_cast<int64_t>(VoxelIdSet::ID_COUNT),
			Ref<VoxelTransferResult>(),
			"There are more than 65536 IDs"
	);
	VoxelIdSet id_set;
	ERR_FAIL_COND_V_MSG(
			!id_set.add(to_span(replaceable_ids)), Ref<VoxelTransferResult>(), "IDs must be from 0 to 65535"
	);
	const unsigned int channels_mask =
			_terrain->exclude_computed_light(VoxelBuffer::ALL_CHANNELS_MASK) | (1u << _channel);

	VoxelTransfer transfer;
	zylann::voxel::place_voxels(
			data, position, buffer->get_buffer(), _channel, channels_mask, id_set, check_only, transfer
	);
	if (transfer.status == VoxelTransfer::STATUS_OK && !check_only) {
		post_edit_transfer(transfer);
	}
	Ref<VoxelTransferResult> result;
	result.instantiate();
	result->set_result(std::move(transfer), Ref<godot::VoxelBuffer>());
	return result;
}

VoxelFormat VoxelToolTerrain::get_format() const {
	ZN_ASSERT(_terrain != nullptr);
	return _terrain->get_storage().get_format();
}

void VoxelToolTerrain::_bind_methods() {
	ClassDB::bind_method(
			D_METHOD("run_blocky_random_tick", "area", "voxel_count", "callback", "batch_count", "tags_mask"),
			&VoxelToolTerrain::run_blocky_random_tick,
			DEFVAL(16),
			DEFVAL(0xffffffff)
	);
	ClassDB::bind_method(
			D_METHOD("for_each_voxel_metadata_in_area", "voxel_area", "callback"),
			&VoxelToolTerrain::for_each_voxel_metadata_in_area
	);
	ClassDB::bind_method(
			D_METHOD("do_hemisphere", "center", "radius", "flat_direction", "smoothness"),
			&VoxelToolTerrain::do_hemisphere,
			DEFVAL(0.0)
	);
	ClassDB::bind_method(D_METHOD("get_top_voxels", "position", "size", "ids"), &VoxelToolTerrain::get_top_voxels);
	ClassDB::bind_method(
			D_METHOD(
					"find_connected_voxels", "start", "rules", "max_voxel_count", "max_size", "max_distance", "callback"
			),
			&VoxelToolTerrain::find_connected_voxels,
			DEFVAL(Vector3i(-1, -1, -1)),
			DEFVAL(-1),
			DEFVAL(Callable())
	);
	ClassDB::bind_method(
			D_METHOD("lift_connected_voxels", "found_voxels", "replacement_value"),
			&VoxelToolTerrain::lift_connected_voxels,
			DEFVAL(0)
	);
	ClassDB::bind_method(
			D_METHOD("place_voxels", "position", "buffer", "replaceable_ids"),
			&VoxelToolTerrain::place_voxels,
			DEFVAL(PackedInt32Array())
	);
	ClassDB::bind_method(
			D_METHOD("check_place_voxels", "position", "buffer", "replaceable_ids"),
			&VoxelToolTerrain::check_place_voxels,
			DEFVAL(PackedInt32Array())
	);

	BIND_CONSTANT(TOP_VOXEL_NOT_LOADED);
	BIND_CONSTANT(TOP_VOXEL_NOT_FOUND);
}

} // namespace zylann::voxel
