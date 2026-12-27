#ifndef VOXEL_INSTANCE_GROUND_FINDER_H
#define VOXEL_INSTANCE_GROUND_FINDER_H

#include "../../meshers/blocky/voxel_blocky_library_base.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/core/vector3.h"
#include "../../util/math/box3i.h"
#include "../../util/math/vector3f.h"
#include "../../util/math/vector3i.h"
#include "../../util/memory/memory.h"

namespace zylann::voxel {

class VoxelData;
class VoxelMesher;

// Fork addition: tells if instances still have ground in terrains of cubes or blocky models, where there is no SDF.
//
// An instance is on the surface of a voxel, so it has ground if a voxel that is not empty touches the position where it
// was placed. That works on top, at sides, below overhangs and on models that do not fill their voxel.
//
// Made for a single operation, on one thread. Voxels are read in chunks which are kept for the next instances.
class InstanceGroundFinder {
public:
	enum Mode {
		// The terrain has a distance field, this class is not needed
		MODE_SDF,
		MODE_BLOCKY,
		MODE_CUBES,
		// It is not known what the mesher makes of voxels
		MODE_UNKNOWN
	};

	// How an item places its instances
	struct Placement {
		// Distance from the surface to instances, along their up direction
		float offset = 0.f;
		// If not, the surface can be anywhere in the voxel below
		bool is_offset_known = false;
		// Some instances are upside down
		bool can_be_flipped = false;
	};

	InstanceGroundFinder(const VoxelData &data, const Ref<VoxelMesher> &mesher);

	inline Mode get_mode() const {
		return _mode;
	}

	// Must be called before testing instances of another item
	inline void set_placement(const Placement placement) {
		_placement = placement;
	}

	// If so, instances can lose their ground because of an edit in another block
	inline bool has_oversized_models() const {
		return _has_oversized_models;
	}

	// Gets the voxels where the ground of instances can be a voxel of the edited box
	Box3i get_affected_box(const Box3i edited_box, const unsigned int lod_index) const;

	// Tells if an instance lost its ground because of an edit. Always false if it is not near the edited box.
	// The position is relative to the origin, which must be a multiple of the size of voxels at the given LOD.
	bool is_floating(
			const Vector3 position,
			const Vector3 up,
			const Vector3i origin,
			const unsigned int lod_index,
			const Box3i edited_box
	);

private:
	struct VoxelInfo {
		bool is_empty = true;
		bool is_fluid = false;
		// The model is larger than its voxel
		bool is_oversized = false;
		// The model is too large to look for it around each instance
		bool is_too_large = false;
		// Bits are indexed with the Cube::Side enum
		uint8_t empty_sides_mask = 0;
		Vector3f bounds_min;
		Vector3f bounds_max;
	};

	bool is_touching_ground(
			const Vector3 surface_position,
			const Vector3 up,
			const Vector3i origin,
			const unsigned int voxel_size,
			const float margin
	);

	bool is_touching_oversized_model(
			const Vector3 surface_position,
			const Vector3i origin,
			const unsigned int voxel_size,
			const float margin
	);

	// Tells if a too large model might reach the position, in voxels of the terrain. Not precise.
	bool is_near_too_large_model(const Vector3i position, const unsigned int lod_index);
	bool has_too_large_model_in_chunk(const Vector3i chunk_position);

	// The position is relative to the voxel
	bool is_touching_inner_triangles(const uint32_t value, const Vector3f position, const float margin) const;

	// Returns null if the chunk is not loaded
	const VoxelBuffer *try_get_chunk(const Vector3i chunk_position);
	// Returns false if the voxel is not loaded
	bool try_get_voxel(const Vector3i position, uint32_t &out_value);
	const VoxelInfo &get_voxel_info(const uint32_t value);

	const VoxelData &_data;
	Ref<VoxelBlockyLibraryBase> _library;
	Placement _placement;
	Mode _mode = MODE_UNKNOWN;
	VoxelBuffer::ChannelId _channel = VoxelBuffer::CHANNEL_TYPE;
	bool _has_oversized_models = false;
	// Bounds of all models together, relative to their voxel. Those that are too large are not included.
	Vector3f _models_bounds_min;
	Vector3f _models_bounds_max = Vector3f(1.f, 1.f, 1.f);
	bool _has_too_large_models = false;
	Vector3f _too_large_models_bounds_min;
	Vector3f _too_large_models_bounds_max;

	// Chunks that are not loaded are null
	StdUnorderedMap<Vector3i, UniquePtr<VoxelBuffer>> _chunks;
	Vector3i _last_chunk_position;
	const VoxelBuffer *_last_chunk = nullptr;
	bool _has_last_chunk = false;

	StdUnorderedMap<uint32_t, VoxelInfo> _voxel_infos;

	// Results per chunk
	StdUnorderedMap<Vector3i, bool> _chunks_with_too_large_models;
	StdUnorderedMap<Vector3i, bool> _chunks_near_too_large_models;
	unsigned int _chunks_near_too_large_models_lod_index = 0;
};

} // namespace zylann::voxel

#endif // VOXEL_INSTANCE_GROUND_FINDER_H
