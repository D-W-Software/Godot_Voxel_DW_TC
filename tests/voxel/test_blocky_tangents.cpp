#include "test_blocky_tangents.h"
#include "../../constants/cube_tables.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/box_mesh.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/conv.h"
#include "../../util/math/ortho_basis.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

using namespace blocky;

namespace {

struct Vertex {
	Vector3f position;
	Vector3f normal;
	Vector2f uv;
	Vector3f tangent;
	float tangent_sign = 0.f;
};

bool is_near(const Vector3f a, const Vector3f b) {
	// False with NaN
	return math::distance_squared(a, b) < 0.00001f;
}

bool is_near(const Vector2f a, const Vector2f b) {
	return math::distance_squared(a, b) < 0.0000001f;
}

bool is_valid_tangent(const Vertex &vertex) {
	// All comparisons are false with NaN
	return math::abs(math::length_squared(vertex.tangent) - 1.f) < 0.001f &&
			math::abs(math::dot(vertex.tangent, vertex.normal)) < 0.001f &&
			(vertex.tangent_sign == 1.f || vertex.tangent_sign == -1.f);
}

void append_vertices(
		StdVector<Vertex> &dst,
		const StdVector<Vector3f> &positions,
		const StdVector<Vector2f> &uvs,
		const StdVector<float> &tangents
) {
	ZN_TEST_ASSERT(uvs.size() == positions.size());
	ZN_TEST_ASSERT(tangents.size() == positions.size() * 4);
	for (unsigned int i = 0; i < positions.size(); ++i) {
		Vertex vertex;
		vertex.position = positions[i];
		vertex.uv = uvs[i];
		vertex.tangent = Vector3f(tangents[i * 4], tangents[i * 4 + 1], tangents[i * 4 + 2]);
		vertex.tangent_sign = tangents[i * 4 + 3];
		dst.push_back(vertex);
	}
}

// Gets vertices of the first surface of a model, those on sides included. All of them must have a valid tangent.
StdVector<Vertex> get_baked_vertices(const BakedModel &model) {
	StdVector<Vertex> vertices;
	const BakedModel::Surface &surface = model.model.surfaces[0];
	append_vertices(vertices, surface.positions, surface.uvs, surface.tangents);
	for (unsigned int i = 0; i < vertices.size(); ++i) {
		vertices[i].normal = surface.normals[i];
	}
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		const BakedModel::SideSurface &side_surface = model.model.sides_surfaces[side][0];
		const unsigned int begin = vertices.size();
		append_vertices(vertices, side_surface.positions, side_surface.uvs, side_surface.tangents);
		for (unsigned int i = begin; i < vertices.size(); ++i) {
			vertices[i].normal = to_vec3f(Cube::g_side_normals[side]);
		}
	}
	for (const Vertex &vertex : vertices) {
		ZN_TEST_ASSERT(is_valid_tangent(vertex));
	}
	return vertices;
}

Array make_arrays(const StdVector<Vertex> &vertices, const PackedInt32Array &indices) {
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	for (const Vertex &vertex : vertices) {
		positions.push_back(to_vec3(vertex.position));
		normals.push_back(to_vec3(vertex.normal));
		uvs.push_back(Vector2(vertex.uv.x, vertex.uv.y));
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = positions;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	arrays[Mesh::ARRAY_INDEX] = indices;
	return arrays;
}

PackedInt32Array make_quad_indices() {
	PackedInt32Array indices;
	const int quad_indices[6] = { 0, 1, 2, 0, 2, 3 };
	for (const int i : quad_indices) {
		indices.push_back(i);
	}
	return indices;
}

// In the order bottom-left, top-left, top-right, bottom-right
struct QuadUVs {
	Vector2f values[4];
};

// Quad in the middle of the voxel, facing +Z
Array make_quad_arrays(const QuadUVs &uvs) {
	FixedArray<Vector3f, 4> positions;
	positions[0] = Vector3f(0.1f, 0.1f, 0.5f);
	positions[1] = Vector3f(0.1f, 0.9f, 0.5f);
	positions[2] = Vector3f(0.9f, 0.9f, 0.5f);
	positions[3] = Vector3f(0.9f, 0.1f, 0.5f);
	StdVector<Vertex> vertices;
	for (unsigned int i = 0; i < 4; ++i) {
		Vertex vertex;
		vertex.position = positions[i];
		vertex.normal = Vector3f(0.f, 0.f, 1.f);
		vertex.uv = uvs.values[i];
		vertices.push_back(vertex);
	}
	return make_arrays(vertices, make_quad_indices());
}

PackedFloat32Array make_quad_tangents(const Vector3f tangent, const float sign) {
	PackedFloat32Array tangents;
	for (unsigned int i = 0; i < 4; ++i) {
		tangents.push_back(tangent.x);
		tangents.push_back(tangent.y);
		tangents.push_back(tangent.z);
		tangents.push_back(sign);
	}
	return tangents;
}

Ref<VoxelBlockyModelMesh> make_mesh_model(const Array &arrays, const unsigned int rotation) {
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(mesh);
	model->set_mesh_ortho_rotation_index(rotation);
	return model;
}

Ref<VoxelBlockyLibrary> make_library(const StdVector<Ref<VoxelBlockyModel>> &models, const bool bake_tangents) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->set_bake_tangents(bake_tangents);
	for (const Ref<VoxelBlockyModel> &model : models) {
		library->add_model(model);
	}
	library->bake();
	return library;
}

