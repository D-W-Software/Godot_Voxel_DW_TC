#ifndef VOXEL_MESH_BLOCK_VISIBILITY_H
#define VOXEL_MESH_BLOCK_VISIBILITY_H

#include "../../util/containers/std_vector.h"
#include "../../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

// Finds which mesh blocks can be seen from the camera through open space ("cave culling"), using the face-to-face
// connectivity of each block (see `VoxelMesher::Output::connectivity_mask` and `blocky::ConnectivityFace`).

// Dense grid of mesh blocks around the camera, in mesh block coordinates. Cells without a block stop the search.
class MeshBlockVisibilityGrid {
public:
	// Clears the grid and makes it cover `size` blocks from `origin`.
	void reset(const Vector3i origin, const Vector3i size);

	inline bool contains(const Vector3i bpos) const {
		const Vector3i rpos = bpos - _origin;
		return rpos.x >= 0 && rpos.y >= 0 && rpos.z >= 0 && rpos.x < _size.x && rpos.y < _size.y && rpos.z < _size.z;
	}

	// Adds a block with its connectivity mask. Ignored outside of the grid.
	void set_block(const Vector3i bpos, const uint16_t connectivity_mask);

	// True if the last flood reached the block (false outside of the grid).
	bool is_reached(const Vector3i bpos) const;

	// Faces through which the last flood entered the block (bits indexed by `blocky::ConnectivityFace`; all six for
	// seed blocks, none for blocks not reached).
	uint8_t get_entry_faces(const Vector3i bpos) const;

	unsigned int get_reached_count() const {
		return _reached_count;
	}

	// Breadth-first search starting from the seed blocks (the blocks around the camera, from `seed_min` to
	// `seed_max` inclusive). From a block entered through face A, the search goes on through face B only if A and B
	// are connected in that block (seed blocks can be left through any face). It only moves away from the seeds along
	// each axis: a step towards decreasing X is not taken from a block whose X is above `seed_max.x`, and so on. A
	// block entered again through another face goes on through the faces that new entry opens, so a block entered
	// through several faces is not missed.
	// Returns how many seed blocks exist; when none does, nothing is reached.
	unsigned int flood(const Vector3i seed_min, const Vector3i seed_max);

private:
	inline unsigned int get_index(const Vector3i rpos) const {
		return rpos.x + _size.x * (rpos.y + _size.y * rpos.z);
	}

	static constexpr uint16_t PRESENT_BIT = 1 << 15;
	static constexpr uint8_t REACHED_BIT = 1 << 7;

	Vector3i _origin;
	Vector3i _size;
	unsigned int _reached_count = 0;
	// Per cell: connectivity mask, with `PRESENT_BIT` if there is a block
	StdVector<uint16_t> _masks;
	// Per cell: faces the flood entered through, with `REACHED_BIT`
	StdVector<uint8_t> _entries;
	// Per cell: faces the flood already left through, or will
	StdVector<uint8_t> _exits;

	struct QueueItem {
		Vector3i rpos;
		// Faces to leave through
		uint8_t exits;
	};
	StdVector<QueueItem> _queue;
};

} // namespace zylann::voxel

#endif // VOXEL_MESH_BLOCK_VISIBILITY_H
