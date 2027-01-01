#include "test_blocky_connected_textures.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_light.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/standard_material_3d.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/conv.h"
#include "../../util/math/ortho_basis.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

namespace {

// Quarters are indexed with two bits: 1 if on the right, 2 if on the top.
// Tiles are 0 for the regular one, N for the UV offset at index N - 1.
typedef FixedArray<unsigned int, 4> QuarterTiles;

const Vector2f g_tile_uv_offsets[5] = {
	Vector2f(0.f, 0.f), //
	Vector2f(0.25f, 0.f), //
	Vector2f(0.5f, 0.f), //
	Vector2f(0.75f, 0.f), //
	Vector2f(0.f, 0.25f) //
};

// Distances from the center of the face. Never on an edge of a triangle.
const Vector2f g_quarter_sample_points[] = {
	Vector2f(0.25f, 0.2f), //
	Vector2f(0.05f, 0.02f), //
	Vector2f(0.03f, 0.45f), //
	Vector2f(0.47f, 0.06f), //
	Vector2f(0.48f, 0.46f) //
};

constexpr int GROUP_A = 3;
constexpr int GROUP_B = 4;

enum TestModelID { //
	AIR = 0,
	CUBE_A,
	OTHER_CUBE_A,
	CUBE_B,
	CUBE_WITHOUT_GROUP,
	TEST_MODEL_COUNT
};

constexpr unsigned int INVALID_ID = 200;

void set_connections(VoxelBlockyModel &model, const int group) {
	PackedVector2Array offsets;
	for (unsigned int i = 1; i < 5; ++i) {
		offsets.push_back(Vector2(g_tile_uv_offsets[i].x, g_tile_uv_offsets[i].y));
	}
	model.set_connect_group(group);
	model.set_connect_uv_offsets(offsets);
}

Ref<VoxelBlockyModelCube> make_cube(const Vector2i first_tile, const int group) {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(16, 16));
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		cube->set_tile(static_cast<VoxelBlockyModel::Side>(side), first_tile + Vector2i(side % 3, side / 3));
	}
	set_connections(**cube, group);
	return cube;
}

StdVector<Ref<VoxelBlockyModel>> make_test_models() {
	StdVector<Ref<VoxelBlockyModel>> models;
	models.resize(TEST_MODEL_COUNT);
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	models[AIR] = air;
	models[CUBE_A] = make_cube(Vector2i(0, 0), GROUP_A);
	models[OTHER_CUBE_A] = make_cube(Vector2i(0, 2), GROUP_A);
	models[CUBE_B] = make_cube(Vector2i(0, 4), GROUP_B);
	models[CUBE_WITHOUT_GROUP] = make_cube(Vector2i(0, 6), 0);
	return models;
}

Ref<VoxelBlockyLibrary> make_library(const StdVector<Ref<VoxelBlockyModel>> &models) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	for (const Ref<VoxelBlockyModel> &model : models) {
		library->add_model(model);
	}
	library->bake();
	return library;
}

void create_voxels(VoxelBuffer &voxels, const Vector3i size, const VoxelBuffer::Depth depth) {
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, depth);
	voxels.set_channel_depth(light::CHANNEL, VoxelBuffer::DEPTH_8_BIT);
	voxels.create(size);
}

uint32_t get_test_hash(const Vector3i pos, const uint32_t seed) {
	uint32_t h = seed + pos.x * 374761393u + pos.y * 668265263u + pos.z * 2147483647u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}

void fill_light(VoxelBuffer &voxels) {
	const Vector3i size = voxels.get_size();
	Vector3i pos;
	for (pos.z = 0; pos.z < size.z; ++pos.z) {
		for (pos.x = 0; pos.x < size.x; ++pos.x) {
			for (pos.y = 0; pos.y < size.y; ++pos.y) {
				const uint32_t h = get_test_hash(pos, 7);
				voxels.set_voxel(light::pack(h % 16, (h / 16) % 16), pos, light::CHANNEL);
			}
		}
	}
}

void fill_types(VoxelBuffer &voxels, const uint32_t seed) {
	const unsigned int ids[] = { AIR, AIR, AIR, CUBE_A, CUBE_A, CUBE_A, OTHER_CUBE_A, CUBE_B, CUBE_WITHOUT_GROUP };
	const Vector3i size = voxels.get_size();
	Vector3i pos;
	for (pos.z = 0; pos.z < size.z; ++pos.z) {
		for (pos.x = 0; pos.x < size.x; ++pos.x) {
			for (pos.y = 0; pos.y < size.y; ++pos.y) {
				voxels.set_voxel(ids[get_test_hash(pos, seed) % 9], pos, VoxelBuffer::CHANNEL_TYPE);
			}
		}
	}
}

struct MeshingOptions {
	bool occlusion = false;
	bool light = false;
};

void build_mesh(
		VoxelMesher::Output &output,
		const VoxelBuffer &voxels,
		const Ref<VoxelBlockyLibrary> &library,
		const MeshingOptions options
) {
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	mesher->set_occlusion_enabled(options.occlusion);
	mesher->set_occlusion_darkness(0.8f);
	mesher->set_light_enabled(options.light);
	const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), 0, true };
	mesher->build(output, input);
}

struct Sample {
	Vector2f uv;
	Color color;
	Vector2f light;
	Vector3f tangent;
	float tangent_sign = 0.f;
};

bool is_near(const float a, const float b) {
	return Math::abs(a - b) < 0.0001f;
}

bool is_near(const Vector2f a, const Vector2f b) {
	return is_near(a.x, b.x) && is_near(a.y, b.y);
}

bool is_near(const Color a, const Color b) {
	return is_near(a.r, b.r) && is_near(a.g, b.g) && is_near(a.b, b.b) && is_near(a.a, b.a);
}

