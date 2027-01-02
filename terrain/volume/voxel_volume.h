#ifndef VOXEL_VOLUME_H
#define VOXEL_VOLUME_H

#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/core/packed_byte_array.h"
#include "../../util/math/box3i.h"
#include "../voxel_node.h"
#include "interpolated_transform.h"
#include "volume_contents.h"
#include "volume_meshes.h"
#include <memory>

namespace zylann::voxel {

class VoxelBlockyLibraryBase;

// Holds a finite set of blocky voxels, without viewers, stream or generator. It grows and shrinks with edits.
// Other threads may read the voxels at any time. Everything else must be used from the main thread.
// Meshes are built in other threads, and only what changed (see `VolumeMeshes`). Nothing is processed in each frame.
class VoxelVolume : public VoxelNode {
	GDCLASS(VoxelVolume, VoxelNode)
public:
	static constexpr int DEFAULT_MAX_SIZE = 256;
	static constexpr int MAX_MAX_SIZE = 1024;

	VoxelVolume();

	void set_mesher(Ref<VoxelMesher> mesher) override;
	Ref<VoxelMesher> get_mesher() const override;

	// Volumes have neither, so these only print an error
	void set_stream(Ref<VoxelStream> stream) override;
	void set_generator(Ref<VoxelGenerator> generator) override;

	VoxelData &get_storage() const override;
	Ref<VoxelTool> get_voxel_tool() override;
	void on_format_changed() override;
	void remesh_all_blocks() override;
	Node3D *convert_to_nodes(const BitField<NodeConversionFlags> flags) const override;

	void set_material_override(Ref<Material> material);
	Ref<Material> get_material_override() const;

	void set_max_size(const int size);
	int get_max_size() const;

	void set_chunk_size(const int size);
	int get_chunk_size() const;

	// Without a screen, nobody sees meshes, so they are only built if this is enabled
	void set_build_meshes_when_headless(const bool enabled);
	bool get_build_meshes_when_headless() const;

	// Gives the volume a body in the physics server, with few boxes as shapes
	void set_body_enabled(const bool enabled);
	bool is_body_enabled() const;
	// Invalid if it has no body
	RID get_body_rid() const;

	void set_collision_layer(const int layer);
	int get_collision_layer() const;

	void set_collision_mask(const int mask);
	int get_collision_mask() const;

	// Models without any of these bits in their collision mask have no shapes
	void set_collision_voxel_mask(const uint32_t mask);
	uint32_t get_collision_voxel_mask() const;

	// Goes to the transform at once: neither physics interpolation nor the body show a movement
	void teleport(const Transform3D global_transform);

	// Smallest box with all voxels that are not air or have metadata
	Box3i get_used_box() const;
	// Number of voxels that are not air
	int64_t get_voxel_count() const;
	bool is_empty() const;
	void clear();

	// Position in voxels that is saved with the volume. It changes nothing.
	void set_origin(const Vector3i origin);
	Vector3i get_origin() const;

	// Returns an empty array if the volume can't be saved
	PackedByteArray save_to_bytes() const;
	// If it fails, nothing changes
	Error load_from_bytes(const PackedByteArray bytes);

	// Edits are written directly to the storage. Before, if they can turn voxels of a box into something else than air,
	// or give them metadata, `can_add_box` has to be true. After, `post_edit` must be called with all of the edited
	// box.
	bool can_add_box(const Box3i box) const;
	void post_edit(const Box3i box);

	// True if meshes show the latest voxels, and `meshed` was emitted
	bool is_meshed() const;
	const VolumeMeshes &get_meshes() const;
	// Where meshes are shown in the world. With physics interpolation, this is behind the transform of the node.
	const Transform3D &get_shown_transform() const;
	// Internal, called by tasks on the main thread
	void on_mesh_batch_finished(const std::shared_ptr<VolumeMeshBatch> &batch);
	// Internal. Emits signals and starts to build meshes. Happens by itself at the start of the next frame.
	void process_changes();

protected:
	void _validate_property(PropertyInfo &p_property) const;
	void _notification(int p_what);

	void _on_gi_mode_changed() override;
	void _on_shadow_casting_changed() override;
	void _on_render_layers_mask_changed() override;

private:
	void update_block(const Vector3i bpos, bool &out_shrunk);
	void schedule_signals(const Box3i box);
	void schedule_meshing();
	void schedule_process_frame();
	void on_process_frame();
	void on_mesher_changed();
	void on_library_baked();
	void update_library_connection();
	void reset_shown_transform();
	void on_transform_changed();
	void on_interpolation_frame();
	void on_physics_frame();
	void schedule_waking();
	void set_interpolating(const bool enabled);

#ifdef VOXEL_TESTS
	// Allows scene tests to check what is otherwise only known to the renderer
	Transform3D _b_test_get_shown_transform() const;
	Vector3i _b_test_get_body_stats() const;
#endif

	AABB _b_get_used_box() const;

	static void _bind_methods();

	std::shared_ptr<VoxelData> _data;
	Ref<VoxelMesher> _mesher;
	// The one that tells us when it is baked
	Ref<VoxelBlockyLibraryBase> _library;
	Ref<Material> _material_override;
	VolumeMeshes _meshes;
	InterpolatedTransform _shown_transform;
	// The shown transform is updated in each frame. Only while the volume moves.
	bool _is_interpolating = false;

	// What is in each block of the storage, with boxes in voxels of the volume. An edit searches only the blocks it
	// touches, and the results below are updated with the difference.
	StdUnorderedMap<Vector3i, VolumeContents> _blocks;
	Box3i _used_box;
	uint64_t _voxel_count = 0;

	Vector3i _origin;
	int _max_size = DEFAULT_MAX_SIZE;
	int _chunk_size = 16;
	bool _build_meshes_when_headless = false;
	int _collision_layer = 1;
	int _collision_mask = 1;
	bool _waking_scheduled = false;

	// Signals to emit in the next frame
	Box3i _changed_box;
	bool _emptied = false;
	// `meshed` must be emitted once meshes are up to date
	bool _meshed_pending = false;
	bool _process_frame_scheduled = false;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_H
