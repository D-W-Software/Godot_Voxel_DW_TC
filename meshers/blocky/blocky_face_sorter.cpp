#include "blocky_face_sorter.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/profiling.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace zylann::voxel::blocky {

namespace {

// Units per voxel are a power of two, so that converting back to floating point is exact
constexpr unsigned int FIXED_BITS = 12;
constexpr int32_t FIXED_ONE = 1 << FIXED_BITS;
constexpr int32_t FIXED_LIMIT = FaceSorter::MAX_COORDINATE * FIXED_ONE;
constexpr int32_t FIXED_INFINITY = std::numeric_limits<int32_t>::max();

inline int32_t to_fixed(const float x) {
	const int32_t i = math::to_int32_saturated(std::floor(x * static_cast<float>(FIXED_ONE) + 0.5f));
	return math::clamp(i, -FIXED_LIMIT, FIXED_LIMIT);
}

inline float to_float(const int32_t x) {
	return static_cast<float>(x) / static_cast<float>(FIXED_ONE);
}

inline bool is_between_voxels(const int32_t x) {
	return (x & (FIXED_ONE - 1)) == 0;
}

inline int32_t get_voxel(const int32_t x) {
	return math::arithmetic_rshift(x, FIXED_BITS);
}

// Collects positions of planes along an axis, without duplicates. There can be many more duplicates than planes.
class PlaneSet {
public:
	void set_range(const int32_t p_min, const int32_t p_max) {
		_min = p_min;
		_bits.resize((p_max - p_min) / 64 + 1, 0);
	}

	inline void add(const int32_t x) {
		const uint32_t i = x - _min;
		_bits[i / 64] |= uint64_t(1) << (i % 64);
	}

	void get_sorted(StdVector<float> &out_planes) const {
		out_planes.clear();
		for (unsigned int word_index = 0; word_index < _bits.size(); ++word_index) {
			uint64_t word = _bits[word_index];
			for (int32_t x = _min + static_cast<int32_t>(word_index * 64); word != 0; ++x) {
				if ((word & 1) != 0) {
					out_planes.push_back(to_float(x));
				}
				word >>= 1;
			}
		}
	}

private:
	int32_t _min = 0;
	StdVector<uint64_t> _bits;
};

bool are_triangles_of_same_quad(Span<const Vector3f> positions, Span<const int> indices, const unsigned int i0) {
	unsigned int shared_count = 0;
	for (unsigned int i = i0; i < i0 + 3; ++i) {
		for (unsigned int j = i0 + 3; j < i0 + 6; ++j) {
			if (indices[i] == indices[j]) {
				++shared_count;
			}
		}
	}
	if (shared_count != 2) {
		return false;
	}
	const Vector3f a0 = positions[indices[i0]];
	const Vector3f a1 = positions[indices[i0 + 1]];
	const Vector3f a2 = positions[indices[i0 + 2]];
	const Vector3f b0 = positions[indices[i0 + 3]];
	const Vector3f b1 = positions[indices[i0 + 4]];
	const Vector3f b2 = positions[indices[i0 + 5]];
	return math::dot(math::cross(a1 - a0, a2 - a0), math::cross(b1 - b0, b2 - b0)) > 0.f;
}

// Assumes the face is flat along an axis
int16_t get_winding(Span<const Vector3f> positions, Span<const int> indices, const unsigned int i0) {
	const Vector3f a = positions[indices[i0]];
	const Vector3f b = positions[indices[i0 + 1]];
	const Vector3f c = positions[indices[i0 + 2]];
	const Vector3f normal = math::cross(b - a, c - a);
	// Other coordinates are nearly zero
	return normal.x + normal.y + normal.z < 0.f ? -1 : 1;
}

} // namespace

void FaceSorter::clear() {
	_sorting_needed = false;
	_parallel_axis = -1;
	for (StdVector<float> &planes : _planes) {
		planes.clear();
	}
	_indices.clear();
	_items.clear();
	_grouped_faces.clear();
	_plane_index_begins.clear();
}