// Everything must be the same except UVs
bool has_same_shading(const Sample &a, const Sample &b) {
	return is_near(a.color, b.color) && is_near(a.light, b.light) &&
			math::distance_squared(a.tangent, b.tangent) < 0.0001f && is_near(a.tangent_sign, b.tangent_sign);
}

// Mesh with its surfaces merged, with triangles grouped by voxel side
struct TestMesh {
	struct Vertex {
		Vector3f position;
		Vector3f normal;
		Sample attributes;
	};

	StdVector<Vertex> vertices;
	Vector3i size;
	// Indices of the vertices of triangles, for each side of each voxel
	StdVector<StdVector<int>> sides;

	unsigned int get_side_index(const Vector3i pos, const unsigned int side) const {
		return (pos.x + size.x * (pos.y + size.y * pos.z)) * Cube::SIDE_COUNT + side;
	}

	const StdVector<int> &get_side(const Vector3i pos, const unsigned int side) const {
		return sides[get_side_index(pos, side)];
	}

	unsigned int get_triangle_count(const Vector3i pos, const unsigned int side) const {
		return get_side(pos, side).size() / 3;
	}

	// Gets twice the area of a triangle, negative if its winding does not match its normal in Godot's convention
	float get_signed_double_area(const Vector3f a, const Vector3f b, const Vector3f c, const Vector3f normal) const {
		return math::dot(math::cross(c - a, b - a), normal);
	}

	float get_area(const Vector3i pos, const unsigned int side) const {
		const StdVector<int> &indices = get_side(pos, side);
		float area = 0.f;
		for (unsigned int i = 0; i < indices.size(); i += 3) {
			const Vertex &a = vertices[indices[i]];
			const float double_area = get_signed_double_area(
					a.position, vertices[indices[i + 1]].position, vertices[indices[i + 2]].position, a.normal
			);
			ZN_TEST_ASSERT(double_area > 0.f);
			area += 0.5f * double_area;
		}
		return area;
	}

	// Interpolates attributes at a position relative to the voxel. Returns false if there is no triangle there.
	bool sample(const Vector3i pos, const unsigned int side, const Vector3f local_position, Sample &out_sample) const {
		const Vector3f p = to_vec3f(pos) + local_position;
		const StdVector<int> &indices = get_side(pos, side);
		for (unsigned int i = 0; i < indices.size(); i += 3) {
			const Vertex &a = vertices[indices[i]];
			const Vertex &b = vertices[indices[i + 1]];
			const Vertex &c = vertices[indices[i + 2]];
			const float area = get_signed_double_area(a.position, b.position, c.position, a.normal);
			const float wa = get_signed_double_area(p, b.position, c.position, a.normal) / area;
			const float wb = get_signed_double_area(a.position, p, c.position, a.normal) / area;
			const float wc = get_signed_double_area(a.position, b.position, p, a.normal) / area;
			if (wa < 0.f || wb < 0.f || wc < 0.f) {
				continue;
			}
			const Sample &sa = a.attributes;
			const Sample &sb = b.attributes;
			const Sample &sc = c.attributes;
			out_sample.uv = sa.uv * wa + sb.uv * wb + sc.uv * wc;
			out_sample.color = sa.color * wa + sb.color * wb + sc.color * wc;
			out_sample.light = sa.light * wa + sb.light * wb + sc.light * wc;
			out_sample.tangent = sa.tangent * wa + sb.tangent * wb + sc.tangent * wc;
			out_sample.tangent_sign = sa.tangent_sign * wa + sb.tangent_sign * wb + sc.tangent_sign * wc;
			return true;
		}
		return false;
	}
};

constexpr int ALL_MATERIALS = -1;

TestMesh make_test_mesh(
		const VoxelMesher::Output &output,
		const Vector3i padded_size,
		const int material_index = ALL_MATERIALS
) {
	TestMesh mesh;
	mesh.size = padded_size - Vector3i(2, 2, 2);
	mesh.sides.resize(Vector3iUtil::get_volume_u64(mesh.size) * Cube::SIDE_COUNT);

	for (const VoxelMesher::Output::Surface &surface : output.surfaces) {
		if (material_index != ALL_MATERIALS && int(surface.material_index) != material_index) {
			continue;
		}
		const PackedVector3Array positions = surface.arrays[Mesh::ARRAY_VERTEX];
		const PackedVector3Array normals = surface.arrays[Mesh::ARRAY_NORMAL];
		const PackedVector2Array uvs = surface.arrays[Mesh::ARRAY_TEX_UV];
		const PackedColorArray colors = surface.arrays[Mesh::ARRAY_COLOR];
		const PackedFloat32Array tangents = surface.arrays[Mesh::ARRAY_TANGENT];
		const PackedFloat32Array light = surface.arrays[Mesh::ARRAY_CUSTOM0];
		const PackedInt32Array indices = surface.arrays[Mesh::ARRAY_INDEX];

		ZN_TEST_ASSERT(normals.size() == positions.size());
		ZN_TEST_ASSERT(uvs.size() == positions.size());
		ZN_TEST_ASSERT(colors.size() == positions.size());
		ZN_TEST_ASSERT(tangents.size() == 0 || tangents.size() == positions.size() * 4);
		ZN_TEST_ASSERT(light.size() == 0 || light.size() == positions.size() * 2);
		ZN_TEST_ASSERT(indices.size() % 3 == 0);

		const unsigned int first_vertex = mesh.vertices.size();
		for (int i = 0; i < positions.size(); ++i) {
			TestMesh::Vertex vertex;
			vertex.position = to_vec3f(positions[i]);
			vertex.normal = to_vec3f(normals[i]);
			vertex.attributes.uv = to_vec2f(uvs[i]);
			vertex.attributes.color = colors[i];
			if (light.size() > 0) {
				vertex.attributes.light = Vector2f(light[i * 2], light[i * 2 + 1]);
			}
			if (tangents.size() > 0) {
				vertex.attributes.tangent = Vector3f(tangents[i * 4], tangents[i * 4 + 1], tangents[i * 4 + 2]);
				vertex.attributes.tangent_sign = tangents[i * 4 + 3];
			}
			mesh.vertices.push_back(vertex);
		}

		for (int i = 0; i < indices.size(); i += 3) {
			Vector3f center;
			for (unsigned int j = 0; j < 3; ++j) {
				ZN_TEST_ASSERT(indices[i + j] >= 0 && indices[i + j] < positions.size());
				center += to_vec3f(positions[indices[i + j]]) / 3.f;
			}
			const Vector3f normal = to_vec3f(normals[indices[i]]);
			const Vector3i pos = math::floor_to_int(center - normal * 0.1f);
			const Vector3i side_direction(Math::round(normal.x), Math::round(normal.y), Math::round(normal.z));
			StdVector<int> &side = mesh.sides[mesh.get_side_index(pos, Cube::dir_to_side(side_direction))];
			for (unsigned int j = 0; j < 3; ++j) {
				side.push_back(first_vertex + indices[i + j]);
			}
		}
	}

	return mesh;
}

