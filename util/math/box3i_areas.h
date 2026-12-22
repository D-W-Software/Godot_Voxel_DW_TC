#ifndef ZN_BOX3I_AREAS_H
#define ZN_BOX3I_AREAS_H

#include "../containers/std_vector.h"
#include "../godot/core/aabb.h"
#include "box3i.h"
#include "funcs.h"
#include <algorithm>

// Helpers for boxes which can be huge, usually because they come from scripts.

namespace zylann {

// Converts to a box starting at the floored position, with the floored size. Numbers too large for the box are clamped,
// see `Box3i::from_min_max_clamped`. NaN becomes 0, but an area going from minus infinity to infinity covers
// everything.
inline Box3i aabb_to_box3i_clamped(const AABB &aabb) {
	Vector3i min_pos;
	Vector3i max_pos;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		// Doubles, so that the end is exact
		const double begin = Math::floor(static_cast<double>(aabb.position[axis]));
		const double length = Math::floor(static_cast<double>(aabb.size[axis]));
		if (math::is_nan(begin) || math::is_nan(length)) {
			min_pos[axis] = math::to_int32_saturated(begin);
			max_pos[axis] = min_pos[axis];
			continue;
		}
		const double end = begin + length;
		min_pos[axis] = math::to_int32_saturated(begin);
		// The end is NaN when adding infinity to minus infinity
		max_pos[axis] = math::is_nan(end) ? Box3i::MAX_CLAMPED_COORDINATE : math::to_int32_saturated(end);
	}
	return Box3i::from_min_max_clamped(min_pos, max_pos);
}

// Tells if the box has more cells than the given count, without overflowing.
inline bool has_more_cells_than(const Box3i &box, const uint64_t count) {
	if (box.is_empty()) {
		return false;
	}
	const uint64_t area = static_cast<uint64_t>(box.size.x) * static_cast<uint64_t>(box.size.y);
	return area > count / static_cast<uint64_t>(box.size.z);
}

// Calls `action(Vector3i)` for every cell of the box that is a key of the map, in ZYX order.
// The time it takes is limited by the size of the map, no matter how large the box is.
// The action may remove keys of the map. Keys removed before they are reached are skipped.
template <typename Map_T, typename Action_T>
void for_each_key_in_box(const Map_T &map, const Box3i &box, Action_T action) {
	if (!has_more_cells_than(box, map.size())) {
		box.for_each_cell([&map, &action](const Vector3i pos) {
			if (map.find(pos) != map.end()) {
				action(pos);
			}
		});
		return;
	}

	StdVector<Vector3i> positions;
	for (typename Map_T::const_iterator it = map.begin(); it != map.end(); ++it) {
		if (box.contains(it->first)) {
			positions.push_back(it->first);
		}
	}
	std::sort(positions.begin(), positions.end(), [](const Vector3i &a, const Vector3i &b) {
		if (a.z != b.z) {
			return a.z < b.z;
		}
		if (a.y != b.y) {
			return a.y < b.y;
		}
		return a.x < b.x;
	});
	for (const Vector3i &pos : positions) {
		// Previous actions could have removed it
		if (map.find(pos) != map.end()) {
			action(pos);
		}
	}
}

} // namespace zylann

#endif // ZN_BOX3I_AREAS_H
