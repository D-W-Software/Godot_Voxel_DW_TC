#ifndef VOXEL_MESH_BLOCK_VISIBILITY_H
#define VOXEL_MESH_BLOCK_VISIBILITY_H

#include "../../util/containers/std_vector.h"
#include "../../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

// Finds which mesh blocks can be seen from the camera through open space ("cave culling"), using the face-to-face
// connectivity of each block (see `VoxelMesher::Output::connectivity_mask` and `blocky::ConnectivityFace`).

// Dense grid of mesh blocks around the camera, in mesh block coordinates. The search goes through cells without a block
// as if they were fully open (the camera sees through them), but they never count as reached or culled blocks.
// It also remembers which blocks are hidden ("culled"), so that after a flood or a change only the blocks whose
// visibility changed are reported (`get_changes`), and it can be kept up to date block by block between floods.
class MeshBlockVisibilityGrid {
public:
	// Clears the grid and makes it cover `size` blocks from `origin`.
	void reset(const Vector3i origin, const Vector3i size);

	// Makes the grid cover `size` blocks from `origin`, keeping the blocks and culled states of the cells it still
	// covers. Culled blocks it no longer covers are reported as changes (they must be shown). The flood is cleared:
	// call `flood` again.
	void reframe(const Vector3i origin, const Vector3i size);

	inline Vector3i get_origin() const {
		return _origin;
	}

	inline Vector3i get_size() const {
		return _size;
	}

	inline bool contains(const Vector3i bpos) const {
		const Vector3i rpos = bpos - _origin;
		return rpos.x >= 0 && rpos.y >= 0 && rpos.z >= 0 && rpos.x < _size.x && rpos.y < _size.y && rpos.z < _size.z;
	}

	// Adds a block with its connectivity mask, and whether it is currently culled. Ignored outside of the grid. Does
	// not update the flood.
	void set_block(const Vector3i bpos, const uint16_t connectivity_mask, const bool culled = false);

	// Adds a block or changes its connectivity mask, after a flood. Where the change can only make the flood reach
	// more blocks (new connections in a reached block), the flood goes on from there right away; culled blocks it
	// newly reaches stop being culled and are reported as changes. Where it could reach fewer (lost connections in a
	// reached block, or a new block that is not fully open in a reached cell), the flood becomes stale (see
	// `is_stale`). Ignored outside of the grid.
	void update_block(const Vector3i bpos, const uint16_t connectivity_mask);

	// Removes a block. If the flood had reached it, the flood goes on right away through the now open cell. Ignored
	// outside of the grid.
	void remove_block(const Vector3i bpos);

	// True if there is a block at this position (false outside of the grid).
	bool has_block(const Vector3i bpos) const;

	// True if the last flood reached the block (false outside of the grid).
	bool is_reached(const Vector3i bpos) const;

	// Faces through which the last flood entered the block (bits indexed by `blocky::ConnectivityFace`; all six for
	// seed blocks, none for blocks not reached).
	uint8_t get_entry_faces(const Vector3i bpos) const;

	unsigned int get_reached_count() const {
		return _reached_count;
	}

	// Breadth-first search starting from the seed cells (the cells around the camera, from `seed_min` to
	// `seed_max` inclusive). From a block entered through face A, the search goes on through face B only if A and B
	// are connected in that block (seed blocks can be left through any face). It only moves away from the seeds along
	// each axis: a step towards decreasing X is not taken from a block whose X is above `seed_max.x`, and so on. A
	// block entered again through another face goes on through the faces that new entry opens, so a block entered
	// through several faces is not missed. Culled blocks it reaches stop being culled (reported as changes).
	// Returns how many seed blocks exist.
	unsigned int flood(const Vector3i seed_min, const Vector3i seed_max);

	// True after a flood, until `reset` or `reframe`.
	bool is_flooded() const {
		return _flooded;
	}

	// True if blocks were added or lost connections since the last flood, so it may reach blocks a new flood would
	// not (it never misses blocks a new flood would reach: hiding can be late, but never wrong).
	bool is_stale() const {
		return _stale;
	}

	// After a flood: every block it did not reach becomes culled, every other block not culled. With `show_all`, no
	// block is culled, and no flood is needed before (it is cheap to call again if nothing is culled). Blocks whose
	// culled state changed are reported as changes.
	void update_culling(const bool show_all);

	// Whether the block is culled (false outside of the grid).
	bool is_culled(const Vector3i bpos) const;

	unsigned int get_culled_count() const {
		return _culled_count;
	}

	// Positions of the blocks whose culled state changed since `clear_changes`. They may repeat, and may name blocks
	// removed since: read the state with `is_culled`.
	const StdVector<Vector3i> &get_changes() const {
		return _changes;
	}

	void clear_changes() {
		_changes.clear();
	}

private:
	inline unsigned int get_index(const Vector3i rpos) const {
		return rpos.x + _size.x * (rpos.y + _size.y * rpos.z);
	}

	inline bool is_seed(const Vector3i rpos) const {
		return rpos.x >= _rseed_min.x && rpos.y >= _rseed_min.y && rpos.z >= _rseed_min.z && rpos.x <= _rseed_max.x &&
				rpos.y <= _rseed_max.y && rpos.z <= _rseed_max.z;
	}

	// Whether the flood may leave the cell at `rpos` through `exit_face`: it stays in the grid and does not move
	// back towards the seeds.
	bool can_exit(const Vector3i rpos, const uint8_t exit_face) const;
	// The cell at `rpos` gets reached through `entry_face`; queues the faces this newly leads to.
	void enter(const Vector3i rpos, const unsigned int index, const uint8_t entry_face);
	void enter_seed(const Vector3i rpos, const unsigned int index);
	// The block in the reached cell at `rpos` has new connections, or was removed: queues the faces they lead to.
	void reopen(const Vector3i rpos, const unsigned int index);
	void propagate();
	void set_culled(const unsigned int index, const Vector3i rpos, const bool culled);

	static constexpr uint16_t PRESENT_BIT = 1 << 15;
	static constexpr uint8_t REACHED_BIT = 1 << 7;

	Vector3i _origin;
	Vector3i _size;
	// Seed range of the last flood, relative to the grid
	Vector3i _rseed_min;
	Vector3i _rseed_max;
	bool _flooded = false;
	bool _stale = false;
	// Last `update_culling` showed every block
	bool _show_all = false;
	unsigned int _reached_count = 0;
	unsigned int _culled_count = 0;
	// Per cell: connectivity mask, with `PRESENT_BIT` if there is a block. All connections if there is none.
	StdVector<uint16_t> _masks;
	// Per cell: faces the flood entered through, with `REACHED_BIT`
	StdVector<uint8_t> _entries;
	// Per cell: faces the flood already left through, or will
	StdVector<uint8_t> _exits;
	// Per cell: 1 if the block is culled
	StdVector<uint8_t> _culled;
	StdVector<Vector3i> _changes;

	struct QueueItem {
		Vector3i rpos;
		// Faces to leave through
		uint8_t exits;
	};
	StdVector<QueueItem> _queue;
};

} // namespace zylann::voxel

#endif // VOXEL_MESH_BLOCK_VISIBILITY_H