Vector3f get_face_position(const unsigned int side, const Vector3f from_center) {
	return Vector3f(0.5f, 0.5f, 0.5f) + 0.5f * to_vec3f(Cube::g_side_normals[side]) + from_center;
}

// Finds in which directions the texture of a side goes right and up, from the mesh itself
void find_uv_directions(
		const TestMesh &mesh,
		const Vector3i pos,
		const unsigned int side,
		Vector3i &out_right,
		Vector3i &out_up
) {
	unsigned int found_count = 0;
	for (const Vector3i direction : Cube::g_side_normals) {
		if (math::dot(direction, Cube::g_side_normals[side]) != 0) {
			continue;
		}
		Sample a;
		Sample b;
		ZN_TEST_ASSERT(mesh.sample(pos, side, get_face_position(side, to_vec3f(direction) * -0.25f), a));
		ZN_TEST_ASSERT(mesh.sample(pos, side, get_face_position(side, to_vec3f(direction) * 0.25f), b));
		const Vector2f change = b.uv - a.uv;
		if (change.x > 0.001f) {
			out_right = direction;
			++found_count;
		}
		if (change.y < -0.001f) {
			out_up = direction;
			++found_count;
		}
	}
	ZN_TEST_ASSERT(found_count == 2);
}

// Checks a side at several points of each quarter
void check_side(
		const TestMesh &mesh,
		const TestMesh &reference_mesh,
		const Vector3i pos,
		const unsigned int side,
		const Vector3i right,
		const Vector3i up,
		const QuarterTiles &expected_tiles
) {
	const bool same_tiles = expected_tiles[0] == expected_tiles[1] && expected_tiles[0] == expected_tiles[2] &&
			expected_tiles[0] == expected_tiles[3];
	ZN_TEST_ASSERT(reference_mesh.get_triangle_count(pos, side) == 2);
	ZN_TEST_ASSERT(mesh.get_triangle_count(pos, side) == (same_tiles ? 2 : 8));
	// With no hole at sampled points, this also means triangles don't overlap
	ZN_TEST_ASSERT(is_near(mesh.get_area(pos, side), 1.f));

	for (unsigned int quarter = 0; quarter < 4; ++quarter) {
		const float h = (quarter & 1) != 0 ? 1.f : -1.f;
		const float v = (quarter & 2) != 0 ? 1.f : -1.f;
		for (const Vector2f point : g_quarter_sample_points) {
			const Vector3f position =
					get_face_position(side, to_vec3f(right) * (h * point.x) + to_vec3f(up) * (v * point.y));
			Sample expected;
			Sample sample;
			ZN_TEST_ASSERT(reference_mesh.sample(pos, side, position, expected));
			ZN_TEST_ASSERT(mesh.sample(pos, side, position, sample));
			ZN_TEST_ASSERT(is_near(sample.uv, expected.uv + g_tile_uv_offsets[expected_tiles[quarter]]));
			ZN_TEST_ASSERT(has_same_shading(sample, expected));
		}
	}
}

// Library with connected models, and the same one without groups as a reference for everything but tiles
struct TestLibraries {
	Ref<VoxelBlockyLibrary> library;
	Ref<VoxelBlockyLibrary> reference_library;
	StdVector<int> groups;

	explicit TestLibraries(const StdVector<Ref<VoxelBlockyModel>> &models) {
		for (const Ref<VoxelBlockyModel> &model : models) {
			groups.push_back(model->get_connect_group());
		}
		library = make_library(models);
		for (const Ref<VoxelBlockyModel> &model : models) {
			model->set_connect_group(0);
		}
		reference_library = make_library(models);
		for (unsigned int i = 0; i < models.size(); ++i) {
			models[i]->set_connect_group(groups[i]);
			ZN_TEST_ASSERT(int(library->get_baked_data().models[i].connect_group) == groups[i]);
			ZN_TEST_ASSERT(reference_library->get_baked_data().models[i].connect_group == 0);
		}
	}

	int get_group(const VoxelBuffer &voxels, const Vector3i padded_pos) const {
		const uint64_t id = voxels.get_voxel(padded_pos, VoxelBuffer::CHANNEL_TYPE);
		return id < groups.size() ? groups[id] : 0;
	}

	bool is_joined(const VoxelBuffer &voxels, const Vector3i padded_pos, const Vector3i direction) const {
		const int group = get_group(voxels, padded_pos);
		return group != 0 && group == get_group(voxels, padded_pos + direction);
	}
};