void FaceSorter::set_mesh(Span<const Vector3f> positions, Span<const int> indices) {
	ZN_PROFILE_SCOPE();
	clear();

	ZN_ASSERT_RETURN(indices.size() % 3 == 0);

	static thread_local StdVector<Face> tls_faces;
	StdVector<Face> &faces = tls_faces;
	faces.clear();

	// Axes along which all faces so far are flat, and in the same plane
	FixedArray<bool, 3> all_flat;
	FixedArray<bool, 3> all_in_plane;
	fill(all_flat, true);
	fill(all_in_plane, true);

	for (unsigned int i = 0; i < indices.size();) {
		Face face;
		face.index_begin = i;
		face.index_count = 3;
		if (i + 6 <= indices.size() && are_triangles_of_same_quad(positions, indices, i)) {
			face.index_count = 6;
		}
		face.winding = get_winding(positions, indices, i);
		i += face.index_count;

		for (unsigned int j = face.index_begin; j < i; ++j) {
			const Vector3f p = positions[indices[j]];
			const FixedVector fp(to_fixed(p.x), to_fixed(p.y), to_fixed(p.z));
			if (j == face.index_begin) {
				face.bounds = { fp, fp };
			} else {
				face.bounds.min = math::min(face.bounds.min, fp);
				face.bounds.max = math::max(face.bounds.max, fp);
			}
		}
		faces.push_back(face);

		for (unsigned int axis = 0; axis < 3; ++axis) {
			all_flat[axis] = all_flat[axis] && face.bounds.min[axis] == face.bounds.max[axis];
			all_in_plane[axis] =
					all_in_plane[axis] && all_flat[axis] && face.bounds.min[axis] == faces[0].bounds.min[axis];
		}
	}

	if (faces.size() <= 1 || all_in_plane[0] || all_in_plane[1] || all_in_plane[2]) {
		return;
	}

	_sorting_needed = true;
	_indices.reserve(indices.size());

	for (unsigned int axis = 0; axis < 3; ++axis) {
		if (all_flat[axis]) {
			set_parallel_faces(to_span(faces), axis, indices);
			return;
		}
	}
	set_faces(to_span(faces), indices);
}

uint32_t FaceSorter::append_indices(const Face &face, Span<const int> indices) {
	const uint32_t begin = _indices.size();
	for (unsigned int i = 0; i < face.index_count; ++i) {
		_indices.push_back(indices[face.index_begin + i]);
	}
	return begin;
}

void FaceSorter::set_parallel_faces(Span<const Face> faces, const unsigned int axis, Span<const int> indices) {
	_parallel_axis = axis;

	StdVector<uint32_t> order;
	order.resize(faces.size());
	for (unsigned int i = 0; i < order.size(); ++i) {
		order[i] = i;
	}
	// Stable, so that faces drawn over others in the same plane remain so
	std::stable_sort(order.begin(), order.end(), [faces, axis](const uint32_t a, const uint32_t b) {
		return faces[a].bounds.min[axis] < faces[b].bounds.min[axis];
	});

	StdVector<float> &planes = _planes[axis];
	for (const uint32_t face_index : order) {
		const Face &face = faces[face_index];
		const float plane = to_float(face.bounds.min[axis]);
		if (planes.size() == 0 || planes.back() != plane) {
			planes.push_back(plane);
			_plane_index_begins.push_back(_indices.size());
		}
		append_indices(face, indices);
	}
	_plane_index_begins.push_back(_indices.size());
}

