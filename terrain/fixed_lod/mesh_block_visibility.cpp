#include "mesh_block_visibility.h"
#include "../../meshers/blocky/blocky_connectivity.h"
#include <algorithm>

namespace zylann::voxel {

using namespace blocky;

void MeshBlockVisibilityGrid::reset(const Vector3i origin, const Vector3i size) {
	_origin = origin;
	_size = Vector3i(std::max(size.x, 0), std::max(size.y, 0), std::max(size.z, 0));
	const size_t volume = static_cast<size_t>(_size.x) * _size.y * _size.z;
	_masks.resize(volume);
	_entries.resize(volume);
	_exits.resize(volume);
	std::fill(_masks.begin(), _masks.end(), 0);
	std::fill(_entries.begin(), _entries.end(), 0);
	std::fill(_exits.begin(), _exits.end(), 0);
	_reached_count = 0;
}

void MeshBlockVisibilityGrid::set_block(const Vector3i bpos, const uint16_t connectivity_mask) {
	if (contains(bpos)) {
		_masks[get_index(bpos - _origin)] = PRESENT_BIT | (connectivity_mask & CONNECTIVITY_ALL);
	}
}

bool MeshBlockVisibilityGrid::is_reached(const Vector3i bpos) const {
	return contains(bpos) && (_entries[get_index(bpos - _origin)] & REACHED_BIT) != 0;
}

uint8_t MeshBlockVisibilityGrid::get_entry_faces(const Vector3i bpos) const {
	return contains(bpos) ? (_entries[get_index(bpos - _origin)] & ~REACHED_BIT) : 0;
}

unsigned int MeshBlockVisibilityGrid::flood(const Vector3i seed_min, const Vector3i seed_max) {
	static constexpr uint8_t ALL_FACES = 0b111111;

	std::fill(_entries.begin(), _entries.end(), 0);
	std::fill(_exits.begin(), _exits.end(), 0);
	_queue.clear();
	_reached_count = 0;

	// Seed range relative to the grid
	const Vector3i rseed_min = seed_min - _origin;
	const Vector3i rseed_max = seed_max - _origin;

	unsigned int seed_count = 0;
	Vector3i pos;
	for (pos.z = seed_min.z; pos.z <= seed_max.z; ++pos.z) {
		for (pos.x = seed_min.x; pos.x <= seed_max.x; ++pos.x) {
			for (pos.y = seed_min.y; pos.y <= seed_max.y; ++pos.y) {
				if (!contains(pos)) {
					continue;
				}
				const Vector3i rpos = pos - _origin;
				const unsigned int i = get_index(rpos);
				if ((_masks[i] & PRESENT_BIT) != 0) {
					// The camera is inside: seeds are left through every face, and entering them again adds nothing
					_entries[i] = REACHED_BIT | ALL_FACES;
					_exits[i] = ALL_FACES;
					_queue.push_back({ rpos, ALL_FACES });
					++seed_count;
					++_reached_count;
				}
			}
		}
	}

	// The queue is used as a FIFO by index, so it does not need to remove from the front
	for (size_t queue_index = 0; queue_index < _queue.size(); ++queue_index) {
		const QueueItem item = _queue[queue_index];

		for (uint8_t exit_face = 0; exit_face < CONNECTIVITY_FACE_COUNT; ++exit_face) {
			if ((item.exits & (1 << exit_face)) == 0) {
				continue;
			}

			const unsigned int axis = exit_face >> 1;
			const bool positive = (exit_face & 1) != 0;
			// Only move away from the seeds
			if (positive) {
				if (item.rpos[axis] < rseed_min[axis] || item.rpos[axis] + 1 >= _size[axis]) {
					continue;
				}
			} else {
				if (item.rpos[axis] > rseed_max[axis] || item.rpos[axis] == 0) {
					continue;
				}
			}

			Vector3i npos = item.rpos;
			npos[axis] += positive ? 1 : -1;

			const unsigned int ni = get_index(npos);
			const uint16_t neighbor_mask = _masks[ni];
			if ((neighbor_mask & PRESENT_BIT) == 0) {
				continue;
			}

			const uint8_t entry_face = exit_face ^ 1;
			uint8_t &entries = _entries[ni];
			if (entries == 0) {
				++_reached_count;
			}
			entries |= REACHED_BIT | (1 << entry_face);

			// Faces this entry leads to, that no earlier entry already did
			uint8_t new_exits = 0;
			for (uint8_t face = 0; face < CONNECTIVITY_FACE_COUNT; ++face) {
				if (face != entry_face && are_faces_connected(neighbor_mask, entry_face, face)) {
					new_exits |= 1 << face;
				}
			}
			new_exits &= ~_exits[ni];
			if (new_exits != 0) {
				_exits[ni] |= new_exits;
				_queue.push_back({ npos, new_exits });
			}
		}
	}

	return seed_count;
}

} // namespace zylann::voxel