// Checks all sides of a mesh. All voxels must be full cubes. Returns how many sides were split.
unsigned int check_mesh_sides(
		const TestMesh &mesh,
		const TestMesh &reference_mesh,
		const VoxelBuffer &voxels,
		const TestLibraries &libraries
) {
	unsigned int split_count = 0;
	Vector3i pos;
	for (pos.z = 0; pos.z < mesh.size.z; ++pos.z) {
		for (pos.x = 0; pos.x < mesh.size.x; ++pos.x) {
			for (pos.y = 0; pos.y < mesh.size.y; ++pos.y) {
				const Vector3i padded_pos = pos + Vector3i(1, 1, 1);
				for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
					if (reference_mesh.get_triangle_count(pos, side) == 0) {
						ZN_TEST_ASSERT(mesh.get_triangle_count(pos, side) == 0);
						continue;
					}
					Vector3i right;
					Vector3i up;
					find_uv_directions(reference_mesh, pos, side, right, up);

					QuarterTiles tiles;
					for (unsigned int quarter = 0; quarter < 4; ++quarter) {
						const Vector3i h = (quarter & 1) != 0 ? right : -right;
						const Vector3i v = (quarter & 2) != 0 ? up : -up;
						const bool h_joined = libraries.is_joined(voxels, padded_pos, h);
						const bool v_joined = libraries.is_joined(voxels, padded_pos, v);
						if (h_joined && v_joined) {
							tiles[quarter] = libraries.is_joined(voxels, padded_pos, h + v) ? 4 : 3;
						} else if (h_joined) {
							tiles[quarter] = 1;
						} else {
							tiles[quarter] = v_joined ? 2 : 0;
						}
					}
					check_side(mesh, reference_mesh, pos, side, right, up, tiles);
					if (mesh.get_triangle_count(pos, side) > 2) {
						++split_count;
					}
				}
			}
		}
	}
	return split_count;
}

// Builds a mesh and checks all of its sides. All voxels must be full cubes. Returns how many sides were split.
unsigned int check_mesh(const VoxelBuffer &voxels, const TestLibraries &libraries, const MeshingOptions options) {
	VoxelMesher::Output output;
	build_mesh(output, voxels, libraries.library, options);
	VoxelMesher::Output reference_output;
	build_mesh(reference_output, voxels, libraries.reference_library, options);

	ZN_TEST_ASSERT(output.collision_surface.positions.size() > 0);
	ZN_TEST_ASSERT(output.collision_surface.positions == reference_output.collision_surface.positions);
	ZN_TEST_ASSERT(output.collision_surface.indices == reference_output.collision_surface.indices);

	const TestMesh mesh = make_test_mesh(output, voxels.get_size());
	const TestMesh reference_mesh = make_test_mesh(reference_output, voxels.get_size());
	return check_mesh_sides(mesh, reference_mesh, voxels, libraries);
}

struct Pattern {
	// 3x3 voxels as seen in the texture, from the top left to the bottom right
	const char *voxels;
	// Of the voxel in the middle: bottom left, bottom right, top left, top right
	unsigned int tiles[4];
};

const Pattern g_patterns[] = {
	// Single
	{ "..."
	  ".X."
	  "...",
	  { 0, 0, 0, 0 } },
	// Row
	{ "..."
	  "XXX"
	  "...",
	  { 1, 1, 1, 1 } },
	// Left end of a row
	{ "..."
	  ".XX"
	  "...",
	  { 0, 1, 0, 1 } },
	// Column
	{ ".X."
	  ".X."
	  ".X.",
	  { 2, 2, 2, 2 } },
	// Bottom end of a column
	{ ".X."
	  ".X."
	  "...",
	  { 0, 0, 2, 2 } },
	// Inner corner
	{ ".X."
	  ".XX"
	  "...",
	  { 0, 1, 2, 3 } },
	// Filled corner
	{ ".XX"
	  ".XX"
	  "...",
	  { 0, 1, 2, 4 } },
	// T-join
	{ ".X."
	  "XXX"
	  "...",
	  { 1, 1, 3, 3 } },
	// Cross
	{ ".X."
	  "XXX"
	  ".X.",
	  { 3, 3, 3, 3 } },
	// Diagonals only
	{ "X.X"
	  ".X."
	  "X.X",
	  { 0, 0, 0, 0 } },
	// Filled
	{ "XXX"
	  "XXX"
	  "XXX",
	  { 4, 4, 4, 4 } }
};

void check_patterns(const TestLibraries &libraries) {
	const Vector3i padded_size(5, 5, 5);
	const Vector3i padded_center(2, 2, 2);
	const Vector3i center(1, 1, 1);

	VoxelBuffer single_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(single_voxels, padded_size, VoxelBuffer::DEPTH_8_BIT);
	single_voxels.set_voxel(CUBE_A, padded_center, VoxelBuffer::CHANNEL_TYPE);
	VoxelMesher::Output single_output;
	build_mesh(single_output, single_voxels, libraries.reference_library, MeshingOptions());
	const TestMesh single_mesh = make_test_mesh(single_output, padded_size);

	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		Vector3i right;
		Vector3i up;
		find_uv_directions(single_mesh, center, side, right, up);

		for (const Pattern &pattern : g_patterns) {
			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			create_voxels(voxels, padded_size, VoxelBuffer::DEPTH_8_BIT);
			for (int row = 0; row < 3; ++row) {
				for (int column = 0; column < 3; ++column) {
					if (pattern.voxels[row * 3 + column] == 'X') {
						const Vector3i voxel_pos = padded_center + right * (column - 1) + up * (1 - row);
						voxels.set_voxel(CUBE_A, voxel_pos, VoxelBuffer::CHANNEL_TYPE);
					}
				}
			}

			VoxelMesher::Output output;
			build_mesh(output, voxels, libraries.library, MeshingOptions());
			const TestMesh mesh = make_test_mesh(output, padded_size);
			QuarterTiles expected_tiles;
			for (unsigned int quarter = 0; quarter < 4; ++quarter) {
				expected_tiles[quarter] = pattern.tiles[quarter];
			}
			check_side(mesh, single_mesh, center, side, right, up, expected_tiles);

			// Also check the voxels around, and the other sides
			check_mesh(voxels, libraries, MeshingOptions());
		}
	}
}