void FaceSorter::set_faces(Span<const Face> faces, Span<const int> indices) {
	FixedBox bounds = faces[0].bounds;
	for (const Face &face : faces) {
		bounds.min = math::min(bounds.min, face.bounds.min);
		bounds.max = math::max(bounds.max, face.bounds.max);
	}
	FixedArray<PlaneSet, 3> plane_sets;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		// One more voxel on each side, because the planes include the sides of voxels
		plane_sets[axis].set_range(
				(get_voxel(bounds.min[axis]) - 1) * FIXED_ONE, (get_voxel(bounds.max[axis]) + 1) * FIXED_ONE
		);
	}

	struct InnerFace {
		FixedVector voxel;
		uint32_t face_index;

		bool operator<(const InnerFace &other) const {
			return voxel < other.voxel;
		}
	};

	StdVector<InnerFace> inner_faces;
	_items.reserve(faces.size());

	// Faces between voxels. They keep the order they have in the mesh, so that faces drawn over others in the same
	// plane remain so.
	for (unsigned int face_index = 0; face_index < faces.size(); ++face_index) {
		const Face &face = faces[face_index];
		FixedVector voxel;
		int side_axis = -1;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			const int32_t min = face.bounds.min[axis];
			const int32_t max = face.bounds.max[axis];
			voxel[axis] = get_voxel(math::arithmetic_rshift(min + max, 1));
			if (side_axis == -1 && min == max && is_between_voxels(min)) {
				side_axis = axis;
			}
		}

		Item item;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			const int32_t voxel_begin = voxel[axis] * FIXED_ONE;
			plane_sets[axis].add(voxel_begin);
			if (static_cast<int>(axis) == side_axis) {
				item.position[axis] = voxel[axis] * 2;
			} else {
				item.position[axis] = voxel[axis] * 2 + 1;
				plane_sets[axis].add(voxel_begin + FIXED_ONE);
			}
		}

		if (side_axis == -1) {
			inner_faces.push_back({ voxel, face_index });
			continue;
		}
		item.index_count = face.index_count;
		item.begin = append_indices(face, indices);
		item.group_size = 0;
		_items.push_back(item);
	}

	// Faces inside voxels. The mesher usually outputs them in order.
	if (!std::is_sorted(inner_faces.begin(), inner_faces.end())) {
		std::stable_sort(inner_faces.begin(), inner_faces.end());
	}

	for (unsigned int begin = 0; begin < inner_faces.size();) {
		const FixedVector voxel = inner_faces[begin].voxel;
		unsigned int end = begin + 1;
		while (end < inner_faces.size() && inner_faces[end].voxel == voxel) {
			++end;
		}

		Item item;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			item.position[axis] = voxel[axis] * 2 + 1;
		}

		if (end - begin == 1) {
			const Face &face = faces[inner_faces[begin].face_index];
			item.index_count = face.index_count;
			item.begin = append_indices(face, indices);
			item.group_size = 0;

		} else {
			item.index_count = 0;
			item.begin = _grouped_faces.size();
			item.group_size = end - begin;

			for (unsigned int i = begin; i < end; ++i) {
				Face face = faces[inner_faces[i].face_index];
				face.index_begin = append_indices(face, indices);
				_grouped_faces.push_back(face);
				for (unsigned int axis = 0; axis < 3; ++axis) {
					plane_sets[axis].add(face.bounds.min[axis]);
					plane_sets[axis].add(face.bounds.max[axis]);
				}
			}
		}

		_items.push_back(item);
		begin = end;
	}

	for (unsigned int axis = 0; axis < 3; ++axis) {
		plane_sets[axis].get_sorted(_planes[axis]);
	}
}

Box3f FaceSorter::get_valid_box(const Vector3f camera_position) const {
	Box3f box;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const StdVector<float> &planes = _planes[axis];
		const StdVector<float>::const_iterator next =
				std::upper_bound(planes.begin(), planes.end(), camera_position[axis]);
		box.min[axis] = next == planes.begin() ? -std::numeric_limits<float>::infinity() : *(next - 1);
		box.max[axis] = next == planes.end() ? std::numeric_limits<float>::infinity() : *next;
	}
	return box;
}