StdVector<Vertex> bake_vertices(const Ref<VoxelBlockyModel> &model) {
	StdVector<Ref<VoxelBlockyModel>> models;
	models.push_back(model);
	Ref<VoxelBlockyLibrary> library = make_library(models, true);
	return get_baked_vertices(library->get_baked_data().models[0]);
}

Vector3f rotate(const Vector3f v, const unsigned int rotation) {
	const math::OrthoBasis basis = math::get_ortho_basis_from_index(rotation);
	return Basis3f(to_vec3f(basis.x), to_vec3f(basis.y), to_vec3f(basis.z)).xform(v);
}

// Checks that vertices are the same in any order
void check_same_vertices(const StdVector<Vertex> &vertices, const StdVector<Vertex> &expected_vertices) {
	ZN_TEST_ASSERT(vertices.size() == expected_vertices.size());
	for (const Vertex &expected : expected_vertices) {
		bool found = false;
		for (const Vertex &vertex : vertices) {
			if (is_near(vertex.position, expected.position) && is_near(vertex.normal, expected.normal)) {
				ZN_TEST_ASSERT(is_near(vertex.uv, expected.uv));
				ZN_TEST_ASSERT(is_near(vertex.tangent, expected.tangent));
				ZN_TEST_ASSERT(vertex.tangent_sign == expected.tangent_sign);
				found = true;
			}
		}
		ZN_TEST_ASSERT(found);
	}
}

// Checks that all vertices of a quad have the same tangent, in all rotations of the model
void check_quad(const Array &arrays, const Vector3f expected_tangent, const float expected_sign) {
	for (unsigned int rotation = 0; rotation < math::ORTHOGONAL_BASIS_COUNT; ++rotation) {
		const StdVector<Vertex> vertices = bake_vertices(make_mesh_model(arrays, rotation));
		ZN_TEST_ASSERT(vertices.size() == 4);
		for (const Vertex &vertex : vertices) {
			ZN_TEST_ASSERT(is_near(vertex.tangent, rotate(expected_tangent, rotation)));
			ZN_TEST_ASSERT(vertex.tangent_sign == expected_sign);
		}
	}
}

void check_quad(const QuadUVs &uvs, const Vector3f expected_tangent, const float expected_sign) {
	check_quad(make_quad_arrays(uvs), expected_tangent, expected_sign);
}

} // namespace

void test_blocky_tangents_box() {
	// Compare with the tangents Godot gives to its own box
	Ref<BoxMesh> box;
	box.instantiate();
	Array arrays = box->surface_get_arrays(0);
	PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
	for (int i = 0; i < positions.size(); ++i) {
		positions.set(i, positions[i] + Vector3(0.5, 0.5, 0.5));
	}
	arrays[Mesh::ARRAY_VERTEX] = positions;

	const StdVector<Vertex> expected_vertices = bake_vertices(make_mesh_model(arrays, 0));
	ZN_TEST_ASSERT(expected_vertices.size() == 24);
	arrays[Mesh::ARRAY_TANGENT] = Variant();
	check_same_vertices(bake_vertices(make_mesh_model(arrays, 0)), expected_vertices);
}

void test_blocky_tangents_rotated_cube() {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	// Small tiles, so UVs have a small area
	cube->set_atlas_size_in_tiles(Vector2i(256, 256));
	cube->set_tile(VoxelBlockyModel::SIDE_POSITIVE_X, Vector2i(255, 255));
	// The preview has no tangents
	const Array arrays = cube->get_preview_mesh()->surface_get_arrays(0);

	for (unsigned int rotation = 0; rotation < math::ORTHOGONAL_BASIS_COUNT; ++rotation) {
		cube->set_mesh_ortho_rotation_index(rotation);
		const StdVector<Vertex> expected_vertices = bake_vertices(cube);
		ZN_TEST_ASSERT(expected_vertices.size() == 24);
		check_same_vertices(bake_vertices(make_mesh_model(arrays, rotation)), expected_vertices);
	}
}

