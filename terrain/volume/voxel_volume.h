#ifndef VOXEL_VOLUME_H
#define VOXEL_VOLUME_H

#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/core/packed_byte_array.h"
#include "../../util/math/box3i.h"
#include "../voxel_node.h"
#include "volume_contents.h"
#include <memory>

namespace zylann::voxel {

// Holds a finite set of blocky voxels, without viewers, stream or generator. It grows and shrinks with edits.
// Other threads may read the voxels at any time. Everything else must be used from the main thread.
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

	void set_max_size(const int size);
	int get_max_size() const;

	void set_chunk_size(const int size);
	int get_chunk_size() const;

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

protected:
	void _validate_property(PropertyInfo &p_property) const;

private:
	void update_block(const Vector3i bpos, bool &out_shrunk);
	void schedule_signals(const Box3i box);
	void on_process_frame();

	AABB _b_get_used_box() const;

	static void _bind_methods();

	std::shared_ptr<VoxelData> _data;
	Ref<VoxelMesher> _mesher;

	// What is in each block of the storage, with boxes in voxels of the volume. An edit searches only the blocks it
	// touches, and the results below are updated with the difference.
	StdUnorderedMap<Vector3i, VolumeContents> _blocks;
	Box3i _used_box;
	uint64_t _voxel_count = 0;

	Vector3i _origin;
	int _max_size = DEFAULT_MAX_SIZE;
	int _chunk_size = 16;

	// Signals to emit in the next frame
	Box3i _changed_box;
	bool _emptied = false;
	bool _signals_scheduled = false;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_H