FaceSorter::FixedBox FaceSorter::get_fixed_valid_box(const Vector3f camera_position) const {
	const Box3f box = get_valid_box(camera_position);
	FixedBox fixed_box;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		// Planes were converted from fixed-point numbers, so converting them back is exact
		fixed_box.min[axis] =
				std::isinf(box.min[axis]) ? -FIXED_INFINITY : static_cast<int32_t>(box.min[axis] * FIXED_ONE);
		fixed_box.max[axis] =
				std::isinf(box.max[axis]) ? FIXED_INFINITY : static_cast<int32_t>(box.max[axis] * FIXED_ONE);
	}
	return fixed_box;
}

Box3f FaceSorter::sort(const Vector3f camera_position, StdVector<int> &out_indices) const {
	ZN_PROFILE_SCOPE();

	const Box3f valid_box = get_valid_box(camera_position);
	if (!_sorting_needed) {
		return valid_box;
	}

	out_indices.clear();
	out_indices.reserve(_indices.size());

	const FixedBox fixed_valid_box = get_fixed_valid_box(camera_position);

	if (_parallel_axis != -1) {
		sort_parallel_faces(fixed_valid_box, out_indices);
		return valid_box;
	}

	// Any voxel inside the box gives a right order. Always use the same, so the result only depends on the box.
	// There are always planes on the sides of voxels at both ends.
	FixedArray<int32_t, 3> camera;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const int32_t min = fixed_valid_box.min[axis];
		const int32_t voxel = min != -FIXED_INFINITY ? get_voxel(min) : get_voxel(fixed_valid_box.max[axis]) - 1;
		camera[axis] = voxel * 2 + 1;
	}

	// Counting sort from far to near

	static thread_local StdVector<uint16_t> tls_distances;
	static thread_local StdVector<uint32_t> tls_offsets;
	static thread_local StdVector<uint32_t> tls_order;
	StdVector<uint16_t> &distances = tls_distances;
	StdVector<uint32_t> &offsets = tls_offsets;
	StdVector<uint32_t> &order = tls_order;

	distances.clear();
	distances.reserve(_items.size());
	unsigned int max_distance = 0;
	for (const Item &item : _items) {
		const unsigned int distance = math::abs(item.position[0] - camera[0]) +
				math::abs(item.position[1] - camera[1]) + math::abs(item.position[2] - camera[2]);
		distances.push_back(distance);
		max_distance = math::max(max_distance, distance);
	}

	// Where items at each distance begin, the furthest being first
	offsets.clear();
	offsets.resize(max_distance + 1, 0);
	for (const uint16_t distance : distances) {
		++offsets[distance];
	}
	uint32_t offset = 0;
	for (unsigned int i = offsets.size(); i-- > 0;) {
		const uint32_t count = offsets[i];
		offsets[i] = offset;
		offset += count;
	}

	order.resize(_items.size());
	for (unsigned int i = 0; i < _items.size(); ++i) {
		order[offsets[distances[i]]++] = i;
	}

	for (const uint32_t item_index : order) {
		const Item &item = _items[item_index];
		if (item.index_count == 0) {
			sort_group(to_span(_grouped_faces).sub(item.begin, item.group_size), fixed_valid_box, out_indices);
		} else {
			for (unsigned int i = 0; i < item.index_count; ++i) {
				out_indices.push_back(_indices[item.begin + i]);
			}
		}
	}

	return valid_box;
}

void FaceSorter::sort_parallel_faces(const FixedBox &valid_box, StdVector<int> &out_indices) const {
	const StdVector<float> &planes = _planes[_parallel_axis];
	const int32_t camera_min = valid_box.min[_parallel_axis];

	const auto append_plane = [this, &out_indices](const unsigned int plane_index) {
		for (uint32_t i = _plane_index_begins[plane_index]; i < _plane_index_begins[plane_index + 1]; ++i) {
			out_indices.push_back(_indices[i]);
		}
	};

	// Faces on one side of the camera never cover those on the other side
	unsigned int plane_index = 0;
	for (; plane_index < planes.size() && static_cast<int32_t>(planes[plane_index] * FIXED_ONE) <= camera_min;
		 ++plane_index) {
		append_plane(plane_index);
	}
	for (unsigned int i = planes.size(); i-- > plane_index;) {
		append_plane(i);
	}
}