bool has_same_surfaces(const VoxelMesher::Output &a, const VoxelMesher::Output &b) {
	if (a.surfaces.size() != b.surfaces.size()) {
		return false;
	}
	for (unsigned int i = 0; i < a.surfaces.size(); ++i) {
		if (a.surfaces[i].material_index != b.surfaces[i].material_index ||
			a.surfaces[i].arrays != b.surfaces[i].arrays) {
			return false;
		}
	}
	return a.mesh_flags == b.mesh_flags && a.collision_surface.positions == b.collision_surface.positions &&
			a.collision_surface.indices == b.collision_surface.indices;
}

// Cube with vertices in a different order on each side, triangles split along the other diagonal on some sides, and
// a mirrored texture on one side.
Ref<ArrayMesh> make_shuffled_cube_mesh() {
	Ref<Mesh> cube_mesh = make_cube(Vector2i(), 0)->get_preview_mesh();
	const Array src_arrays = cube_mesh->surface_get_arrays(0);
	const PackedVector3Array src_positions = src_arrays[Mesh::ARRAY_VERTEX];
	const PackedVector3Array src_normals = src_arrays[Mesh::ARRAY_NORMAL];
	const PackedVector2Array src_uvs = src_arrays[Mesh::ARRAY_TEX_UV];
	const PackedInt32Array src_indices = src_arrays[Mesh::ARRAY_INDEX];
	ZN_TEST_ASSERT(src_positions.size() == 4 * Cube::SIDE_COUNT);
	ZN_TEST_ASSERT(src_indices.size() == 6 * Cube::SIDE_COUNT);

	// Original index of each vertex
	const unsigned int orders[3][4] = { { 2, 0, 3, 1 }, { 3, 2, 1, 0 }, { 1, 3, 0, 2 } };

	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedInt32Array indices;

	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		const unsigned int (&order)[4] = orders[side % 3];
		const bool mirrored = side == Cube::SIDE_POSITIVE_Z;
		FixedArray<unsigned int, 4> new_indices;
		float uv_sum = 0.f;
		for (unsigned int i = 0; i < 4; ++i) {
			uv_sum += src_uvs[side * 4 + i].x;
		}
		for (unsigned int i = 0; i < 4; ++i) {
			const unsigned int src_index = side * 4 + order[i];
			new_indices[order[i]] = side * 4 + i;
			positions.push_back(src_positions[src_index]);
			normals.push_back(src_normals[src_index]);
			Vector2 uv = src_uvs[src_index];
			if (mirrored) {
				uv.x = 0.5f * uv_sum - uv.x;
			}
			uvs.push_back(uv);
		}

		FixedArray<unsigned int, 6> quad;
		for (unsigned int i = 0; i < 6; ++i) {
			quad[i] = src_indices[side * 6 + i] - side * 4;
		}
		if (side % 2 == 1) {
			// Use the other diagonal: it goes through the vertices each triangle leaves out
			const unsigned int left_out_0 = quad[0] ^ quad[1] ^ quad[2];
			const unsigned int left_out_1 = quad[3] ^ quad[4] ^ quad[5];
			unsigned int first = 0;
			while (quad[first] != left_out_1) {
				++first;
			}
			const unsigned int next = quad[(first + 1) % 3];
			const unsigned int last = quad[(first + 2) % 3];
			const unsigned int flipped[6] = { left_out_1, next, left_out_0, left_out_1, left_out_0, last };
			for (unsigned int i = 0; i < 6; ++i) {
				quad[i] = flipped[i];
			}
		}
		for (const unsigned int index : quad) {
			indices.push_back(new_indices[index]);
		}
	}

	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = positions;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	arrays[Mesh::ARRAY_INDEX] = indices;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	return mesh;
}

// Full cube with a base in its first surface and an overlay in the second one, in the same planes, with other tiles.
// The base can have no geometry on one side.
Ref<VoxelBlockyModelMesh> make_overlay_model(
		const Ref<Material> &base_material,
		const Ref<Material> &overlay_material,
		const int side_without_base
) {
	Array base_arrays = make_cube(Vector2i(0, 0), 0)->get_preview_mesh()->surface_get_arrays(0);
	const Array overlay_arrays = make_cube(Vector2i(0, 8), 0)->get_preview_mesh()->surface_get_arrays(0);

	const PackedInt32Array indices = base_arrays[Mesh::ARRAY_INDEX];
	ZN_TEST_ASSERT(indices.size() == 6 * Cube::SIDE_COUNT);
	PackedInt32Array base_indices;
	for (int i = 0; i < indices.size(); ++i) {
		if (i / 6 != side_without_base) {
			base_indices.push_back(indices[i]);
		}
	}
	base_arrays[Mesh::ARRAY_INDEX] = base_indices;

	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, base_arrays);
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, overlay_arrays);
	mesh->surface_set_material(0, base_material);
	mesh->surface_set_material(1, overlay_material);

	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(mesh);
	set_connections(**model, GROUP_A);
	return model;
}

// Sides of two surfaces in the same plane must be made of the same triangles, otherwise they could flicker
bool has_same_triangles(const TestMesh &a, const TestMesh &b, const Vector3i pos, const unsigned int side) {
	const StdVector<int> &indices_a = a.get_side(pos, side);
	const StdVector<int> &indices_b = b.get_side(pos, side);
	if (indices_a.size() != indices_b.size()) {
		return false;
	}
	for (unsigned int i = 0; i < indices_a.size(); ++i) {
		if (a.vertices[indices_a[i]].position != b.vertices[indices_b[i]].position) {
			return false;
		}
	}
	return true;
}

} // namespace

