#include "test_blocky_side_connections.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/resource_loader.h"
#include "../../util/godot/classes/resource_saver.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/ortho_basis.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

using namespace blocky;

namespace {

static constexpr uint8_t ALL_SIDES_MASK = 0b111111;

PackedVector2Array make_test_offsets() {
	PackedVector2Array offsets;
	offsets.push_back(Vector2(0.25, 0));
	offsets.push_back(Vector2(0.5, 0));
	offsets.push_back(Vector2(0.75, 0));
	offsets.push_back(Vector2(0, -0.25));
	return offsets;
}

Ref<VoxelBlockyModelCube> make_connected_cube() {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(4, 4));
	cube->set_connect_group(3);
	cube->set_connect_uv_offsets(make_test_offsets());
	return cube;
}

Ref<VoxelBlockyLibrary> make_library(const Ref<VoxelBlockyModel> &model) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	library->add_model(air);
	library->add_model(model);
	library->bake();
	return library;
}

const BakedModel &get_baked_model(const Ref<VoxelBlockyLibrary> &library) {
	return library->get_baked_data().models[1];
}

bool is_connectable(const BakedModel &model, const unsigned int side) {
	return (model.connectable_sides_mask & (1 << side)) != 0;
}

bool has_uv_directions(const BakedModel &model, const Vector3i side, const Vector3i right, const Vector3i up) {
	const BakedModel::SideUVDirections &directions = model.side_uv_directions[Cube::dir_to_side(side)];
	return Cube::g_side_normals[directions.right] == right && Cube::g_side_normals[directions.up] == up;
}

struct ExpectedSide {
	Vector3i side;
	Vector3i right;
	Vector3i up;
};

// Tiles of cubes have their right and up directions there when the cube is not rotated.
const ExpectedSide g_cube_sides[Cube::SIDE_COUNT] = {
	{ Vector3i(1, 0, 0), Vector3i(0, 0, -1), Vector3i(0, 1, 0) }, //
	{ Vector3i(-1, 0, 0), Vector3i(0, 0, 1), Vector3i(0, 1, 0) }, //
	{ Vector3i(0, -1, 0), Vector3i(1, 0, 0), Vector3i(0, 0, 1) }, //
	{ Vector3i(0, 1, 0), Vector3i(-1, 0, 0), Vector3i(0, 0, 1) }, //
	{ Vector3i(0, 0, -1), Vector3i(-1, 0, 0), Vector3i(0, 1, 0) }, //
	{ Vector3i(0, 0, 1), Vector3i(1, 0, 0), Vector3i(0, 1, 0) } //
};

void check_group_and_offsets(const BakedModel &model) {
	ZN_TEST_ASSERT(model.connect_group == 3);
	ZN_TEST_ASSERT(model.connect_uv_offsets[0] == Vector2f(0.25f, 0.f));
	ZN_TEST_ASSERT(model.connect_uv_offsets[1] == Vector2f(0.5f, 0.f));
	ZN_TEST_ASSERT(model.connect_uv_offsets[2] == Vector2f(0.75f, 0.f));
	ZN_TEST_ASSERT(model.connect_uv_offsets[3] == Vector2f(0.f, -0.25f));
}

void check_no_connections(const BakedModel &model) {
	ZN_TEST_ASSERT(model.connect_group == 0);
	ZN_TEST_ASSERT(model.connectable_sides_mask == 0);
	for (const Vector2f offset : model.connect_uv_offsets) {
		ZN_TEST_ASSERT(offset == Vector2f());
	}
	for (const BakedModel::SideUVDirections &directions : model.side_uv_directions) {
		ZN_TEST_ASSERT(directions.right == 0);
		ZN_TEST_ASSERT(directions.up == 0);
	}
}

// Arrays of a full cube having 4 vertices and 6 indices per side, in the order of `Cube::Side`.
Array make_cube_mesh_arrays() {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	Ref<Mesh> mesh = cube->get_preview_mesh();
	return mesh->surface_get_arrays(0);
}

Ref<VoxelBlockyModelMesh> make_connected_mesh_model(const Array &arrays) {
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(mesh);
	model->set_connect_group(3);
	model->set_connect_uv_offsets(make_test_offsets());
	return model;
}

Ref<VoxelBlockyModelMesh> make_connected_mesh_model(const Array &arrays_0, const Array &arrays_1) {
	Ref<VoxelBlockyModelMesh> model = make_connected_mesh_model(arrays_0);
	Ref<ArrayMesh> mesh = model->get_mesh();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays_1);
	return model;
}

} // namespace