void FaceSorter::sort_group(Span<const Face> faces, const FixedBox &valid_box, StdVector<int> &out_indices) const {
	// Tells if `a` can cover a part of `b` for a camera inside the box. It can't if a plane between them has the camera
	// on the side of `b`. Never true both ways, unless the bounds of the faces overlap.
	const auto can_cover = [&valid_box](const FixedBox &a, const FixedBox &b) {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			if ((a.max[axis] <= b.min[axis] && valid_box.min[axis] >= a.max[axis]) ||
				(a.min[axis] >= b.max[axis] && valid_box.max[axis] <= a.min[axis])) {
				return false;
			}
		}
		return true;
	};

	// Tells if `a` is drawn over `b` in the same plane, like an overlay. As usual, what comes last in the mesh is on
	// top. If overlays are within the face they are drawn over, this never contradicts `can_cover`: what can cover an
	// overlay can also cover the face below it, and what an overlay can cover, the face below it can cover too.
	const auto is_overlay = [&faces](const uint32_t a_index, const uint32_t b_index) {
		const Face &a = faces[a_index];
		const Face &b = faces[b_index];
		if (a_index <= b_index || a.winding != b.winding) {
			return false;
		}
		unsigned int same_plane_count = 0;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			const int32_t min = math::max(a.bounds.min[axis], b.bounds.min[axis]);
			const int32_t max = math::min(a.bounds.max[axis], b.bounds.max[axis]);
			if (min < max) {
				continue;
			}
			if (a.bounds.min[axis] != a.bounds.max[axis] || b.bounds.min[axis] != b.bounds.max[axis] || min != max) {
				return false;
			}
			++same_plane_count;
		}
		return same_plane_count == 1;
	};

	const auto must_be_after = [&faces, &can_cover, &is_overlay](const uint32_t a_index, const uint32_t b_index) {
		return can_cover(faces[a_index].bounds, faces[b_index].bounds) || is_overlay(a_index, b_index);
	};

	struct Candidate {
		uint32_t face_index;
		// How many of the remaining faces must be drawn before this one
		uint32_t blocking_count;
	};
	static thread_local StdVector<Candidate> tls_candidates;
	StdVector<Candidate> &candidates = tls_candidates;
	candidates.clear();

	for (unsigned int i = 0; i < faces.size(); ++i) {
		uint32_t blocking_count = 0;
		for (unsigned int j = 0; j < faces.size(); ++j) {
			if (i != j && must_be_after(i, j)) {
				++blocking_count;
			}
		}
		candidates.push_back({ i, blocking_count });
	}

	while (candidates.size() > 0) {
		// Draw a face that none of the remaining ones must be drawn before. If there is none, no order is right (or it
		// can't be known from bounds), so take the one with the fewest.
		unsigned int best = 0;
		for (unsigned int i = 1; i < candidates.size() && candidates[best].blocking_count > 0; ++i) {
			if (candidates[i].blocking_count < candidates[best].blocking_count) {
				best = i;
			}
		}

		const uint32_t face_index = candidates[best].face_index;
		const Face &face = faces[face_index];
		for (unsigned int i = 0; i < face.index_count; ++i) {
			out_indices.push_back(_indices[face.index_begin + i]);
		}

		// Preserves the order of the others
		candidates.erase(candidates.begin() + best);
		for (Candidate &candidate : candidates) {
			if (must_be_after(candidate.face_index, face_index)) {
				--candidate.blocking_count;
			}
		}
	}
}

} // namespace zylann::voxel::blocky
