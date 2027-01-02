#include "blocky_connected_textures.h"
#include "../../util/math/conv.h"

namespace zylann::voxel::blocky {

namespace {

constexpr unsigned int QUAD_VERTEX_COUNT = 4;
constexpr unsigned int QUAD_INDEX_COUNT = 6;
constexpr unsigned int ADDED_QUAD_COUNT = 3;
constexpr unsigned int ADDED_VERTEX_COUNT = ADDED_QUAD_COUNT * QUAD_VERTEX_COUNT;

// Finds the two vertices shared by the triangles of a quad.
FixedArray<unsigned int, 2> get_quad_diagonal(const StdVector<int> &quad_indices) {
	// Vertex indices 0 to 3 XORed together give 0, so XORing three of them gives the fourth. Each triangle leaves out
	// one vertex, and these are on the other diagonal.
	const unsigned int left_out_0 = quad_indices[0] ^ quad_indices[1] ^ quad_indices[2];
	const unsigned int left_out_1 = quad_indices[3] ^ quad_indices[4] ^ quad_indices[5];
	FixedArray<unsigned int, 2> diagonal;
	unsigned int count = 0;
	for (unsigned int i = 0; i < QUAD_VERTEX_COUNT; ++i) {
		if (i != left_out_0 && i != left_out_1) {
			ZN_ASSERT(count < diagonal.size());
			diagonal[count] = i;
			++count;
		}
	}
	return diagonal;
}

// Replaces the last quad of a vertex attribute by its four quarters. Quarter N contains the original vertex N, and has
// its vertices in the same order as the original quad.
// Values are the ones the original quad has at the same positions.
template <typename T>
void split_last_quad(
		StdVector<T> &attribute,
		const unsigned int component_count,
		const FixedArray<unsigned int, 2> &diagonal
) {
	constexpr unsigned int MAX_COMPONENTS = 4;
	ZN_ASSERT(component_count <= MAX_COMPONENTS);

	const unsigned int begin = attribute.size() - QUAD_VERTEX_COUNT * component_count;
	FixedArray<T, QUAD_VERTEX_COUNT * MAX_COMPONENTS> src;
	for (unsigned int i = 0; i < QUAD_VERTEX_COUNT * component_count; ++i) {
		src[i] = attribute[begin + i];
	}

	attribute.resize(attribute.size() + ADDED_VERTEX_COUNT * component_count);
	T *w = attribute.data() + begin;

	for (unsigned int quarter = 0; quarter < QUAD_VERTEX_COUNT; ++quarter) {
		const bool quarter_on_diagonal = quarter == diagonal[0] || quarter == diagonal[1];

		for (unsigned int i = 0; i < QUAD_VERTEX_COUNT; ++i) {
			const bool vertex_on_diagonal = i == diagonal[0] || i == diagonal[1];
			// Vertex halfway between the original vertex of the quarter and another original vertex
			unsigned int a = quarter;
			unsigned int b = i;
			if (i != quarter && vertex_on_diagonal == quarter_on_diagonal) {
				// Opposite vertices: this is the center. It is on the edge shared by the two triangles, so only the
				// ends of that edge have an influence on it.
				a = diagonal[0];
				b = diagonal[1];
			}
			for (unsigned int c = 0; c < component_count; ++c) {
				*w = (src[a * component_count + c] + src[b * component_count + c]) * 0.5f;
				++w;
			}
		}
	}
}

} // namespace

unsigned int apply_connected_quarter_tiles(
		VoxelMesherBlocky::Arrays &arrays,
		const int index_offset,
		const BakedModel &voxel,
		const unsigned int side,
		const BakedModel::SideSurface &side_surface,
		const unsigned int light_component_count,
		const ConnectedQuarterTiles &tiles
) {
	const StdVector<int> &side_indices = side_surface.indices;
	ZN_ASSERT_RETURN_V(side_surface.positions.size() == QUAD_VERTEX_COUNT, 0);
	ZN_ASSERT_RETURN_V(side_indices.size() == QUAD_INDEX_COUNT, 0);

	const bool split = tiles[1] != tiles[0] || tiles[2] != tiles[0] || tiles[3] != tiles[0];

	if (split) {
		const FixedArray<unsigned int, 2> diagonal = get_quad_diagonal(side_indices);

		split_last_quad(arrays.positions, 1, diagonal);
		split_last_quad(arrays.uvs, 1, diagonal);
		split_last_quad(arrays.colors, 1, diagonal);
		if (arrays.light.size() > 0) {
			split_last_quad(arrays.light, light_component_count, diagonal);
		}
		if (arrays.occlusion.size() > 0) {
			split_last_quad(arrays.occlusion, 1, diagonal);
		}

		// All vertices of the side have the same normal
		arrays.normals.resize(arrays.normals.size() + ADDED_VERTEX_COUNT, to_vec3f(Cube::g_side_normals[side]));

		// Tangents can't be averaged because of their sign, repeat the original ones
		for (unsigned int i = 0; i < ADDED_QUAD_COUNT && side_surface.tangents.size() > 0; ++i) {
			arrays.tangents.insert(arrays.tangents.end(), side_surface.tangents.begin(), side_surface.tangents.end());
		}

		// Same triangles as the original quad, so quarters have the same winding and diagonal direction
		for (unsigned int quad_index = 1; quad_index <= ADDED_QUAD_COUNT; ++quad_index) {
			for (const int side_index : side_indices) {
				arrays.indices.push_back(index_offset + quad_index * QUAD_VERTEX_COUNT + side_index);
			}
		}
	}

	const Vector3f right = to_vec3f(Cube::g_side_normals[voxel.side_uv_directions[side].right]);
	const Vector3f up = to_vec3f(Cube::g_side_normals[voxel.side_uv_directions[side].up]);
	const unsigned int uvs_per_vertex = split ? QUAD_VERTEX_COUNT : 1;
	Vector2f *uvs = arrays.uvs.data() + arrays.uvs.size() - QUAD_VERTEX_COUNT * uvs_per_vertex;

	for (unsigned int vertex_index = 0; vertex_index < QUAD_VERTEX_COUNT; ++vertex_index) {
		// Vertices of models can be in any order, so find the quarter from the position
		const Vector3f from_center = side_surface.positions[vertex_index] - Vector3f(0.5f, 0.5f, 0.5f);
		const unsigned int quarter =
				(math::dot(from_center, right) > 0.f ? 1 : 0) | (math::dot(from_center, up) > 0.f ? 2 : 0);
		const uint8_t tile = tiles[quarter];
		if (tile == 0) {
			continue;
		}
		const Vector2f uv_offset = voxel.connect_uv_offsets[tile - 1];
		for (unsigned int i = 0; i < uvs_per_vertex; ++i) {
			uvs[vertex_index * uvs_per_vertex + i] += uv_offset;
		}
	}

	return split ? ADDED_VERTEX_COUNT : 0;
}

} // namespace zylann::voxel::blocky