void test_blocky_side_connections_properties() {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();

	// Defaults
	PackedVector2Array zero_offsets;
	zero_offsets.resize(4);
	zero_offsets.fill(Vector2());
	ZN_TEST_ASSERT(cube->get_connect_group() == 0);
	ZN_TEST_ASSERT(cube->get_connect_uv_offsets() == zero_offsets);

	cube->set_connect_group(-1);
	ZN_TEST_ASSERT(cube->get_connect_group() == 0);

	const PackedVector2Array offsets = make_test_offsets();
	cube->set_connect_group(3);
	cube->set_connect_uv_offsets(offsets);
	ZN_TEST_ASSERT(cube->get_connect_group() == 3);
	ZN_TEST_ASSERT(cube->get_connect_uv_offsets() == offsets);

	// Wrong sizes print an error and change nothing
	PackedVector2Array too_few_offsets;
	too_few_offsets.push_back(Vector2(1, 1));
	cube->set_connect_uv_offsets(too_few_offsets);
	ZN_TEST_ASSERT(cube->get_connect_uv_offsets() == offsets);
	PackedVector2Array too_many_offsets = make_test_offsets();
	too_many_offsets.push_back(Vector2(1, 1));
	cube->set_connect_uv_offsets(too_many_offsets);
	ZN_TEST_ASSERT(cube->get_connect_uv_offsets() == offsets);

	// Copies
	Ref<VoxelBlockyModel> duplicate = cube->duplicate();
	ZN_TEST_ASSERT(duplicate.is_valid());
	ZN_TEST_ASSERT(duplicate->get_connect_group() == 3);
	ZN_TEST_ASSERT(duplicate->get_connect_uv_offsets() == offsets);

	Ref<VoxelBlockyModelMesh> other_model;
	other_model.instantiate();
	other_model->copy_base_properties_from(**cube);
	ZN_TEST_ASSERT(other_model->get_connect_group() == 3);
	ZN_TEST_ASSERT(other_model->get_connect_uv_offsets() == offsets);

	// Saving and loading a library
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("library.tres");
	Ref<VoxelBlockyLibrary> library = make_library(cube);
	ZN_TEST_ASSERT(zylann::godot::save_resource(library, path) == OK);
	Ref<VoxelBlockyLibrary> loaded_library = zylann::godot::load_resource(path);
	ZN_TEST_ASSERT(loaded_library.is_valid());
	ZN_TEST_ASSERT(loaded_library != library);
	Ref<VoxelBlockyModel> loaded_model = loaded_library->call("get_model", 1);
	ZN_TEST_ASSERT(loaded_model.is_valid());
	ZN_TEST_ASSERT(loaded_model->get_connect_group() == 3);
	ZN_TEST_ASSERT(loaded_model->get_connect_uv_offsets() == offsets);
}

void test_blocky_side_connections_cube() {
	Ref<VoxelBlockyLibrary> library = make_library(make_connected_cube());
	const BakedModel &model = get_baked_model(library);

	check_group_and_offsets(model);
	ZN_TEST_ASSERT(model.connectable_sides_mask == ALL_SIDES_MASK);
	for (const ExpectedSide &expected : g_cube_sides) {
		ZN_TEST_ASSERT(has_uv_directions(model, expected.side, expected.right, expected.up));
	}

	// Air has no group
	check_no_connections(library->get_baked_data().models[0]);
}

void test_blocky_side_connections_rotated_cube() {
	{
		// Turn around X: the top side goes to +Z
		const math::OrthoBasis basis(Vector3i(1, 0, 0), Vector3i(0, 0, 1), Vector3i(0, -1, 0));
		Ref<VoxelBlockyModelCube> cube = make_connected_cube();
		cube->set_mesh_ortho_rotation_index(math::get_index_from_ortho_basis(basis));
		Ref<VoxelBlockyLibrary> library = make_library(cube);
		const BakedModel &model = get_baked_model(library);
		check_group_and_offsets(model);
		ZN_TEST_ASSERT(model.connectable_sides_mask == ALL_SIDES_MASK);
		ZN_TEST_ASSERT(has_uv_directions(model, Vector3i(0, 0, 1), Vector3i(-1, 0, 0), Vector3i(0, -1, 0)));
	}
	for (int rotation_index = 0; rotation_index < math::ORTHOGONAL_BASIS_COUNT; ++rotation_index) {
		const math::OrthoBasis basis = math::get_ortho_basis_from_index(rotation_index);
		Ref<VoxelBlockyModelCube> cube = make_connected_cube();
		cube->set_mesh_ortho_rotation_index(rotation_index);
		Ref<VoxelBlockyLibrary> library = make_library(cube);
		const BakedModel &model = get_baked_model(library);
		ZN_TEST_ASSERT(model.connectable_sides_mask == ALL_SIDES_MASK);
		for (const ExpectedSide &expected : g_cube_sides) {
			ZN_TEST_ASSERT(has_uv_directions(
					model, basis.xform(expected.side), basis.xform(expected.right), basis.xform(expected.up)
			));
		}
	}
}