void test_blocky_connected_textures_patterns() {
	check_patterns(TestLibraries(make_test_models()));
}

void test_blocky_connected_textures_rotations() {
	for (int rotation_index = 0; rotation_index < math::ORTHOGONAL_BASIS_COUNT; ++rotation_index) {
		StdVector<Ref<VoxelBlockyModel>> models = make_test_models();
		Ref<VoxelBlockyModelCube> cube = models[CUBE_A];
		cube->set_mesh_ortho_rotation_index(rotation_index);
		check_patterns(TestLibraries(models));
	}
}

void test_blocky_connected_textures_groups() {
	const TestLibraries libraries(make_test_models());

	struct Case {
		unsigned int neighbor_id;
		bool joined;
	};
	const Case cases[] = {
		{ CUBE_A, true }, //
		{ OTHER_CUBE_A, true }, //
		{ CUBE_B, false }, //
		{ CUBE_WITHOUT_GROUP, false }, //
		{ INVALID_ID, false } //
	};
	const Vector3i padded_size(5, 5, 5);

	for (const Case &c : cases) {
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(voxels, padded_size, VoxelBuffer::DEPTH_8_BIT);
		voxels.set_voxel(CUBE_A, Vector3i(2, 2, 2), VoxelBuffer::CHANNEL_TYPE);
		voxels.set_voxel(c.neighbor_id, Vector3i(3, 2, 2), VoxelBuffer::CHANNEL_TYPE);

		VoxelMesher::Output output;
		build_mesh(output, voxels, libraries.library, MeshingOptions());
		const TestMesh mesh = make_test_mesh(output, padded_size);
		ZN_TEST_ASSERT(mesh.get_triangle_count(Vector3i(1, 1, 1), Cube::SIDE_POSITIVE_Y) == (c.joined ? 8 : 2));

		check_mesh(voxels, libraries, MeshingOptions());
	}
}

void test_blocky_connected_textures_block_borders() {
	const TestLibraries libraries(make_test_models());
	const int block_size = 4;
	const Vector3i padded_block_size(block_size + 2, block_size + 2, block_size + 2);

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, padded_block_size + Vector3i(block_size, 0, 0), VoxelBuffer::DEPTH_8_BIT);
	fill_types(voxels, 5);
	VoxelMesher::Output output;
	build_mesh(output, voxels, libraries.library, MeshingOptions());
	const TestMesh mesh = make_test_mesh(output, voxels.get_size());

	unsigned int split_count_at_border = 0;

	for (int block_index = 0; block_index < 2; ++block_index) {
		const Vector3i origin(block_index * block_size, 0, 0);
		VoxelBuffer block_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(block_voxels, padded_block_size, VoxelBuffer::DEPTH_8_BIT);
		Vector3i pos;
		for (pos.z = 0; pos.z < padded_block_size.z; ++pos.z) {
			for (pos.x = 0; pos.x < padded_block_size.x; ++pos.x) {
				for (pos.y = 0; pos.y < padded_block_size.y; ++pos.y) {
					const uint64_t id = voxels.get_voxel(origin + pos, VoxelBuffer::CHANNEL_TYPE);
					block_voxels.set_voxel(id, pos, VoxelBuffer::CHANNEL_TYPE);
				}
			}
		}
		VoxelMesher::Output block_output;
		build_mesh(block_output, block_voxels, libraries.library, MeshingOptions());
		const TestMesh block_mesh = make_test_mesh(block_output, padded_block_size);

		for (pos.z = 0; pos.z < block_size; ++pos.z) {
			for (pos.x = 0; pos.x < block_size; ++pos.x) {
				for (pos.y = 0; pos.y < block_size; ++pos.y) {
					for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
						const StdVector<int> &indices = mesh.get_side(origin + pos, side);
						const StdVector<int> &block_indices = block_mesh.get_side(pos, side);
						ZN_TEST_ASSERT(indices.size() == block_indices.size());
						for (unsigned int i = 0; i < indices.size(); ++i) {
							const TestMesh::Vertex &vertex = mesh.vertices[indices[i]];
							const TestMesh::Vertex &block_vertex = block_mesh.vertices[block_indices[i]];
							ZN_TEST_ASSERT(vertex.position == block_vertex.position + to_vec3f(origin));
							ZN_TEST_ASSERT(vertex.attributes.uv == block_vertex.attributes.uv);
						}
						if (pos.x == (block_index == 0 ? block_size - 1 : 0) && indices.size() > 6) {
							++split_count_at_border;
						}
					}
				}
			}
		}
	}

	ZN_TEST_ASSERT(split_count_at_border > 0);
}

void test_blocky_connected_textures_shading() {
	const TestLibraries libraries(make_test_models());
	for (const VoxelBuffer::Depth depth : { VoxelBuffer::DEPTH_8_BIT, VoxelBuffer::DEPTH_16_BIT }) {
		for (unsigned int options_index = 0; options_index < 4; ++options_index) {
			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			create_voxels(voxels, Vector3i(8, 9, 10), depth);
			fill_types(voxels, options_index);
			fill_light(voxels);
			MeshingOptions options;
			options.occlusion = (options_index & 1) != 0;
			options.light = (options_index & 2) != 0;
			ZN_TEST_ASSERT(check_mesh(voxels, libraries, options) > 0);
		}
	}
}