void test_blocky_tangents_mirrored_uvs() {
	const Vector2f a(0.f, 1.f);
	const Vector2f b(0.f, 0.f);
	const Vector2f c(1.f, 0.f);
	const Vector2f d(1.f, 1.f);
	const Vector3f right(1.f, 0.f, 0.f);
	const Vector3f up(0.f, 1.f, 0.f);

	check_quad({ a, b, c, d }, right, 1.f);
	// Mirrored horizontally
	check_quad({ d, c, b, a }, -right, -1.f);
	// Mirrored vertically
	check_quad({ b, a, d, c }, right, -1.f);
	// Rotated by a half turn
	check_quad({ c, d, a, b }, -right, 1.f);
	// Rotated by a quarter turn
	check_quad({ b, c, d, a }, up, 1.f);
	// Rotated by a quarter turn and mirrored
	check_quad({ a, d, c, b }, up, -1.f);
}

void test_blocky_tangents_kept_from_mesh() {
	// Tangents of the mesh are used even if they don't follow UVs, from which (1, 0, 0) and 1 would be generated
	Array arrays = make_quad_arrays({ Vector2f(0.f, 1.f), Vector2f(0.f, 0.f), Vector2f(1.f, 0.f), Vector2f(1.f, 1.f) });
	const Vector3f tangent(0.f, 1.f, 0.f);
	arrays[Mesh::ARRAY_TANGENT] = make_quad_tangents(tangent, -1.f);
	check_quad(arrays, tangent, -1.f);
}

void test_blocky_tangents_shared_vertices() {
	// Two slopes sharing the vertices of the ridge, where the normal goes up
	const float s = Math::sqrt(0.5f);
	StdVector<Vertex> vertices;
	FixedArray<Vector3f, 6> positions;
	positions[0] = Vector3f(0.1f, 0.1f, 0.9f);
	positions[1] = Vector3f(0.1f, 0.1f, 0.1f);
	positions[2] = Vector3f(0.5f, 0.5f, 0.1f);
	positions[3] = Vector3f(0.5f, 0.5f, 0.9f);
	positions[4] = Vector3f(0.9f, 0.1f, 0.1f);
	positions[5] = Vector3f(0.9f, 0.1f, 0.9f);
	for (const Vector3f position : positions) {
		Vertex vertex;
		vertex.position = position;
		vertex.normal = position.x < 0.4f ? Vector3f(-s, s, 0.f)
				: position.x > 0.6f		  ? Vector3f(s, s, 0.f)
										  : Vector3f(0.f, 1.f, 0.f);
		vertex.uv = Vector2f(position.x, position.z);
		vertices.push_back(vertex);
	}
	PackedInt32Array indices = make_quad_indices();
	const int other_quad_indices[6] = { 3, 2, 4, 3, 4, 5 };
	for (const int i : other_quad_indices) {
		indices.push_back(i);
	}

	const StdVector<Vertex> baked_vertices = bake_vertices(make_mesh_model(make_arrays(vertices, indices), 0));
	ZN_TEST_ASSERT(baked_vertices.size() == 6);
	for (const Vertex &vertex : baked_vertices) {
		const Vector3f expected_tangent = vertex.position.x < 0.4f ? Vector3f(s, s, 0.f)
				: vertex.position.x > 0.6f						   ? Vector3f(s, -s, 0.f)
																   : Vector3f(1.f, 0.f, 0.f);
		ZN_TEST_ASSERT(is_near(vertex.tangent, expected_tangent));
		ZN_TEST_ASSERT(vertex.tangent_sign == 1.f);
	}
}

void test_blocky_tangents_uvs_without_area() {
	const Vector2f p(0.3f, 0.7f);
	const QuadUVs uvs_without_area[] = {
		// All the same
		{ p, p, p, p },
		// On a line which is not aligned with an axis
		{ Vector2f(0.1f, 0.1f), Vector2f(0.2f, 0.2f), Vector2f(0.3f, 0.3f), Vector2f(0.7f, 0.7f) },
	};
	for (const QuadUVs &uvs : uvs_without_area) {
		for (unsigned int rotation = 0; rotation < math::ORTHOGONAL_BASIS_COUNT; ++rotation) {
			// The direction doesn't matter, `bake_vertices` checks that tangents are valid
			ZN_TEST_ASSERT(bake_vertices(make_mesh_model(make_quad_arrays(uvs), rotation)).size() == 4);
		}
	}

	// No UVs at all
	Array arrays_without_uvs = make_quad_arrays(uvs_without_area[0]);
	arrays_without_uvs[Mesh::ARRAY_TEX_UV] = Variant();
	ZN_TEST_ASSERT(bake_vertices(make_mesh_model(arrays_without_uvs, 0)).size() == 4);

	// The second triangle has no area: shared vertices get the tangent of the first one
	const QuadUVs half_uvs = { Vector2f(1.f, 1.f), Vector2f(1.f, 0.f), Vector2f(0.f, 0.f), Vector2f(0.f, 0.f) };
	const StdVector<Vertex> vertices = bake_vertices(make_mesh_model(make_quad_arrays(half_uvs), 0));
	ZN_TEST_ASSERT(vertices.size() == 4);
	for (const Vertex &vertex : vertices) {
		if (vertex.position.x < 0.5f || vertex.position.y > 0.5f) {
			ZN_TEST_ASSERT(is_near(vertex.tangent, Vector3f(-1.f, 0.f, 0.f)));
			ZN_TEST_ASSERT(vertex.tangent_sign == -1.f);
		}
	}
}