void test_blocky_side_connections_low_cube() {
	// 0.999 is the closest to 1 the inspector allows
	for (const float height : { 0.5f, 0.999f }) {
		Ref<VoxelBlockyModelCube> cube = make_connected_cube();
		cube->set_height(height);
		Ref<VoxelBlockyLibrary> library = make_library(cube);
		const BakedModel &model = get_baked_model(library);
		// Only the bottom covers a whole face
		ZN_TEST_ASSERT(model.connectable_sides_mask == (1 << Cube::SIDE_NEGATIVE_Y));
		ZN_TEST_ASSERT(has_uv_directions(model, Vector3i(0, -1, 0), Vector3i(1, 0, 0), Vector3i(0, 0, 1)));
	}
}

void test_blocky_side_connections_mesh() {
	{
		Ref<VoxelBlockyLibrary> library = make_library(make_connected_mesh_model(make_cube_mesh_arrays()));
		const BakedModel &model = get_baked_model(library);
		check_group_and_offsets(model);
		ZN_TEST_ASSERT(model.connectable_sides_mask == ALL_SIDES_MASK);
		for (const ExpectedSide &expected : g_cube_sides) {
			ZN_TEST_ASSERT(has_uv_directions(model, expected.side, expected.right, expected.up));
		}
	}
	{
		// Custom UVs
		Array arrays = make_cube_mesh_arrays();
		PackedVector2Array uvs = arrays[Mesh::ARRAY_TEX_UV];
		ZN_TEST_ASSERT(uvs.size() == 4 * Cube::SIDE_COUNT);

		// Turned by 90 degrees: every vertex takes the UV of the next one, so right becomes up and up becomes left
		const unsigned int turned_side = Cube::SIDE_POSITIVE_Z;
		const Vector2 first_uv = uvs[turned_side * 4];
		for (unsigned int i = 0; i < 3; ++i) {
			uvs.set(turned_side * 4 + i, uvs[turned_side * 4 + i + 1]);
		}
		uvs.set(turned_side * 4 + 3, first_uv);

		// Mirrored
		const unsigned int mirrored_side = Cube::SIDE_NEGATIVE_Z;
		for (unsigned int i = 0; i < 4; ++i) {
			const Vector2 uv = uvs[mirrored_side * 4 + i];
			uvs.set(mirrored_side * 4 + i, Vector2(1.0 - uv.x, uv.y));
		}

		// Not aligned with the face
		const unsigned int skewed_side = Cube::SIDE_POSITIVE_Y;
		for (unsigned int i = 0; i < 4; ++i) {
			const Vector2 uv = uvs[skewed_side * 4 + i];
			uvs.set(skewed_side * 4 + i, Vector2(uv.x + 0.2 * uv.y, uv.y));
		}

		// No UVs
		const unsigned int side_without_uvs = Cube::SIDE_NEGATIVE_Y;
		for (unsigned int i = 0; i < 4; ++i) {
			uvs.set(side_without_uvs * 4 + i, Vector2());
		}

		arrays[Mesh::ARRAY_TEX_UV] = uvs;
		Ref<VoxelBlockyLibrary> library = make_library(make_connected_mesh_model(arrays));
		const BakedModel &model = get_baked_model(library);
		ZN_TEST_ASSERT(
				model.connectable_sides_mask == (ALL_SIDES_MASK & ~(1 << skewed_side) & ~(1 << side_without_uvs))
		);
		ZN_TEST_ASSERT(has_uv_directions(model, Vector3i(0, 0, 1), Vector3i(0, -1, 0), Vector3i(1, 0, 0)));
		ZN_TEST_ASSERT(has_uv_directions(model, Vector3i(0, 0, -1), Vector3i(1, 0, 0), Vector3i(0, 1, 0)));
	}
	{
		// Side covering the face with more than one quad: split the last side in two triangles sharing no vertices
		Array arrays = make_cube_mesh_arrays();
		PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
		PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
		PackedVector2Array uvs = arrays[Mesh::ARRAY_TEX_UV];
		PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
		for (unsigned int i = 0; i < 3; ++i) {
			const int index_position = indices.size() - 3 + i;
			const int src_vertex_index = indices[index_position];
			indices.set(index_position, positions.size());
			positions.push_back(positions[src_vertex_index]);
			normals.push_back(normals[src_vertex_index]);
			uvs.push_back(uvs[src_vertex_index]);
		}
		Array split_arrays;
		split_arrays.resize(Mesh::ARRAY_MAX);
		split_arrays[Mesh::ARRAY_VERTEX] = positions;
		split_arrays[Mesh::ARRAY_NORMAL] = normals;
		split_arrays[Mesh::ARRAY_TEX_UV] = uvs;
		split_arrays[Mesh::ARRAY_INDEX] = indices;
		Ref<VoxelBlockyLibrary> library = make_library(make_connected_mesh_model(split_arrays));
		const BakedModel &model = get_baked_model(library);
		ZN_TEST_ASSERT((model.model.full_sides_mask & (1 << Cube::SIDE_POSITIVE_Z)) != 0);
		ZN_TEST_ASSERT(!is_connectable(model, Cube::SIDE_POSITIVE_Z));
		ZN_TEST_ASSERT(is_connectable(model, Cube::SIDE_NEGATIVE_Z));
	}
}