void test_blocky_connected_textures_mesh_models() {
	const Ref<ArrayMesh> mesh = make_shuffled_cube_mesh();
	for (int rotation_index = 0; rotation_index < math::ORTHOGONAL_BASIS_COUNT; ++rotation_index) {
		StdVector<Ref<VoxelBlockyModel>> models = make_test_models();
		Ref<VoxelBlockyModelMesh> mesh_model;
		mesh_model.instantiate();
		mesh_model->set_mesh(mesh);
		mesh_model->set_mesh_ortho_rotation_index(rotation_index);
		set_connections(**mesh_model, GROUP_A);
		models[CUBE_A] = mesh_model;

		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(voxels, Vector3i(7, 7, 7), VoxelBuffer::DEPTH_8_BIT);
		fill_types(voxels, rotation_index);
		fill_light(voxels);
		MeshingOptions options;
		options.occlusion = true;
		options.light = true;
		ZN_TEST_ASSERT(check_mesh(voxels, TestLibraries(models), options) > 0);
	}
}

void test_blocky_connected_textures_overlay() {
	const int side_without_base = Cube::SIDE_POSITIVE_Y;
	const Vector3i center(1, 1, 1);
	const Vector3i padded_center(2, 2, 2);

	Ref<StandardMaterial3D> base_material;
	base_material.instantiate();
	Ref<StandardMaterial3D> overlay_material;
	overlay_material.instantiate();

	StdVector<Ref<VoxelBlockyModel>> models = make_test_models();
	models[CUBE_A] = make_overlay_model(base_material, overlay_material, -1);
	models[OTHER_CUBE_A] = make_overlay_model(base_material, overlay_material, side_without_base);
	const TestLibraries libraries(models);

	const blocky::BakedLibrary &baked_library = libraries.library->get_baked_data();
	const blocky::BakedModel::Model &baked_model = baked_library.models[CUBE_A].model;
	ZN_TEST_ASSERT(baked_model.surface_count == 2);
	const int base_index = baked_model.surfaces[0].material_id;
	const int overlay_index = baked_model.surfaces[1].material_id;
	ZN_TEST_ASSERT(base_index != overlay_index);

	// Both models, alone and with a neighbor to join. Triangle counts are the ones of the top side.
	for (const unsigned int id : { CUBE_A, OTHER_CUBE_A }) {
		for (const bool joined : { false, true }) {
			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			create_voxels(voxels, Vector3i(5, 5, 5), VoxelBuffer::DEPTH_8_BIT);
			voxels.set_voxel(id, padded_center, VoxelBuffer::CHANNEL_TYPE);
			if (joined) {
				voxels.set_voxel(id, padded_center + Vector3i(1, 0, 0), VoxelBuffer::CHANNEL_TYPE);
			}
			VoxelMesher::Output output;
			build_mesh(output, voxels, libraries.library, MeshingOptions());
			const TestMesh base_mesh = make_test_mesh(output, voxels.get_size(), base_index);
			const TestMesh overlay_mesh = make_test_mesh(output, voxels.get_size(), overlay_index);
			const unsigned int top = Cube::SIDE_POSITIVE_Y;
			const unsigned int expected_count = joined ? 8 : 2;
			ZN_TEST_ASSERT(overlay_mesh.get_triangle_count(center, top) == expected_count);
			ZN_TEST_ASSERT(base_mesh.get_triangle_count(center, top) == (id == CUBE_A ? expected_count : 0));
		}
	}

	// Check tiles and shading of each surface in various arrangements
	for (unsigned int options_index = 0; options_index < 4; ++options_index) {
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(voxels, Vector3i(8, 8, 8), VoxelBuffer::DEPTH_8_BIT);
		fill_types(voxels, options_index);
		fill_light(voxels);
		MeshingOptions options;
		options.occlusion = (options_index & 1) != 0;
		options.light = (options_index & 2) != 0;

		VoxelMesher::Output output;
		build_mesh(output, voxels, libraries.library, options);
		VoxelMesher::Output reference_output;
		build_mesh(reference_output, voxels, libraries.reference_library, options);
		ZN_TEST_ASSERT(output.collision_surface.positions == reference_output.collision_surface.positions);
		ZN_TEST_ASSERT(output.collision_surface.indices == reference_output.collision_surface.indices);

		const TestMesh base_mesh = make_test_mesh(output, voxels.get_size(), base_index);
		const TestMesh overlay_mesh = make_test_mesh(output, voxels.get_size(), overlay_index);
		const TestMesh reference_base_mesh = make_test_mesh(reference_output, voxels.get_size(), base_index);
		const TestMesh reference_overlay_mesh = make_test_mesh(reference_output, voxels.get_size(), overlay_index);
		ZN_TEST_ASSERT(check_mesh_sides(base_mesh, reference_base_mesh, voxels, libraries) > 0);
		ZN_TEST_ASSERT(check_mesh_sides(overlay_mesh, reference_overlay_mesh, voxels, libraries) > 0);

		// How many sides have both surfaces, indexed by side, then whether they are split
		unsigned int counts[Cube::SIDE_COUNT][2] = {};
		unsigned int overlay_only_count = 0;
		Vector3i pos;
		for (pos.z = 0; pos.z < base_mesh.size.z; ++pos.z) {
			for (pos.x = 0; pos.x < base_mesh.size.x; ++pos.x) {
				for (pos.y = 0; pos.y < base_mesh.size.y; ++pos.y) {
					for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
						if (base_mesh.get_triangle_count(pos, side) > 0) {
							ZN_TEST_ASSERT(has_same_triangles(base_mesh, overlay_mesh, pos, side));
							++counts[side][base_mesh.get_triangle_count(pos, side) > 2 ? 1 : 0];
						} else if (overlay_mesh.get_triangle_count(pos, side) > 0) {
							ZN_TEST_ASSERT(int(side) == side_without_base);
							++overlay_only_count;
						}
					}
				}
			}
		}
		for (const unsigned int (&side_counts)[2] : counts) {
			ZN_TEST_ASSERT(side_counts[0] > 0);
			ZN_TEST_ASSERT(side_counts[1] > 0);
		}
		ZN_TEST_ASSERT(overlay_only_count > 0);
	}
}

