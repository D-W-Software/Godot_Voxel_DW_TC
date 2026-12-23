#ifndef VOXEL_BLOCKY_TANGENTS_H
#define VOXEL_BLOCKY_TANGENTS_H

#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/vector2f.h"
#include "../../util/math/vector3f.h"

namespace zylann::voxel::blocky {

// Tangents have 4 components, using the same convention as Godot: the direction of U, and the sign to apply to
// `cross(normal, tangent)` to obtain the direction opposite to V.

// Generates one tangent per vertex based on UVs, averaged over the triangles sharing the vertex. They are normalized
// and orthogonal to the normal. Vertices only used by triangles without UV area get an arbitrary direction.
void generate_tangents_from_uvs(
		Span<const Vector3f> positions,
		Span<const Vector3f> normals,
		Span<const Vector2f> uvs,
		Span<const int> indices,
		StdVector<float> &out_tangents
);

// Appends arbitrary tangents until there is one per normal. Vertices of models without tangents (such as fluids) can
// be in the same surface as others having them, but Godot needs either all or none of the vertices to have tangents.
void append_missing_tangents(StdVector<float> &tangents, Span<const Vector3f> normals);

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_TANGENTS_H
