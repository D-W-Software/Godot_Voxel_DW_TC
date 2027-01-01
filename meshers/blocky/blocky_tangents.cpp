#include "blocky_tangents.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"

namespace zylann::voxel::blocky {

namespace {

// Gets a tangent for vertices where UVs don't give any. With normals along an axis, it is the same as sides of cubes.
Vector3f get_default_tangent(const Vector3f normal) {
	const Vector3f reference =
			math::abs(normal.y) > 0.9f * math::length(normal) ? Vector3f(0.f, 0.f, 1.f) : Vector3f(0.f, 1.f, 0.f);
	const Vector3f tangent = math::normalized(math::cross(reference, normal));
	// The normal can be zero or invalid
	return math::length_squared(tangent) > 0.f ? tangent : Vector3f(1.f, 0.f, 0.f);
}

} // namespace

void generate_tangents_from_uvs(
		Span<const Vector3f> positions,
		Span<const Vector3f> normals,
		Span<const Vector2f> uvs,
		Span<const int> indices,
		StdVector<float> &out_tangents
) {
	const unsigned int vertex_count = positions.size();
	ZN_ASSERT_RETURN(normals.size() == vertex_count);
	ZN_ASSERT_RETURN(uvs.size() == vertex_count);
	ZN_ASSERT_RETURN(indices.size() % 3 == 0);

	// Sums of the directions in which U and V increase
	StdVector<Vector3f> u_directions;
	StdVector<Vector3f> v_directions;
	u_directions.resize(vertex_count);
	v_directions.resize(vertex_count);

	for (unsigned int i = 0; i < indices.size(); i += 3) {
		const int i0 = indices[i];
		const int i1 = indices[i + 1];
		const int i2 = indices[i + 2];

		const Vector2f delta_uv1 = uvs[i1] - uvs[i0];
		const Vector2f delta_uv2 = uvs[i2] - uvs[i0];
		const float area = math::cross(delta_uv1, delta_uv2);
		// Relative to the size of the triangle, because UVs can be in a small part of a texture.
		// Written so that NaN is skipped too.
		const float min_area = 0.0001f * math::length(delta_uv1) * math::length(delta_uv2);
		if (!(math::abs(area) > min_area)) {
			continue;
		}

		const Vector3f delta_pos1 = positions[i1] - positions[i0];
		const Vector3f delta_pos2 = positions[i2] - positions[i0];
		// Normalized, so only the sign of the area matters
		const float s = math::sign_nonzero(area);
		const Vector3f u_direction = math::normalized((delta_pos1 * delta_uv2.y - delta_pos2 * delta_uv1.y) * s);
		const Vector3f v_direction = math::normalized((delta_pos2 * delta_uv1.x - delta_pos1 * delta_uv2.x) * s);

		for (unsigned int j = 0; j < 3; ++j) {
			const int vertex_index = indices[i + j];
			u_directions[vertex_index] += u_direction;
			v_directions[vertex_index] += v_direction;
		}
	}

	out_tangents.resize(vertex_count * 4);

	for (unsigned int i = 0; i < vertex_count; ++i) {
		const Vector3f normal = math::normalized(normals[i]);
		Vector3f tangent = u_directions[i] - normal * math::dot(normal, u_directions[i]);
		float bitangent_sign = 1.f;

		// Directions can cancel each other, or be along the normal
		if (math::length_squared(tangent) > 0.0001f) {
			tangent = math::normalized(tangent);
			if (math::dot(math::cross(normal, tangent), v_directions[i]) > 0.f) {
				bitangent_sign = -1.f;
			}
		} else {
			tangent = get_default_tangent(normal);
		}

		out_tangents[i * 4] = tangent.x;
		out_tangents[i * 4 + 1] = tangent.y;
		out_tangents[i * 4 + 2] = tangent.z;
		out_tangents[i * 4 + 3] = bitangent_sign;
	}
}

void append_missing_tangents(StdVector<float> &tangents, Span<const Vector3f> normals) {
	for (unsigned int i = tangents.size() / 4; i < normals.size(); ++i) {
		const Vector3f tangent = get_default_tangent(normals[i]);
		tangents.push_back(tangent.x);
		tangents.push_back(tangent.y);
		tangents.push_back(tangent.z);
		tangents.push_back(1.f);
	}
}

} // namespace zylann::voxel::blocky