void test_blocky_connected_textures_cutout() {
	// Sides partially covered by a neighbor and replaced by a cutout keep the regular tile
	StdVector<Ref<VoxelBlockyModel>> models = make_test_models();
	Ref<VoxelBlockyModelMesh> mesh_model;
	mesh_model.instantiate();
	mesh_model->set_mesh(make_shuffled_cube_mesh());
	mesh_model->set_side_cutout_enabled(true);
	set_connections(**mesh_model, GROUP_A);
	models[CUBE_A] = mesh_model;
	Ref<VoxelBlockyModelCube> half_cube = models[CUBE_WITHOUT_GROUP];
	half_cube->set_height(0.5f);
	const TestLibraries libraries(models);

	const Vector3i padded_size(5, 5, 5);
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, padded_size, VoxelBuffer::DEPTH_8_BIT);
	voxels.set_voxel(CUBE_A, Vector3i(2, 2, 2), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(CUBE_A, Vector3i(3, 2, 2), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(CUBE_WITHOUT_GROUP, Vector3i(2, 2, 3), VoxelBuffer::CHANNEL_TYPE);

	VoxelMesher::Output output;
	build_mesh(output, voxels, libraries.library, MeshingOptions());
	const TestMesh mesh = make_test_mesh(output, padded_size);
	VoxelMesher::Output reference_output;
	build_mesh(reference_output, voxels, libraries.reference_library, MeshingOptions());
	const TestMesh reference_mesh = make_test_mesh(reference_output, padded_size);

	const Vector3i cut_pos(1, 1, 1);
	const unsigned int side = Cube::SIDE_POSITIVE_Z;
	ZN_TEST_ASSERT(is_near(reference_mesh.get_area(cut_pos, side), 0.5f));
	ZN_TEST_ASSERT(is_near(mesh.get_area(cut_pos, side), 0.5f));
	for (const Vector2f point : g_quarter_sample_points) {
		for (const float h : { -1.f, 1.f }) {
			const Vector3f position = get_face_position(side, Vector3f(h * point.x, point.y, 0.f));
			Sample expected;
			Sample sample;
			ZN_TEST_ASSERT(reference_mesh.sample(cut_pos, side, position, expected));
			ZN_TEST_ASSERT(mesh.sample(cut_pos, side, position, sample));
			ZN_TEST_ASSERT(is_near(sample.uv, expected.uv));
		}
	}

	// The side next to it is not cut
	ZN_TEST_ASSERT(mesh.get_triangle_count(Vector3i(2, 1, 1), side) == 8);
}

void test_blocky_connected_textures_unconnected() {
	// Offsets have no effect without a group
	StdVector<Ref<VoxelBlockyModel>> models_without_groups = make_test_models();
	StdVector<Ref<VoxelBlockyModel>> plain_models = make_test_models();
	PackedVector2Array zero_offsets;
	zero_offsets.resize(4);
	zero_offsets.fill(Vector2());
	for (unsigned int i = 0; i < TEST_MODEL_COUNT; ++i) {
		models_without_groups[i]->set_connect_group(0);
		plain_models[i]->set_connect_group(0);
		plain_models[i]->set_connect_uv_offsets(zero_offsets);
	}
	const Ref<VoxelBlockyLibrary> library_without_groups = make_library(models_without_groups);
	const Ref<VoxelBlockyLibrary> plain_library = make_library(plain_models);
	const Ref<VoxelBlockyLibrary> library_with_groups = make_library(make_test_models());

	for (unsigned int options_index = 0; options_index < 4; ++options_index) {
		MeshingOptions options;
		options.occlusion = (options_index & 1) != 0;
		options.light = (options_index & 2) != 0;

		VoxelMesher::Output outputs_per_depth[2];

		for (unsigned int depth_index = 0; depth_index < 2; ++depth_index) {
			const VoxelBuffer::Depth depth = depth_index == 0 ? VoxelBuffer::DEPTH_8_BIT : VoxelBuffer::DEPTH_16_BIT;
			const Vector3i padded_size(8, 8, 8);
			{
				VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
				create_voxels(voxels, padded_size, depth);
				fill_types(voxels, 3);
				fill_light(voxels);
				VoxelMesher::Output plain_output;
				build_mesh(plain_output, voxels, plain_library, options);
				VoxelMesher::Output &output = outputs_per_depth[depth_index];
				build_mesh(output, voxels, library_without_groups, options);
				ZN_TEST_ASSERT(output.surfaces.size() > 0);
				ZN_TEST_ASSERT(has_same_surfaces(output, plain_output));
			}
			{
				// Voxels with a group, but none has a neighbor to join
				VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
				create_voxels(voxels, padded_size, depth);
				fill_light(voxels);
				Vector3i pos;
				for (pos.z = 0; pos.z < padded_size.z; ++pos.z) {
					for (pos.x = 0; pos.x < padded_size.x; ++pos.x) {
						for (pos.y = 0; pos.y < padded_size.y; ++pos.y) {
							if ((pos.x + pos.y + pos.z) % 2 == 0) {
								voxels.set_voxel(CUBE_A, pos, VoxelBuffer::CHANNEL_TYPE);
							}
						}
					}
				}
				VoxelMesher::Output plain_output;
				build_mesh(plain_output, voxels, plain_library, options);
				VoxelMesher::Output output;
				build_mesh(output, voxels, library_with_groups, options);
				ZN_TEST_ASSERT(output.surfaces.size() > 0);
				ZN_TEST_ASSERT(has_same_surfaces(output, plain_output));
			}
		}

		ZN_TEST_ASSERT(has_same_surfaces(outputs_per_depth[0], outputs_per_depth[1]));
	}
}

} // namespace zylann::voxel::tests
