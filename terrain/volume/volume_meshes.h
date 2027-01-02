#ifndef VOXEL_VOLUME_MESHES_H
#define VOXEL_VOLUME_MESHES_H

#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/godot/classes/material.h"
#include "../../util/math/box3i.h"
#include "../../util/memory/memory.h"
#include "../../util/non_copyable.h"
#include "../fixed_lod/voxel_mesh_block_vt.h"
#include "volume_body.h"
#include "volume_contents.h"
#include "volume_mesh_task.h"

namespace zylann::voxel {

// Meshes of the chunks of a `VoxelVolume`, and which of them don't show the latest voxels. Shapes of its body are built
// together with them, so what can be seen and what can be touched always match.
//
// Meshes are built in batches, one at a time, and all meshes of a batch appear together. Edits that are made meanwhile
// wait for the next batch. If they affect chunks of the current batch, some of its tasks may have read voxels before
// the edit and others after it, so gaps could show between these chunks. Results of chunks that were edited are dropped
// then, and the other ones only appear together with the next batch. Voxels of that one are copied before its tasks
// start, so edits can't delay it again.
class VolumeMeshes : public NonCopyable {
public:
	// What is in each block of the storage
	using BlockContents = StdUnorderedMap<Vector3i, VolumeContents>;
	using Chunks = StdUnorderedMap<Vector3i, UniquePtr<VoxelMeshBlockVT>>;

	VolumeMeshes();
	~VolumeMeshes();

	// Without a mesher, there are no meshes
	void set_mesher(Ref<VoxelMesher> mesher, const BlockContents &blocks);
	// The storage can't have blocks that are smaller than chunks. Meshes of chunks of another size are removed.
	void set_chunk_size(const int size, const BlockContents &blocks);

	// While disabled, nothing is built and there are no meshes. Otherwise it behaves the same: changed chunks are not
	// up to date until the next call of `start_batch`.
	void set_enabled(const bool enabled, const BlockContents &blocks);
	bool is_enabled() const {
		return _enabled;
	}

	// Gives the volume a body, or removes it. The body has no shapes until they are built.
	void set_body_enabled(const bool enabled, const VoxelVolume &volume, const BlockContents &blocks);
	// Null if disabled
	VolumeBody *get_body() const {
		return _body.get();
	}
	// Which models have shapes, see `VoxelBlockyModel::get_collision_mask`
	void set_collision_voxel_mask(const uint32_t mask, const BlockContents &blocks);
	uint32_t get_collision_voxel_mask() const {
		return _collision_voxel_mask;
	}

	// To call after voxels changed in the box
	void update_box(const Box3i voxel_box, const BlockContents &blocks);
	void update_all(const BlockContents &blocks);

	// True if the meshes show the latest voxels
	bool is_up_to_date() const;
	bool is_building() const;

	// Starts to build what is not up to date. There must be no other batch. The volume is told when the tasks of the
	// batch are finished. If there is nothing to build, everything is up to date immediately.
	void start_batch(VoxelVolume &volume, const std::shared_ptr<VoxelData> &data, const BlockContents &blocks);
	// Shows the meshes, if they match each other. Batches that are not the current one are ignored, false is returned.
	bool finish_batch(const std::shared_ptr<VolumeMeshBatch> &batch, const VoxelVolume &volume);

	void update_world(const VoxelVolume &volume);
	void update_visibility(const VoxelVolume &volume);
	void update_transform(const VoxelVolume &volume);
	void set_material_override(const Ref<Material> material);

	// Each has a mesh
	const Chunks &get_chunks() const {
		return _chunks;
	}
	template <typename F>
	void for_each_chunk(F action) {
		for (auto it = _chunks.begin(); it != _chunks.end(); ++it) {
			action(*it->second);
		}
	}

	// How many meshes were requested since the volume was created
	uint64_t get_mesh_request_count() const {
		return _mesh_request_count;
	}
	// How many times the shapes of a chunk were requested since the volume was created
	uint64_t get_shapes_request_count() const {
		return _shapes_request_count;
	}

private:
	using ChunkParts = StdUnorderedMap<Vector3i, uint8_t>;

	bool has_voxels(const Vector3i chunk_position, const BlockContents &blocks) const;
	void set_outdated(const Vector3i chunk_position, const uint8_t parts);
	// Everything that has voxels, and everything that may have to be removed
	void set_all_outdated(const uint8_t parts, const BlockContents &blocks);
	void forget_outdated_parts(const uint8_t parts);
	uint8_t get_outdated_parts(const Vector3i chunk_position) const;
	void cancel_batch();
	void remove_meshes();
	void show(VolumeMeshBatch::Result &result, const VoxelVolume &volume);
	void show_mesh(VolumeMeshBatch::Result &result, const VoxelVolume &volume);

	Ref<VoxelMesher> _mesher;
	int _chunk_size = 16;
	bool _enabled = true;
	Chunks _chunks;
	UniquePtr<VolumeBody> _body;
	uint32_t _collision_voxel_mask = 0xffffffff;
	// Chunks that have to be looked at by the next batch, and which parts of them. They don't always have voxels or a
	// mesh.
	ChunkParts _outdated_chunks;
	// Chunks of the current batch
	StdUnorderedSet<Vector3i> _batch_chunks;
	std::shared_ptr<VolumeMeshBatch> _batch;
	// Results that can only appear together with the next batch
	StdVector<VolumeMeshBatch::Result> _held_results;
	bool _copy_voxels_first = false;
	uint64_t _mesh_request_count = 0;
	uint64_t _shapes_request_count = 0;
};

} // namespace zylann::voxel

#endif // VOXEL_VOLUME_MESHES_H