void test_blocky_tangents_mixed_models() {
	enum ModelID { //
		AIR = 0,
		CUBE,
		MESH_WITH_TANGENTS,
		MESH_WITHOUT_TANGENTS,
		INNER_MESH_WITHOUT_TANGENTS,
		FLUID,
		MODEL_COUNT
	};

	// All of them have the default material, so they end up in the same surface
	StdVector<Ref<VoxelBlockyModel>> models;
	models.resize(MODEL_COUNT);
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	models[AIR] = air;
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	models[CUBE] = cube;
	const Vector2f p(0.f, 0.f);
	Array arrays = make_quad_arrays({ p, p, p, p });
	models[INNER_MESH_WITHOUT_TANGENTS] = make_mesh_model(arrays, 0);
	arrays[Mesh::ARRAY_TANGENT] = make_quad_tangents(Vector3f(0.f, 1.f, 0.f), -1.f);
	models[MESH_WITH_TANGENTS] = make_mesh_model(arrays, 0);
	models[MESH_WITHOUT_TANGENTS] = make_mesh_model(cube->get_preview_mesh()->surface_get_arrays(0), 0);
	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	Ref<VoxelBlockyModelFluid> fluid_model;
	fluid_model.instantiate();
	fluid_model->set_fluid(fluid);
	models[FLUID] = fluid_model;

	const unsigned int model_pairs[][2] = {
		{ MESH_WITH_TANGENTS, MESH_WITHOUT_TANGENTS }, //
		{ MESH_WITHOUT_TANGENTS, INNER_MESH_WITHOUT_TANGENTS }, //
		{ CUBE, INNER_MESH_WITHOUT_TANGENTS }, //
		{ CUBE, FLUID }, //
		{ MESH_WITH_TANGENTS, FLUID } //
	};

	for (const bool bake_tangents : { true, false }) {
		Ref<VoxelMesherBlocky> mesher;
		mesher.instantiate();
		mesher->set_library(make_library(models, bake_tangents));

		for (const unsigned int (&pair)[2] : model_pairs) {
			// Both orders, because the mesher appends vertices voxel by voxel
			for (unsigned int first = 0; first < 2; ++first) {
				VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
				voxels.create(Vector3i(6, 6, 6));
				// In the corners of the block, so there are LOD skirts
				voxels.set_voxel(pair[first], Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE);
				voxels.set_voxel(pair[1 - first], Vector3i(4, 4, 4), VoxelBuffer::CHANNEL_TYPE);

				for (uint8_t lod_index = 0; lod_index < 2; ++lod_index) {
					VoxelMesher::Output output;
					const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), lod_index, true };
					mesher->build(output, input);

					ZN_TEST_ASSERT(output.surfaces.size() == 1);
					const Array &mesh_arrays = output.surfaces[0].arrays;
					const PackedVector3Array positions = mesh_arrays[Mesh::ARRAY_VERTEX];
					const PackedVector3Array normals = mesh_arrays[Mesh::ARRAY_NORMAL];
					ZN_TEST_ASSERT(positions.size() > 0);
					ZN_TEST_ASSERT(normals.size() == positions.size());

					if (!bake_tangents) {
						ZN_TEST_ASSERT(mesh_arrays[Mesh::ARRAY_TANGENT].get_type() == Variant::NIL);
						continue;
					}
					const PackedFloat32Array mesh_tangents = mesh_arrays[Mesh::ARRAY_TANGENT];
					ZN_TEST_ASSERT(mesh_tangents.size() == positions.size() * 4);
					for (int i = 0; i < positions.size(); ++i) {
						Vertex vertex;
						vertex.normal = to_vec3f(normals[i]);
						vertex.tangent =
								Vector3f(mesh_tangents[i * 4], mesh_tangents[i * 4 + 1], mesh_tangents[i * 4 + 2]);
						vertex.tangent_sign = mesh_tangents[i * 4 + 3];
						ZN_TEST_ASSERT(is_valid_tangent(vertex));
					}
				}
			}
		}
	}
}

} // namespace zylann::voxel::tests
