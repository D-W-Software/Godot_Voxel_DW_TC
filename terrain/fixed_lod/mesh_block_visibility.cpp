#include "mesh_block_visibility.h"
#include "../../meshers/blocky/blocky_connectivity.h"
#include <algorithm>

namespace zylann::voxel {

using namespace blocky;

namespace {
constexpr uint8_t ALL_FACES = 0b111111;

// Faces a block can be left through when entered through `entry_face`
inline uint8_t get_exits_from_entry(const uint16_t mask, const uint8_t entry_face) {
	uint8_t exits = 0;
	for (uint8_t face = 0; face < CONNECTIVITY_FACE_COUNT; ++face) {
		if (face != entry_face && are_faces_connected(mask, entry_face, face)) {
			exits |= 1 << face;
		}
	}
	return exits;
}

inline Vector3i get_face_step(const uint8_t face) {
	Vector3i d;
	d[face >> 1] = (face & 1) != 0 ? 1 : -1;
	return d;
}
} // namespace

void MeshBlockVisibilityGrid::reset(const Vector3i origin, const Vector3i size) {
	_origin = origin;
	_size = Vector3i(std::max(size.x, 0), std::max(size.y, 0), std::max(size.z, 0));
	const size_t volume = static_cast<size_t>(_size.x) * _size.y * _size.z;
	_masks.resize(volume);
	_entries.resize(volume);
	_exits.resize(volume);
	_culled.resize(volume);
	std::fill(_masks.begin(), _masks.end(), 0);
	std::fill(_entries.begin(), _entries.end(), 0);
	std::fill(_exits.begin(), _exits.end(), 0);
	std::fill(_culled.begin(), _culled.end(), 0);
	_reached_count = 0;
	_culled_count = 0;
	_flooded = false;
	_stale = false;
	_show_all = false;
	_changes.clear();
}

void MeshBlockVisibilityGrid::reframe(const Vector3i origin, const Vector3i p_size) {
	const Vector3i size(std::max(p_size.x, 0), std::max(p_size.y, 0), std::max(p_size.z, 0));
	if (origin == _origin && size == _size) {
		// Same cells: only the flood is cleared
		std::fill(_entries.begin(), _entries.end(), 0);
		std::fill(_exits.begin(), _exits.end(), 0);
		_reached_count = 0;
		_flooded = false;
		_stale = false;
		return;
	}

	const size_t volume = static_cast<size_t>(size.x) * size.y * size.z;
	StdVector<uint16_t> masks;
	StdVector<uint8_t> culled;
	masks.resize(volume, 0);
	culled.resize(volume, 0);

	unsigned int culled_count = 0;
	Vector3i rpos;
	unsigned int i = 0;
	for (rpos.z = 0; rpos.z < _size.z; ++rpos.z) {
		for (rpos.y = 0; rpos.y < _size.y; ++rpos.y) {
			for (rpos.x = 0; rpos.x < _size.x; ++rpos.x, ++i) {
				const uint16_t mask = _masks[i];
				if ((mask & PRESENT_BIT) == 0) {
					continue;
				}
				const Vector3i bpos = rpos + _origin;
				const Vector3i nrpos = bpos - origin;
				if (nrpos.x >= 0 && nrpos.y >= 0 && nrpos.z >= 0 && nrpos.x < size.x && nrpos.y < size.y &&
					nrpos.z < size.z) {
					const unsigned int ni = nrpos.x + size.x * (nrpos.y + size.y * nrpos.z);
					masks[ni] = mask;
					culled[ni] = _culled[i];
					culled_count += _culled[i];
				} else if (_culled[i] != 0) {
					// Leaves the grid: no longer culled
					_changes.push_back(bpos);
				}
			}
		}
	}

	_origin = origin;
	_size = size;
	_masks = std::move(masks);
	_culled = std::move(culled);
	_culled_count = culled_count;
	_entries.resize(volume);
	_exits.resize(volume);
	std::fill(_entries.begin(), _entries.end(), 0);
	std::fill(_exits.begin(), _exits.end(), 0);
	_reached_count = 0;
	_flooded = false;
	_stale = false;
	_show_all = false;
}

void MeshBlockVisibilityGrid::set_block(const Vector3i bpos, const uint16_t connectivity_mask, const bool culled) {
	if (!contains(bpos)) {
		return;
	}
	const unsigned int i = get_index(bpos - _origin);
	_masks[i] = PRESENT_BIT | (connectivity_mask & CONNECTIVITY_ALL);
	const uint8_t c = culled ? 1 : 0;
	_culled_count += c;
	_culled_count -= _culled[i];
	_culled[i] = c;
}

void MeshBlockVisibilityGrid::update_block(const Vector3i bpos, const uint16_t connectivity_mask) {
	if (!contains(bpos)) {
		return;
	}
	const Vector3i rpos = bpos - _origin;
	const unsigned int i = get_index(rpos);
	const uint16_t old_mask = _masks[i];
	const uint16_t new_connections = connectivity_mask & CONNECTIVITY_ALL;
	_masks[i] = PRESENT_BIT | new_connections;

	if (!_flooded) {
		return;
	}

	_queue.clear();

	if ((old_mask & PRESENT_BIT) != 0) {
		const uint16_t old_connections = old_mask & CONNECTIVITY_ALL;
		if ((_entries[i] & REACHED_BIT) == 0 || is_seed(rpos)) {
			// Not reached: its connections do not matter. Seeds are left through every face anyway.
			return;
		}
		if ((old_connections & ~new_connections) != 0) {
			_stale = true;
		}
		if ((new_connections & ~old_connections) != 0) {
			// Faces the new connections lead to from the faces it was entered through
			const uint8_t entries = _entries[i] & ALL_FACES;
			uint8_t exits = 0;
			for (uint8_t face = 0; face < CONNECTIVITY_FACE_COUNT; ++face) {
				if ((entries & (1 << face)) != 0) {
					exits |= get_exits_from_entry(new_connections, face);
				}
			}
			exits &= ~_exits[i];
			if (exits != 0) {
				_exits[i] |= exits;
				_queue.push_back({ rpos, exits });
			}
		}

	} else {
		// A new block
		if (is_seed(rpos)) {
			enter_seed(rpos, i);
			if (_show_all) {
				// The last flood had no seed and showed everything: it needs to run again
				_stale = true;
			}
		} else {
			// Entered from each reached neighbor that leaves towards it
			for (uint8_t face = 0; face < CONNECTIVITY_FACE_COUNT; ++face) {
				const Vector3i nrpos = rpos + get_face_step(face);
				if (nrpos.x < 0 || nrpos.y < 0 || nrpos.z < 0 || nrpos.x >= _size.x || nrpos.y >= _size.y ||
					nrpos.z >= _size.z) {
					continue;
				}
				const unsigned int ni = get_index(nrpos);
				const uint8_t neighbor_exit = face ^ 1;
				if ((_masks[ni] & PRESENT_BIT) != 0 && (_entries[ni] & REACHED_BIT) != 0 &&
					(_exits[ni] & (1 << neighbor_exit)) != 0 && can_exit(nrpos, neighbor_exit)) {
					enter(rpos, i, face);
				}
			}
		}
		propagate();
		// The flood reaches at least what a new flood would: if it does not reach the new block, neither would that
		if (!_show_all && (_entries[i] & REACHED_BIT) == 0) {
			set_culled(i, rpos, true);
		}
		return;
	}

	propagate();
}

void MeshBlockVisibilityGrid::remove_block(const Vector3i bpos) {
	if (!contains(bpos)) {
		return;
	}
	const unsigned int i = get_index(bpos - _origin);
	if ((_masks[i] & PRESENT_BIT) == 0) {
		return;
	}
	_masks[i] = 0;
	if ((_entries[i] & REACHED_BIT) != 0) {
		_stale = true;
		--_reached_count;
	}
	_entries[i] = 0;
	_exits[i] = 0;
	// The block is gone: nothing to show
	_culled_count -= _culled[i];
	_culled[i] = 0;
}

bool MeshBlockVisibilityGrid::is_reached(const Vector3i bpos) const {
	return contains(bpos) && (_entries[get_index(bpos - _origin)] & REACHED_BIT) != 0;
}

uint8_t MeshBlockVisibilityGrid::get_entry_faces(const Vector3i bpos) const {
	return contains(bpos) ? (_entries[get_index(bpos - _origin)] & ~REACHED_BIT) : 0;
}

bool MeshBlockVisibilityGrid::is_culled(const Vector3i bpos) const {
	return contains(bpos) && _culled[get_index(bpos - _origin)] != 0;
}

void MeshBlockVisibilityGrid::set_culled(const unsigned int index, const Vector3i rpos, const bool culled) {
	const uint8_t c = culled ? 1 : 0;
	if (_culled[index] != c) {
		_culled[index] = c;
		if (culled) {
			++_culled_count;
		} else {
			--_culled_count;
		}
		_changes.push_back(rpos + _origin);
	}
}

bool MeshBlockVisibilityGrid::can_exit(const Vector3i rpos, const uint8_t exit_face) const {
	const unsigned int axis = exit_face >> 1;
	// Only move away from the seeds
	if ((exit_face & 1) != 0) {
		return rpos[axis] >= _rseed_min[axis] && rpos[axis] + 1 < _size[axis];
	} else {
		return rpos[axis] <= _rseed_max[axis] && rpos[axis] > 0;
	}
}

void MeshBlockVisibilityGrid::enter_seed(const Vector3i rpos, const unsigned int index) {
	// The camera is inside: seeds are left through every face, and entering them again adds nothing
	if ((_entries[index] & REACHED_BIT) == 0) {
		++_reached_count;
	}
	_entries[index] = REACHED_BIT | ALL_FACES;
	const uint8_t exits = ALL_FACES & ~_exits[index];
	_exits[index] = ALL_FACES;
	if (exits != 0) {
		_queue.push_back({ rpos, exits });
	}
	set_culled(index, rpos, false);
}

void MeshBlockVisibilityGrid::enter(const Vector3i rpos, const unsigned int index, const uint8_t entry_face) {
	uint8_t &entries = _entries[index];
	if (entries == 0) {
		++_reached_count;
		set_culled(index, rpos, false);
	}
	entries |= REACHED_BIT | (1 << entry_face);

	// Faces this entry leads to, that no earlier entry already did
	uint8_t new_exits = get_exits_from_entry(_masks[index], entry_face);
	new_exits &= ~_exits[index];
	if (new_exits != 0) {
		_exits[index] |= new_exits;
		_queue.push_back({ rpos, new_exits });
	}
}

void MeshBlockVisibilityGrid::propagate() {
	// The queue is used as a FIFO by index, so it does not need to remove from the front
	for (size_t queue_index = 0; queue_index < _queue.size(); ++queue_index) {
		const QueueItem item = _queue[queue_index];

		for (uint8_t exit_face = 0; exit_face < CONNECTIVITY_FACE_COUNT; ++exit_face) {
			if ((item.exits & (1 << exit_face)) == 0 || !can_exit(item.rpos, exit_face)) {
				continue;
			}

			Vector3i npos = item.rpos;
			npos[exit_face >> 1] += (exit_face & 1) != 0 ? 1 : -1;

			const unsigned int ni = get_index(npos);
			if ((_masks[ni] & PRESENT_BIT) == 0) {
				continue;
			}
			enter(npos, ni, exit_face ^ 1);
		}
	}
	_queue.clear();
}

unsigned int MeshBlockVisibilityGrid::flood(const Vector3i seed_min, const Vector3i seed_max) {
	std::fill(_entries.begin(), _entries.end(), 0);
	std::fill(_exits.begin(), _exits.end(), 0);
	_queue.clear();
	_reached_count = 0;
	_flooded = true;
	_stale = false;

	// Seed range relative to the grid, clipped to it: seeds can be anywhere, up to the limits of integers. If no seed
	// is in the grid, the maximum is lower than the minimum on at least one axis. Clipping doesn't change where the
	// flood can go (see `can_exit`).
	const Vector3i one(1, 1, 1);
	_rseed_min = math::clamp(seed_min, _origin, _origin + _size) - _origin;
	_rseed_max = math::clamp(seed_max, _origin - one, _origin + _size - one) - _origin;

	unsigned int seed_count = 0;
	Vector3i rpos;
	for (rpos.z = _rseed_min.z; rpos.z <= _rseed_max.z; ++rpos.z) {
		for (rpos.x = _rseed_min.x; rpos.x <= _rseed_max.x; ++rpos.x) {
			for (rpos.y = _rseed_min.y; rpos.y <= _rseed_max.y; ++rpos.y) {
				const unsigned int i = get_index(rpos);
				if ((_masks[i] & PRESENT_BIT) != 0) {
					enter_seed(rpos, i);
					++seed_count;
				}
			}
		}
	}

	propagate();

	return seed_count;
}

void MeshBlockVisibilityGrid::update_culling(const bool show_all) {
	_show_all = show_all;
	Vector3i rpos;
	unsigned int i = 0;
	for (rpos.z = 0; rpos.z < _size.z; ++rpos.z) {
		for (rpos.y = 0; rpos.y < _size.y; ++rpos.y) {
			for (rpos.x = 0; rpos.x < _size.x; ++rpos.x, ++i) {
				const bool culled = !show_all && (_masks[i] & PRESENT_BIT) != 0 && (_entries[i] & REACHED_BIT) == 0;
				if (culled != (_culled[i] != 0)) {
					set_culled(i, rpos, culled);
				}
			}
		}
	}
}

} // namespace zylann::voxel