void test_blocky_side_connections_rotated_mesh() {
	const Array arrays = make_cube_mesh_arrays();
	for (int rotation_index = 0; rotation_index < math::ORTHOGONAL_BASIS_COUNT; ++rotation_index) {
		const math::OrthoBasis basis = math::get_ortho_basis_from_index(rotation_index);
		Ref<VoxelBlockyModelMesh> mesh_model = make_connected_mesh_model(arrays);
		mesh_model->set_mesh_ortho_rotation_index(rotation_index);
		Ref<VoxelBlockyLibrary> library = make_library(mesh_model);
		const BakedModel &model = get_baked_model(library);
		ZN_TEST_ASSERT(model.connectable_sides_mask == ALL_SIDES_MASK);
		for (const ExpectedSide &expected : g_cube_sides) {
			ZN_TEST_ASSERT(has_uv_directions(
					model, basis.xform(expected.side), basis.xform(expected.right), basis.xform(expected.up)
			));
		}
	}
}

void test_blocky_side_connections_two_surfaces() {
	const Array base_arrays = make_cube_mesh_arrays();
	const PackedVector2Array base_uvs = base_arrays[Mesh::ARRAY_TEX_UV];
	const PackedInt32Array base_indices = base_arrays[Mesh::ARRAY_INDEX];
	const unsigned int indices_per_side = 6;
	ZN_TEST_ASSERT(base_uvs.size() == 4 * Cube::SIDE_COUNT);
	ZN_TEST_ASSERT(base_indices.size() == indices_per_side * Cube::SIDE_COUNT);

	// Tiles of the overlay have another place and size in its texture
	PackedVector2Array overlay_uvs;
	for (int i = 0; i < base_uvs.size(); ++i) {
		overlay_uvs.push_back(base_uvs[i] * 0.5 + Vector2(0.25, 0.125));
	}
	Array overlay_arrays = base_arrays.duplicate();
	overlay_arrays[Mesh::ARRAY_TEX_UV] = overlay_uvs;
	{
		Ref<VoxelBlockyLibrary> library = make_library(make_connected_mesh_model(base_arrays, overlay_arrays));
		const BakedModel &model = get_baked_model(library);
		check_group_and_offsets(model);
		ZN_TEST_ASSERT(model.model.surface_count == 2);
		ZN_TEST_ASSERT(model.connectable_sides_mask == ALL_SIDES_MASK);
		for (const ExpectedSide &expected : g_cube_sides) {
			ZN_TEST_ASSERT(has_uv_directions(model, expected.side, expected.right, expected.up));
		}
	}

	// Change one side of the overlay in each way
	const unsigned int smaller_side = Cube::SIDE_POSITIVE_X;
	const unsigned int mirrored_side = Cube::SIDE_NEGATIVE_X;
	const unsigned int turned_side = Cube::SIDE_POSITIVE_Y;
	const unsigned int upside_down_side = Cube::SIDE_NEGATIVE_Y;
	const unsigned int empty_side = Cube::SIDE_NEGATIVE_Z;

	PackedVector3Array positions = base_arrays[Mesh::ARRAY_VERTEX];
	const Vector3 face_center = Vector3(0.5, 0.5, 0.5) + Vector3(Cube::g_side_normals[smaller_side]) * 0.5;
	for (unsigned int i = smaller_side * 4; i < smaller_side * 4 + 4; ++i) {
		positions.set(i, face_center + (positions[i] - face_center) * 0.5);
	}

	PackedVector2Array uvs = overlay_uvs;
	real_t mirrored_u_sum = 0;
	for (unsigned int i = 0; i < 4; ++i) {
		mirrored_u_sum += overlay_uvs[mirrored_side * 4 + i].x;
	}
	for (unsigned int i = 0; i < 4; ++i) {
		const Vector2 uv = overlay_uvs[mirrored_side * 4 + i];
		uvs.set(mirrored_side * 4 + i, Vector2(0.5 * mirrored_u_sum - uv.x, uv.y));
		// Vertices go around the side
		uvs.set(turned_side * 4 + i, overlay_uvs[turned_side * 4 + (i + 1) % 4]);
		uvs.set(upside_down_side * 4 + i, overlay_uvs[upside_down_side * 4 + (i + 2) % 4]);
	}

	PackedInt32Array indices;
	for (unsigned int i = 0; i < indices_per_side * Cube::SIDE_COUNT; ++i) {
		if (i / indices_per_side != empty_side) {
			indices.push_back(base_indices[i]);
		}
	}

	Array changed_arrays = base_arrays.duplicate();
	changed_arrays[Mesh::ARRAY_VERTEX] = positions;
	changed_arrays[Mesh::ARRAY_TEX_UV] = uvs;
	changed_arrays[Mesh::ARRAY_INDEX] = indices;

	const uint8_t expected_mask = (1 << empty_side) | (1 << Cube::SIDE_POSITIVE_Z);

	// The order of surfaces does not matter
	for (unsigned int changed_surface = 0; changed_surface < 2; ++changed_surface) {
		Ref<VoxelBlockyLibrary> library = make_library(
				changed_surface == 0 ? make_connected_mesh_model(changed_arrays, base_arrays)
									 : make_connected_mesh_model(base_arrays, changed_arrays)
		);
		const BakedModel &model = get_baked_model(library);
		ZN_TEST_ASSERT(model.model.surface_count == 2);
		for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
			const unsigned int index_count = model.model.sides_surfaces[side][changed_surface].indices.size();
			ZN_TEST_ASSERT(index_count == (side == empty_side ? 0 : indices_per_side));
		}
		ZN_TEST_ASSERT(model.connectable_sides_mask == expected_mask);
		for (const ExpectedSide &expected : g_cube_sides) {
			if (is_connectable(model, Cube::dir_to_side(expected.side))) {
				ZN_TEST_ASSERT(has_uv_directions(model, expected.side, expected.right, expected.up));
			}
		}
	}
	{
		// Mirrored and turned sides connect if they are the same in both surfaces
		Ref<VoxelBlockyLibrary> library = make_library(make_connected_mesh_model(changed_arrays, changed_arrays));
		const BakedModel &model = get_baked_model(library);
		ZN_TEST_ASSERT(model.connectable_sides_mask == (ALL_SIDES_MASK & ~(1 << smaller_side) & ~(1 << empty_side)));
	}
}

