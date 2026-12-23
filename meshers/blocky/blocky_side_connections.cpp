#include "blocky_side_connections.h"
#include "../../util/math/funcs.h"
#include "../../util/profiling.h"

namespace zylann::voxel::blocky {

namespace {

// Less than the smallest step of cube heights in the inspector (0.001), so any cube lower than one voxel is told apart.
constexpr float POSITION_TOLERANCE = 0.0005f;
// Relative to the size of the side in UV space, because tiles can be very small in large atlases.
constexpr float RELATIVE_UV_TOLERANCE = 0.01f;

Cube::Side get_side_from_axis(const unsigned int axis, const bool positive) {
	Vector3i dir;
	dir[axis] = positive ? 1 : -1;
	return Cube::dir_to_side(dir);
}

// Returns false if the side is not a single quad covering the whole face with UVs aligned to the axes of the face.
bool find_side_uv_directions(
		const BakedModel::SideSurface &surface,
		const Cube::Side side,
		BakedModel::SideUVDirections &out_directions
) {
	if (surface.positions.size() != 4 || surface.uvs.size() != 4 || surface.indices.size() != 6) {
		return false;
	}

	const Vector3i normal = Cube::g_side_normals[side];
	const unsigned int normal_axis = normal.x != 0 ? 0 : (normal.y != 0 ? 1 : 2);
	// Axes of the face
	const unsigned int s_axis = (normal_axis + 1) % 3;
	const unsigned int t_axis = (normal_axis + 2) % 3;
	const float face_position = normal[normal_axis] > 0 ? 1.f : 0.f;

	// Corners of the face are indexed with two bits: the position along S, then the position along T.
	// So corners `c` and `c ^ 3` are opposite.
	FixedArray<unsigned int, 4> vertex_corners;
	FixedArray<Vector2f, 4> corner_uvs;
	unsigned int found_corners_mask = 0;

	for (unsigned int vertex_index = 0; vertex_index < 4; ++vertex_index) {
		const Vector3f position = surface.positions[vertex_index];
		if (Math::abs(position[normal_axis] - face_position) > POSITION_TOLERANCE) {
			return false;
		}
		const float s = position[s_axis] > 0.5f ? 1.f : 0.f;
		const float t = position[t_axis] > 0.5f ? 1.f : 0.f;
		if (Math::abs(position[s_axis] - s) > POSITION_TOLERANCE ||
			Math::abs(position[t_axis] - t) > POSITION_TOLERANCE) {
			return false;
		}
		const unsigned int corner = (s > 0.f ? 1 : 0) | (t > 0.f ? 2 : 0);
		vertex_corners[vertex_index] = corner;
		corner_uvs[corner] = surface.uvs[vertex_index];
		found_corners_mask |= (1 << corner);
	}

	if (found_corners_mask != 0b1111) {
		return false;
	}

	// The two triangles cover the face if each one leaves out one corner, and these corners are opposite.
	FixedArray<unsigned int, 2> left_out_corners;
	for (unsigned int triangle_index = 0; triangle_index < 2; ++triangle_index) {
		const unsigned int c0 = vertex_corners[surface.indices[triangle_index * 3]];
		const unsigned int c1 = vertex_corners[surface.indices[triangle_index * 3 + 1]];
		const unsigned int c2 = vertex_corners[surface.indices[triangle_index * 3 + 2]];
		if (c0 == c1 || c1 == c2 || c2 == c0) {
			return false;
		}
		// All four corners XORed together give 0, so three of them give the fourth
		left_out_corners[triangle_index] = c0 ^ c1 ^ c2;
	}
	if ((left_out_corners[0] ^ left_out_corners[1]) != 3) {
		return false;
	}

	const Vector2f uv_change_s = corner_uvs[1] - corner_uvs[0];
	const Vector2f uv_change_t = corner_uvs[2] - corner_uvs[0];
	const Vector2f uv_error = corner_uvs[3] - (corner_uvs[0] + uv_change_s + uv_change_t);

	const bool u_follows_s = Math::abs(uv_change_s.x) > Math::abs(uv_change_s.y);
	const float u_change = u_follows_s ? uv_change_s.x : uv_change_t.x;
	const float v_change = u_follows_s ? uv_change_t.y : uv_change_s.y;
	// These must be zero if UVs are aligned with the face
	const float u_skew = u_follows_s ? uv_change_t.x : uv_change_s.x;
	const float v_skew = u_follows_s ? uv_change_s.y : uv_change_t.y;

	const float min_change = math::min(Math::abs(u_change), Math::abs(v_change));
	if (min_change <= 0.f) {
		return false;
	}
	const float uv_tolerance = min_change * RELATIVE_UV_TOLERANCE;
	if (Math::abs(u_skew) > uv_tolerance || Math::abs(v_skew) > uv_tolerance || Math::abs(uv_error.x) > uv_tolerance ||
		Math::abs(uv_error.y) > uv_tolerance) {
		return false;
	}

	out_directions.right = get_side_from_axis(u_follows_s ? s_axis : t_axis, u_change > 0.f);
	// V goes down in textures
	out_directions.up = get_side_from_axis(u_follows_s ? t_axis : s_axis, v_change < 0.f);
	return true;
}

// All surfaces having geometry on the side must be quads `find_side_uv_directions` accepts, with the same directions.
// They are in the same plane, so they must all get the same tiles, or their triangles would not match.
bool find_common_side_uv_directions(
		const FixedArray<BakedModel::SideSurface, MAX_SURFACES> &surfaces,
		const Cube::Side side,
		BakedModel::SideUVDirections &out_directions
) {
	bool found = false;
	BakedModel::SideUVDirections common_directions;

	for (const BakedModel::SideSurface &surface : surfaces) {
		if (surface.indices.size() == 0) {
			continue;
		}
		BakedModel::SideUVDirections directions;
		if (!find_side_uv_directions(surface, side, directions)) {
			return false;
		}
		if (found && (directions.right != common_directions.right || directions.up != common_directions.up)) {
			return false;
		}
		common_directions = directions;
		found = true;
	}

	if (found) {
		out_directions = common_directions;
	}
	return found;
}

} // namespace

void bake_side_connections(BakedModel &baked_model) {
	ZN_PROFILE_SCOPE();

	baked_model.connectable_sides_mask = 0;

	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		baked_model.side_uv_directions[side] = BakedModel::SideUVDirections();

		if (find_common_side_uv_directions(
					baked_model.model.sides_surfaces[side],
					static_cast<Cube::Side>(side),
					baked_model.side_uv_directions[side]
			)) {
			baked_model.connectable_sides_mask |= (1 << side);
		}
	}
}

} // namespace zylann::voxel::blocky
