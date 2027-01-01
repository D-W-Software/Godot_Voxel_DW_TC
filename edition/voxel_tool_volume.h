#ifndef VOXEL_TOOL_VOLUME_H
#define VOXEL_TOOL_VOLUME_H

#include "../util/godot/object_weak_ref.h"
#include "voxel_tool.h"

namespace zylann::voxel {

class VoxelVolume;
struct VolumeContentsMask;

// Edits the blocky voxels of a `VoxelVolume`. Edits that would make it larger than its maximum size print an error and
// change nothing.
class VoxelToolVolume : public VoxelTool {
	GDCLASS(VoxelToolVolume, VoxelTool)
public:
	VoxelToolVolume() {}
	VoxelToolVolume(VoxelVolume *volume);

	void set_voxel(Vector3i pos, uint64_t v) override;
	void do_point(Vector3i pos) override;
	void do_sphere(Vector3 center, float radius) override;
	void do_box(Vector3i begin, Vector3i end) override;
	void do_path(Span<const Vector3> positions, Span<const float> radii) override;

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

	Ref<VoxelRaycastResult> raycast(Vector3 pos, Vector3 dir, float max_distance, uint32_t collision_mask) override;
	// True if all of the box can be filled
	bool is_area_editable(const Box3i &box) const override;

	void set_voxel_metadata(const Vector3i pos, const Variant &meta) override;
	Variant get_voxel_metadata(const Vector3i pos) const override;
	Vector2i get_voxel_light(const Vector3i pos) const override;
	Color get_voxel_light_color(const Vector3i pos) const override;

	VoxelFormat get_format() const override;

	// Smooth voxels are not supported, so these only print an error

	float get_voxel_f_interpolated(const Vector3 pos) const override;
	void set_voxel_f(Vector3i pos, float v) override;
#ifdef VOXEL_ENABLE_MESH_SDF
	void do_mesh(const VoxelMeshSDF &mesh_sdf, const Transform3D &transform, const float isolevel) override;
#endif
	void sdf_stamp_erase(const VoxelBuffer &stamp, Vector3i pos) override;
	void smooth_sphere(Vector3 sphere_center, float sphere_radius, int blur_radius) override;
	void grow_sphere(Vector3 sphere_center, float sphere_radius, float strength) override;

protected:
	uint64_t _get_voxel(Vector3i pos) const override;
	float _get_voxel_f(Vector3i pos) const override;

private:
	uint64_t get_edit_value() const;
	// Prints an error if the tool is in a mode that volumes don't have
	bool check_shape_settings() const;
	bool adds_matter(const VoxelVolume &volume, const uint64_t value) const;
	// Tells if an edit that sets voxels of the box to this value can be done. Removes the part of the box where it
	// changes nothing.
	bool begin_edit(const VoxelVolume &volume, Box3i &box, const uint64_t value) const;
	// Same for pasting. Also finds the channels to paste. `out_creates_blocks` tells if something else than air is
	// added.
	bool begin_paste(
			const VoxelVolume &volume,
			const Vector3i pos,
			const VoxelBuffer &src,
			uint8_t &channels_mask,
			const VolumeContentsMask *mask,
			bool &out_creates_blocks
	) const;
	template <typename TShape>
	void write_shape(VoxelVolume &volume, const TShape &shape, const Box3i box, const uint64_t value);

	// When compiling with GodotCpp, `_bind_methods` is not optional.
	static void _bind_methods() {}

	// Volumes can be freed at any time, also while scripts still have their tool
	zylann::godot::ObjectWeakRef<VoxelVolume> _volume;
};

} // namespace zylann::voxel

#endif // VOXEL_TOOL_VOLUME_H
