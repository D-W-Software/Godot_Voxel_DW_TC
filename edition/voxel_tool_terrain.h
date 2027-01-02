#ifndef VOXEL_TOOL_TERRAIN_H
#define VOXEL_TOOL_TERRAIN_H

#include "../util/godot/core/packed_arrays.h"
#include "../util/godot/core/random_pcg.h"
#include "voxel_connection_result.h"
#include "voxel_connection_rules.h"
#include "voxel_tool.h"
#include "voxel_transfer_result.h"

namespace zylann::voxel {

class VoxelTerrain;
class VoxelBlockyLibraryBase;
class VoxelData;

class VoxelToolTerrain : public VoxelTool {
	GDCLASS(VoxelToolTerrain, VoxelTool)
public:
	VoxelToolTerrain();
	VoxelToolTerrain(VoxelTerrain *terrain);

	bool is_area_editable(const Box3i &box) const override;
	Ref<VoxelRaycastResult> raycast(
			Vector3 p_pos,
			Vector3 p_dir,
			float p_max_distance,
			uint32_t p_collision_mask
	) override;

	void set_voxel_metadata(const Vector3i pos, const Variant &meta) override;
	Variant get_voxel_metadata(const Vector3i pos) const override;
	Vector2i get_voxel_light(const Vector3i pos) const override; // Fork patch
	Color get_voxel_light_color(const Vector3i pos) const override; // Fork patch

	void copy(
			const Vector3i pos,
			VoxelBuffer &dst,
			const uint8_t p_channels_mask,
			const bool with_metadata
	) const override;

	void paste(Vector3i pos, const VoxelBuffer &src, uint8_t channels_mask) override;

	void paste_masked(
			Vector3i pos,
			Ref<godot::VoxelBuffer> p_voxels,
			uint8_t channels_mask,
			uint8_t mask_channel,
			uint64_t mask_value
	) override;

	void paste_masked_writable_list(
			Vector3i pos,
			Ref<godot::VoxelBuffer> p_voxels,
			uint8_t channels_mask,
			uint8_t src_mask_channel,
			uint64_t src_mask_value,
			uint8_t dst_mask_channel,
			PackedInt32Array dst_writable_list
	) override;

	void do_box(Vector3i begin, Vector3i end) override;
	void do_sphere(Vector3 center, float radius) override;
	void do_path(Span<const Vector3> positions, Span<const float> radii) override;
#ifdef VOXEL_ENABLE_MESH_SDF
	void do_mesh(const VoxelMeshSDF &mesh_sdf, const Transform3D &transform, const float isolevel) override;
#endif

	// Specialized API

	void do_hemisphere(Vector3 center, float radius, Vector3 flat_direction, float smoothness);

	void run_blocky_random_tick(
			const AABB voxel_area,
			const int voxel_count,
			const Callable &callback,
			const int block_batch_count,
			const uint32_t tags_mask
	);

	void for_each_voxel_metadata_in_area(AABB voxel_area, const Callable &callback);

	// Fork addition: finds the highest voxel of each column of a box that has one of the given IDs.
	// Returns height and ID of each column.
	PackedInt32Array get_top_voxels(const Vector3i position, const Vector3i size, const PackedInt32Array ids) const;

	// Fork addition: finds the voxels that hang together with the one at `start`. Negative limits are no limits.
	// Returns null if arguments are not valid.
	Ref<VoxelConnectionResult> find_connected_voxels(
			const Vector3i start,
			Ref<VoxelConnectionRules> rules,
			const int64_t max_voxel_count,
			const Vector3i max_size,
			const int64_t max_distance,
			const Callable callback
	) const;

	// Fork addition: moves voxels that were found into a buffer as one edit, and leaves `replacement_value` behind.
	// Does all or nothing. Returns null if arguments are not valid.
	Ref<VoxelTransferResult> lift_connected_voxels(
			Ref<VoxelConnectionResult> found_voxels,
			const int64_t replacement_value
	);

	// Fork addition: writes all voxels of a buffer that are not air as one edit, if they only replace air or values in
	// `replaceable_ids`. Does all or nothing. Returns null if arguments are not valid.
	Ref<VoxelTransferResult> place_voxels(
			const Vector3i position,
			Ref<godot::VoxelBuffer> buffer,
			const PackedInt32Array replaceable_ids
	);

	// Fork addition: returns what `place_voxels` would return, and changes nothing
	Ref<VoxelTransferResult> check_place_voxels(
			const Vector3i position,
			Ref<godot::VoxelBuffer> buffer,
			const PackedInt32Array replaceable_ids
	) const;

	VoxelFormat get_format() const override;

protected:
	uint64_t _get_voxel(Vector3i pos) const override;
	float _get_voxel_f(Vector3i pos) const override;
	void _set_voxel(Vector3i pos, uint64_t v) override;
	void _set_voxel_f(Vector3i pos, float v) override;
	void _post_edit(const Box3i &box) override;

private:
	static void _bind_methods();

	Ref<VoxelTransferResult> place_or_check_voxels(
			const Vector3i position,
			Ref<godot::VoxelBuffer> buffer,
			const PackedInt32Array &replaceable_ids,
			const bool check_only
	) const;
	void post_edit_transfer(VoxelTransfer &transfer) const;

	VoxelTerrain *_terrain = nullptr;
	RandomPCG _random;
};

} // namespace zylann::voxel

#endif // VOXEL_TOOL_TERRAIN_H