void test_blocky_side_connections_rebake() {
	Ref<VoxelBlockyModelCube> cube = make_connected_cube();
	Ref<VoxelBlockyLibrary> library = make_library(cube);
	ZN_TEST_ASSERT(get_baked_model(library).connectable_sides_mask == ALL_SIDES_MASK);

	// A lower cube must not keep the sides of the full one
	cube->set_height(0.5f);
	library->bake();
	ZN_TEST_ASSERT(get_baked_model(library).connectable_sides_mask == (1 << Cube::SIDE_NEGATIVE_Y));

	cube->set_connect_group(0);
	library->bake();
	check_no_connections(get_baked_model(library));

	// Fluids never connect, even in place of a model that did
	cube->set_connect_group(3);
	library->bake();
	ZN_TEST_ASSERT(get_baked_model(library).connect_group == 3);
	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	Ref<VoxelBlockyModelFluid> fluid_model;
	fluid_model.instantiate();
	fluid_model->set_fluid(fluid);
	fluid_model->set_connect_group(3);
	fluid_model->set_connect_uv_offsets(make_test_offsets());
	Array models = library->get("models");
	models[1] = fluid_model;
	library->set("models", models);
	library->bake();
	check_no_connections(get_baked_model(library));
}

} // namespace zylann::voxel::tests
