#ifndef VOXEL_BLOCKY_FACE_SORTER_H
#define VOXEL_BLOCKY_FACE_SORTER_H

#include "../../util/containers/fixed_array.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/box3f.h"
#include "../../util/math/vector3f.h"
#include "../../util/math/vector3t.h"
#include <cstdint>

namespace zylann::voxel::blocky {

// Orders the faces of a transparent surface of a blocky mesh from far to near, so that what is behind is drawn first.
//
// Distances to the centers of faces are not used, because they give wrong orders: the center of a face can be nearer
// than the center of another face that covers it. Instead, faces are ordered by the voxels they are in:
//
// - A line of sight goes from voxel to voxel, and each step takes it one voxel further from the voxel of the camera in
//   Manhattan distance. So it meets voxels, and the faces between voxels, in increasing Manhattan distance, and things
//   at the same distance never cover each other.
// - Faces inside the same voxel (models that are not full cubes) are compared with each other, using their bounds.
// - If all faces are flat and look along the same axis, only their positions on that axis matter.
//
// None of this depends on where exactly the camera is, only on which side of some axis-aligned planes it is. An order
// therefore remains right until the camera crosses one of them.
//
// This is exact for flat axis-aligned faces that do not extend beyond one voxel, whether back faces are culled or not,
// if those inside the same voxel can be separated from each other by successive axis-aligned cuts that don't go through
// any of them. This is the case of common models: boxes, panes, posts, stairs, boxes inside boxes. Limits:
//
// - Faces inside a voxel that can't be separated that way may overlap in a cycle. Then some may be in the wrong order.
//   There can also be a right order that is not found, because the comparison doesn't know if faces really overlap as
//   seen from the camera, only that they might from somewhere between the same planes.
// - Faces larger than a voxel, or sticking out of it, are treated as if they were in the voxel of their center.
//   (This does not matter if all faces look along the same axis.)
// - Faces that are not axis-aligned are right relative to everything outside of their voxel. Inside of it, they are
//   compared using their bounding boxes. That says nothing about faces crossing each other, such as crossed quads,
//   which no order can draw right.
// - Faces drawn over others in the same plane remain so. Inside a voxel, this requires the same winding.
// - Every face inside a voxel is compared with all others in that voxel. This gets slow with detailed models: see
//   `test_blocky_face_sorter_bench`.
// - The two triangles of a quad that is not flat (the top of a flowing fluid) keep their order. One can only cover the
//   other when one of them is seen from behind.
// - Voxels have a size of 1, and positions must be between -MAX_COORDINATE and MAX_COORDINATE.
class FaceSorter {
public:
	static constexpr int MAX_COORDINATE = 1024;

	// Analyzes a surface, to be called once after meshing. Two consecutive triangles sharing an edge, and looking
	// towards similar directions, are one face: they are always kept next to each other.
	void set_mesh(Span<const Vector3f> positions, Span<const int> indices);

	void clear();

	// False if any order is right: there is no face, only one, or they are all in the same plane. No planes are
	// reported then, and nothing is stored.
	bool is_sorting_needed() const {
		return _sorting_needed;
	}

	// Positions of the planes perpendicular to the given axis at which the order can change, in increasing order.
	Span<const float> get_planes(const unsigned int axis) const {
		return to_span(_planes[axis]);
	}

	// Gets the space between planes containing the camera, infinite in directions where there are no more planes.
	// The order obtained for a camera is right for all others in the same box, borders included.
	Box3f get_valid_box(const Vector3f camera_position) const;

	// Gets the indices of the mesh in the order they should be drawn for a camera position in the space of the mesh.
	// The result is the same for all positions inside the returned box (see `get_valid_box`).
	// Does nothing if sorting is not needed. Can be called from multiple threads.
	Box3f sort(const Vector3f camera_position, StdVector<int> &out_indices) const;

private:
	// Coordinates are converted to fixed-point, so rounding errors don't matter when comparing them
	typedef Vector3T<int32_t> FixedVector;

	struct FixedBox {
		FixedVector min;
		FixedVector max;
	};

	struct Face {
		FixedBox bounds;
		uint32_t index_begin;
		uint16_t index_count;
		// Side to which the face looks if it is flat along an axis: 1 or -1. Only tells apart both sides.
		int16_t winding;
	};

	// A face, or a group of faces inside the same voxel
	struct Item {
		// In half voxels: odd at the center of voxels, even between them
		FixedArray<int16_t, 3> position;
		// Zero if this is a group
		uint16_t index_count;
		// Index of the first index if this is a face, of the first element of `_grouped_faces` if this is a group
		uint32_t begin;
		uint32_t group_size;
	};

	void set_parallel_faces(Span<const Face> faces, const unsigned int axis, Span<const int> indices);
	void set_faces(Span<const Face> faces, Span<const int> indices);
	uint32_t append_indices(const Face &face, Span<const int> indices);
	FixedBox get_fixed_valid_box(const Vector3f camera_position) const;
	void sort_parallel_faces(const FixedBox &valid_box, StdVector<int> &out_indices) const;
	void sort_group(Span<const Face> faces, const FixedBox &valid_box, StdVector<int> &out_indices) const;

	bool _sorting_needed = false;
	// If all faces look along the same axis, that axis, otherwise -1.
	int8_t _parallel_axis = -1;
	FixedArray<StdVector<float>, 3> _planes;
	StdVector<int> _indices;
	// Not used with parallel faces
	StdVector<Item> _items;
	StdVector<Face> _grouped_faces;
	// Only used with parallel faces: where the indices of each plane begin. They are sorted by plane.
	StdVector<uint32_t> _plane_index_begins;
};

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_FACE_SORTER_H
