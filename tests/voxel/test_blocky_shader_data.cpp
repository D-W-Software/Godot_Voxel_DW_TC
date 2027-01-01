#include "test_blocky_shader_data.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_light.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/rendering_server.h"
#include "../../util/godot/classes/standard_material_3d.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/math/conv.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

namespace {

enum TestModelID { //
	AIR = 0,
	CUBE,
	TINTED_CUBE,
	MESH,
	FLUID,
	FLOWING_FLUID,
	CONNECTED_CUBE,
	OTHER_CONNECTED_CUBE,
	CUTOUT_MESH,
	HALF_CUBE,
	OCCLUDER,
	TEST_MODEL_COUNT
};

// Each model has a different number, and is only placed once in the tests that use it to find the voxel of a vertex.
const int g_shader_data[TEST_MODEL_COUNT] = { 0, 1, 255, 256, 0x1234, 0xabcd, 65535, 0xff00, 40000, 0, 0 };
const int g_light_emissions[TEST_MODEL_COUNT] = { 0, 0, 15, 1, 8, 7, 3, 14, 5, 2, 0 };

constexpr float OFFSET_STEP = 1.f / 64.f;
constexpr float MAX_OFFSET = 127.f / 64.f;
constexpr float EPSILON = 0.00001f;

const Vector3i g_padded_size(12, 8, 12);

Ref<ArrayMesh> make_triangles_mesh(Span<const Vector3> triangles) {
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedInt32Array indices;
	for (unsigned int i = 0; i < triangles.size(); ++i) {
		positions.push_back(triangles[i]);
		normals.push_back(Vector3(0, 1, 0));
		uvs.push_back(Vector2(triangles[i].x, triangles[i].z));
		indices.push_back(i);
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

// One triangle on the top side, two inside, without symmetry
Ref<ArrayMesh> make_mesh_with_inner_geometry() {
	const Vector3 triangles[] = {
		Vector3(0, 1, 0), //
		Vector3(1, 1, 0), //
		Vector3(0, 1, 1), //
		Vector3(0.25, 0.25, 0.125), //
		Vector3(0.75, 0.5, 0.25), //
		Vector3(0.5, 0.75, 0.75), //
		Vector3(0.1, 0.2, 0.3), //
		Vector3(0.4, 0.6, 0.7), //
		Vector3(0.9, 0.3, 0.8) //
	};
	return make_triangles_mesh(Span<const Vector3>(triangles, 9));
}

Ref<VoxelBlockyModelCube> make_cube() {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(16, 16));
	return cube;
}

Ref<VoxelBlockyLibrary> make_library() {
	StdVector<Ref<VoxelBlockyModel>> models;
	models.resize(TEST_MODEL_COUNT);

	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	models[AIR] = air;

	models[CUBE] = make_cube();
	models[TINTED_CUBE] = make_cube();
	models[TINTED_CUBE]->set_color(Color(0.5f, 0.75f, 1.f));

	Ref<VoxelBlockyModelMesh> mesh_model;
	mesh_model.instantiate();
	mesh_model->set_mesh(make_mesh_with_inner_geometry());
	mesh_model->set_mesh_ortho_rotation_index(5);
	models[MESH] = mesh_model;

	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	for (const TestModelID id : { FLUID, FLOWING_FLUID }) {
		Ref<VoxelBlockyModelFluid> fluid_model;
		fluid_model.instantiate();
		fluid_model->set_fluid(fluid);
		fluid_model->set_level(id == FLUID ? 7 : 3);
		// Draws it below and next to solid models
		fluid_model->set_transparency_index(1);
		models[id] = fluid_model;
	}

	PackedVector2Array uv_offsets;
	for (unsigned int i = 1; i < 5; ++i) {
		uv_offsets.push_back(Vector2(i / 16.f, 0.f));
	}
	for (const TestModelID id : { CONNECTED_CUBE, OTHER_CONNECTED_CUBE }) {
		models[id] = make_cube();
		models[id]->set_connect_group(1);
		models[id]->set_connect_uv_offsets(uv_offsets);
	}

	Ref<VoxelBlockyModelMesh> cutout_mesh;
	cutout_mesh.instantiate();
	cutout_mesh->set_mesh(make_cube()->get_preview_mesh());
	cutout_mesh->set_side_cutout_enabled(true);
	models[CUTOUT_MESH] = cutout_mesh;

	Ref<VoxelBlockyModelCube> half_cube = make_cube();
	half_cube->set_height(0.5f);
	models[HALF_CUBE] = half_cube;

	models[OCCLUDER] = make_cube();

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	// Fluids have no tangents, and share the material of other models here
	library->set_bake_tangents(false);
	for (unsigned int id = 0; id < models.size(); ++id) {
		models[id]->set_shader_data(g_shader_data[id]);
		models[id]->set_light_emission(g_light_emissions[id]);
		library->add_model(models[id]);
	}
	library->bake();
	return library;
}

struct PlacedModel {
	TestModelID id;
	// In the padded buffer
	Vector3i position;
};

// Models with shader data. `HALF_CUBE` and `OCCLUDER` have none and are not checked.
const PlacedModel g_placed_models[] = {
	// Next to each other, so they occlude each other's edges
	{ CUBE, Vector3i(2, 2, 2) },
	{ TINTED_CUBE, Vector3i(3, 3, 3) },
	{ MESH, Vector3i(6, 2, 2) },
	{ FLUID, Vector3i(9, 2, 2) },
	{ FLOWING_FLUID, Vector3i(9, 2, 3) },
	{ CONNECTED_CUBE, Vector3i(3, 2, 7) },
	{ OTHER_CONNECTED_CUBE, Vector3i(4, 2, 7) },
	{ CUTOUT_MESH, Vector3i(8, 2, 8) }
};

void create_voxels(VoxelBuffer &voxels, const Vector3i size, const VoxelBuffer::Depth depth) {
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, depth);
	voxels.set_channel_depth(light::CHANNEL, VoxelBuffer::DEPTH_8_BIT);
	voxels.create(size);
}

void create_test_voxels(VoxelBuffer &voxels, const VoxelBuffer::Depth depth) {
	create_voxels(voxels, g_padded_size, depth);
	for (const PlacedModel &placed_model : g_placed_models) {
		voxels.set_voxel(placed_model.id, placed_model.position, VoxelBuffer::CHANNEL_TYPE);
	}
	// Cuts a side of `CUTOUT_MESH`
	voxels.set_voxel(HALF_CUBE, Vector3i(8, 2, 9), VoxelBuffer::CHANNEL_TYPE);
	// Darkens a side split by connected textures
	voxels.set_voxel(OCCLUDER, Vector3i(3, 3, 8), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(light::pack(12, 3), Vector3i(3, 3, 7), light::CHANNEL);
}

struct MeshingOptions {
	bool shader_data = true;
	bool occlusion = true;
	bool occlusion_in_color = true;
	bool light = false;
	uint8_t lod_index = 0;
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
	mesher->set_shader_data_enabled(options.shader_data);
	mesher->set_occlusion_in_color(options.occlusion_in_color);
	const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), options.lod_index, true };
	mesher->build(output, input);
}

struct Vertex {
	Vector3f position;
	Vector3f normal;
	Color color;
	// As a shader gets them
	int shader_data;
	float occlusion;
	float light_emission;
	Vector3f center_offset;
};

float decode_unorm(const uint8_t v) {
	return static_cast<float>(v) / 255.f;
}

float decode_snorm(const uint8_t v) {
	return math::max(static_cast<float>(static_cast<int8_t>(v)) / 127.f, -1.f);
}

// Gets the vertices of all surfaces. Custom attributes are read back from a mesh, with the format given to Godot.
StdVector<Vertex> get_vertices(const VoxelMesher::Output &output) {
	const uint32_t format1 = (output.mesh_flags >> Mesh::ARRAY_FORMAT_CUSTOM1_SHIFT) & Mesh::ARRAY_FORMAT_CUSTOM_MASK;
	const uint32_t format2 = (output.mesh_flags >> Mesh::ARRAY_FORMAT_CUSTOM2_SHIFT) & Mesh::ARRAY_FORMAT_CUSTOM_MASK;
	ZN_TEST_ASSERT(format1 == RenderingServerEnums::ARRAY_CUSTOM_RGBA8_UNORM);
	ZN_TEST_ASSERT(format2 == RenderingServerEnums::ARRAY_CUSTOM_RGBA8_SNORM);

	StdVector<Vertex> vertices;
	for (const VoxelMesher::Output::Surface &surface : output.surfaces) {
		const PackedColorArray colors = surface.arrays[Mesh::ARRAY_COLOR];

		Ref<ArrayMesh> mesh;
		mesh.instantiate();
		mesh->add_surface_from_arrays(output.primitive_type, surface.arrays, Array(), Dictionary(), output.mesh_flags);
		ZN_TEST_ASSERT(mesh->get_surface_count() == 1);
		const Array arrays = mesh->surface_get_arrays(0);
		const PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
		const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
		ZN_TEST_ASSERT(arrays[Mesh::ARRAY_CUSTOM1].get_type() == Variant::PACKED_BYTE_ARRAY);
		ZN_TEST_ASSERT(arrays[Mesh::ARRAY_CUSTOM2].get_type() == Variant::PACKED_BYTE_ARRAY);
		const PackedByteArray custom1 = arrays[Mesh::ARRAY_CUSTOM1];
		const PackedByteArray custom2 = arrays[Mesh::ARRAY_CUSTOM2];
		ZN_TEST_ASSERT(colors.size() == positions.size());
		ZN_TEST_ASSERT(custom1.size() == positions.size() * 4);
		ZN_TEST_ASSERT(custom2.size() == positions.size() * 4);

		for (int i = 0; i < positions.size(); ++i) {
			Vertex vertex;
			vertex.position = to_vec3f(positions[i]);
			vertex.normal = to_vec3f(normals[i]);
			vertex.color = colors[i];
			// Same calculation as in the documentation
			vertex.shader_data = static_cast<int>(
					Math::round(decode_unorm(custom1[i * 4]) * 255.f) +
					Math::round(decode_unorm(custom1[i * 4 + 1]) * 255.f) * 256.f
			);
			vertex.occlusion = decode_unorm(custom1[i * 4 + 2]);
			vertex.light_emission = decode_unorm(custom1[i * 4 + 3]);
			vertex.center_offset = Vector3f(
										   decode_snorm(custom2[i * 4]),
										   decode_snorm(custom2[i * 4 + 1]),
										   decode_snorm(custom2[i * 4 + 2])
								   ) *
					MAX_OFFSET;
			ZN_TEST_ASSERT(custom2[i * 4 + 3] == 0);
			vertices.push_back(vertex);
		}
	}
	return vertices;
}

bool is_near(const float a, const float b, const float max_distance) {
	return Math::abs(a - b) <= max_distance;
}

bool is_near(const Vector3f a, const Vector3f b, const float max_distance) {
	return is_near(a.x, b.x, max_distance) && is_near(a.y, b.y, max_distance) && is_near(a.z, b.z, max_distance);
}

// Positions of the vertices are in the mesh, before LOD scaling
void check_vertex(const Vertex &vertex, const PlacedModel &placed_model, const float lod_scale) {
	ZN_TEST_ASSERT(is_near(vertex.light_emission, g_light_emissions[placed_model.id] / 15.f, EPSILON));
	const Vector3f center = to_vec3f(placed_model.position - Vector3iUtil::create(VoxelMesherBlocky::PADDING)) +
			Vector3f(0.5f, 0.5f, 0.5f);
	const Vector3f position = vertex.position * (1.f / lod_scale);
	// Offsets are rounded to the nearest step
	ZN_TEST_ASSERT(is_near(position + vertex.center_offset, center, 0.5f * OFFSET_STEP + EPSILON));
	if (placed_model.id == CUBE || placed_model.id == CONNECTED_CUBE) {
		ZN_TEST_ASSERT(is_near(position + vertex.center_offset, center, EPSILON));
	}
}

} // namespace

void test_blocky_shader_data_properties() {
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	ZN_TEST_ASSERT(!mesher->is_shader_data_enabled());
	ZN_TEST_ASSERT(mesher->is_occlusion_in_color());

	Ref<VoxelBlockyModelCube> cube = make_cube();
	ZN_TEST_ASSERT(cube->get_shader_data() == 0);
	cube->set_shader_data(65535);
	ZN_TEST_ASSERT(cube->get_shader_data() == 65535);
	cube->set_shader_data(65536);
	ZN_TEST_ASSERT(cube->get_shader_data() == 65535);
	cube->set_shader_data(-1);
	ZN_TEST_ASSERT(cube->get_shader_data() == 0);

	blocky::BakedModel baked_model;
	ZN_TEST_ASSERT(baked_model.shader_data == 0);
	baked_model.shader_data = 5;
	baked_model.clear();
	ZN_TEST_ASSERT(baked_model.shader_data == 0);
}

void test_blocky_shader_data_vertices() {
	const Ref<VoxelBlockyLibrary> library = make_library();

	for (const VoxelBuffer::Depth depth : { VoxelBuffer::DEPTH_8_BIT, VoxelBuffer::DEPTH_16_BIT }) {
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_test_voxels(voxels, depth);

		VoxelMesher::Output output;
		build_mesh(output, voxels, library, MeshingOptions());
		const StdVector<Vertex> vertices = get_vertices(output);

		// Same mesh, where colors don't have occlusion
		VoxelMesher::Output flat_output;
		MeshingOptions flat_options;
		flat_options.occlusion_in_color = false;
		build_mesh(flat_output, voxels, library, flat_options);
		const StdVector<Vertex> flat_vertices = get_vertices(flat_output);
		ZN_TEST_ASSERT(vertices.size() == flat_vertices.size());

		FixedArray<unsigned int, TEST_MODEL_COUNT> vertex_counts;
		fill(vertex_counts, 0u);
		FixedArray<unsigned int, TEST_MODEL_COUNT> dark_vertex_counts;
		fill(dark_vertex_counts, 0u);
		unsigned int inner_vertex_count = 0;

		for (unsigned int vertex_index = 0; vertex_index < vertices.size(); ++vertex_index) {
			const Vertex &vertex = vertices[vertex_index];

			if (vertex.shader_data != 0) {
				bool found = false;
				for (const PlacedModel &placed_model : g_placed_models) {
					if (g_shader_data[placed_model.id] == vertex.shader_data) {
						check_vertex(vertex, placed_model, 1.f);
						++vertex_counts[placed_model.id];
						if (vertex.occlusion < 1.f) {
							++dark_vertex_counts[placed_model.id];
						}
						if (placed_model.id == MESH) {
							const Vector3f local_offset = vertex.center_offset;
							if (math::max(
										math::max(Math::abs(local_offset.x), Math::abs(local_offset.y)),
										Math::abs(local_offset.z)
								) < 0.5f - EPSILON) {
								++inner_vertex_count;
								ZN_TEST_ASSERT(vertex.occlusion == 1.f);
							}
						}
						found = true;
					}
				}
				ZN_TEST_ASSERT(found);
			}

			// Occlusion is the darkening of the color
			const Vertex &flat_vertex = flat_vertices[vertex_index];
			const Color model_color =
					vertex.shader_data == g_shader_data[TINTED_CUBE] ? Color(0.5f, 0.75f, 1.f) : Color(1.f, 1.f, 1.f);
			ZN_TEST_ASSERT(flat_vertex.position == vertex.position);
			ZN_TEST_ASSERT(flat_vertex.color == model_color);
			ZN_TEST_ASSERT(flat_vertex.shader_data == vertex.shader_data);
			ZN_TEST_ASSERT(flat_vertex.occlusion == vertex.occlusion);
			ZN_TEST_ASSERT(flat_vertex.center_offset == vertex.center_offset);
			const float max_error = 0.5f / 255.f + EPSILON;
			ZN_TEST_ASSERT(is_near(vertex.color.r, model_color.r * vertex.occlusion, max_error));
			ZN_TEST_ASSERT(is_near(vertex.color.g, model_color.g * vertex.occlusion, max_error));
			ZN_TEST_ASSERT(is_near(vertex.color.b, model_color.b * vertex.occlusion, max_error));
		}

		ZN_TEST_ASSERT(vertex_counts[CUBE] == 4 * Cube::SIDE_COUNT);
		ZN_TEST_ASSERT(vertex_counts[TINTED_CUBE] == 4 * Cube::SIDE_COUNT);
		ZN_TEST_ASSERT(vertex_counts[MESH] == 9);
		ZN_TEST_ASSERT(inner_vertex_count == 6);
		ZN_TEST_ASSERT(vertex_counts[FLUID] > 0);
		ZN_TEST_ASSERT(vertex_counts[FLOWING_FLUID] > 0);
		// One side is hidden and the opposite one is not split
		ZN_TEST_ASSERT(vertex_counts[CONNECTED_CUBE] == 4 * 16 + 4);
		ZN_TEST_ASSERT(vertex_counts[OTHER_CONNECTED_CUBE] == 4 * 16 + 4);
		ZN_TEST_ASSERT(vertex_counts[CUTOUT_MESH] > 0);

		ZN_TEST_ASSERT(dark_vertex_counts[CUBE] > 0);
		ZN_TEST_ASSERT(dark_vertex_counts[TINTED_CUBE] > 0);
		ZN_TEST_ASSERT(dark_vertex_counts[CONNECTED_CUBE] > 0);
	}
}

void test_blocky_shader_data_lod_skirts() {
	const Ref<VoxelBlockyLibrary> library = make_library();

	const PlacedModel placed_model{ CUBE, Vector3i(1, 2, 2) };
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, Vector3i(6, 6, 6), VoxelBuffer::DEPTH_8_BIT);
	voxels.set_voxel(placed_model.id, placed_model.position, VoxelBuffer::CHANNEL_TYPE);
	// In the padding: hides a side of the cube, but the skirt shows it again
	voxels.set_voxel(TINTED_CUBE, placed_model.position + Vector3i(-1, 0, 0), VoxelBuffer::CHANNEL_TYPE);

	for (unsigned int lod_index = 0; lod_index < 4; ++lod_index) {
		MeshingOptions options;
		options.lod_index = lod_index;
		VoxelMesher::Output output;
		build_mesh(output, voxels, library, options);
		const StdVector<Vertex> vertices = get_vertices(output);

		unsigned int skirt_vertex_count = 0;
		for (const Vertex &vertex : vertices) {
			ZN_TEST_ASSERT(vertex.shader_data == g_shader_data[placed_model.id]);
			check_vertex(vertex, placed_model, 1 << lod_index);
			if (vertex.normal.x < -0.5f) {
				ZN_TEST_ASSERT(vertex.occlusion == 1.f);
				++skirt_vertex_count;
			}
		}
		ZN_TEST_ASSERT(skirt_vertex_count == (lod_index == 0 ? 0 : 4));
		ZN_TEST_ASSERT(vertices.size() == 20 + skirt_vertex_count);
	}
}

void test_blocky_shader_data_lod_skirts_all_sides() {
	const Ref<VoxelBlockyLibrary> library = make_library();
	// Uses both bytes of the number, and emits light
	const TestModelID id = CONNECTED_CUBE;
	ZN_TEST_ASSERT(g_shader_data[id] > 255);
	ZN_TEST_ASSERT(g_light_emissions[id] > 0);
	const Vector3i padded_size(6, 7, 8);

	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		const Vector3i normal = Cube::g_side_normals[side];
		// Different coordinates on each axis, against the tested side of the block
		PlacedModel placed_model{ id, Vector3i(2, 3, 4) };
		for (unsigned int axis = 0; axis < 3; ++axis) {
			if (normal[axis] < 0) {
				placed_model.position[axis] = 1;
			} else if (normal[axis] > 0) {
				placed_model.position[axis] = padded_size[axis] - 2;
			}
		}

		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(voxels, padded_size, VoxelBuffer::DEPTH_8_BIT);
		voxels.set_voxel(id, placed_model.position, VoxelBuffer::CHANNEL_TYPE);
		// In the padding: hides a side of the cube, but the skirt shows it again
		voxels.set_voxel(TINTED_CUBE, placed_model.position + normal, VoxelBuffer::CHANNEL_TYPE);

		for (unsigned int lod_index = 0; lod_index < 3; ++lod_index) {
			MeshingOptions options;
			options.lod_index = lod_index;
			VoxelMesher::Output output;
			build_mesh(output, voxels, library, options);
			const StdVector<Vertex> vertices = get_vertices(output);

			unsigned int skirt_vertex_count = 0;
			for (const Vertex &vertex : vertices) {
				ZN_TEST_ASSERT(vertex.shader_data == g_shader_data[id]);
				check_vertex(vertex, placed_model, 1 << lod_index);
				if (math::dot(vertex.normal, to_vec3f(normal)) > 0.5f) {
					ZN_TEST_ASSERT(vertex.occlusion == 1.f);
					// The skirt is on the side of the cube
					ZN_TEST_ASSERT(is_near(math::dot(vertex.center_offset, to_vec3f(normal)), -0.5f, EPSILON));
					++skirt_vertex_count;
				}
			}
			ZN_TEST_ASSERT(skirt_vertex_count == (lod_index == 0 ? 0 : 4));
			ZN_TEST_ASSERT(vertices.size() == 20 + skirt_vertex_count);
		}
	}
}

void test_blocky_shader_data_overlays() {
	// The mesh of the last model has no base on this side, only the overlay
	const unsigned int side_without_base = Cube::SIDE_POSITIVE_Y;
	const PlacedModel placed_models[] = {
		{ CUBE, Vector3i(2, 2, 2) }, //
		{ CONNECTED_CUBE, Vector3i(3, 2, 5) }, //
		{ OTHER_CONNECTED_CUBE, Vector3i(4, 2, 5) } //
	};

	const Array overlay_arrays = make_cube()->get_preview_mesh()->surface_get_arrays(0);
	const PackedInt32Array indices = overlay_arrays[Mesh::ARRAY_INDEX];
	ZN_TEST_ASSERT(indices.size() == 6 * Cube::SIDE_COUNT);
	PackedInt32Array partial_indices;
	for (int i = 0; i < indices.size(); ++i) {
		if (i / 6 != static_cast<int>(side_without_base)) {
			partial_indices.push_back(indices[i]);
		}
	}

	Ref<StandardMaterial3D> base_material;
	base_material.instantiate();
	Ref<StandardMaterial3D> overlay_material;
	overlay_material.instantiate();

	PackedVector2Array uv_offsets;
	for (unsigned int i = 1; i < 5; ++i) {
		uv_offsets.push_back(Vector2(i / 16.f, 0.f));
	}

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->set_bake_tangents(false);
	for (unsigned int id = 0; id < TEST_MODEL_COUNT; ++id) {
		Ref<VoxelBlockyModel> model;
		if (id == CUBE || id == CONNECTED_CUBE || id == OTHER_CONNECTED_CUBE) {
			Array base_arrays = overlay_arrays.duplicate();
			if (id == OTHER_CONNECTED_CUBE) {
				base_arrays[Mesh::ARRAY_INDEX] = partial_indices;
			}
			Ref<ArrayMesh> mesh;
			mesh.instantiate();
			mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, base_arrays);
			mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, overlay_arrays);
			mesh->surface_set_material(0, base_material);
			mesh->surface_set_material(1, overlay_material);
			Ref<VoxelBlockyModelMesh> mesh_model;
			mesh_model.instantiate();
			mesh_model->set_mesh(mesh);
			if (id != CUBE) {
				mesh_model->set_connect_group(1);
				mesh_model->set_connect_uv_offsets(uv_offsets);
			}
			model = mesh_model;
		} else if (id == OCCLUDER) {
			Ref<VoxelBlockyModelCube> occluder = make_cube();
			occluder->set_material_override(0, base_material);
			model = occluder;
		} else {
			Ref<VoxelBlockyModelEmpty> empty;
			empty.instantiate();
			model = empty;
		}
		model->set_shader_data(g_shader_data[id]);
		model->set_light_emission(g_light_emissions[id]);
		library->add_model(model);
	}
	library->bake();

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, Vector3i(8, 6, 8), VoxelBuffer::DEPTH_8_BIT);
	for (const PlacedModel &placed_model : placed_models) {
		voxels.set_voxel(placed_model.id, placed_model.position, VoxelBuffer::CHANNEL_TYPE);
	}
	// Darken a side of each model
	voxels.set_voxel(OCCLUDER, Vector3i(2, 3, 3), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(OCCLUDER, Vector3i(3, 3, 6), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(OCCLUDER, Vector3i(4, 3, 6), VoxelBuffer::CHANNEL_TYPE);

	VoxelMesher::Output output;
	build_mesh(output, voxels, library, MeshingOptions());
	ZN_TEST_ASSERT(output.surfaces.size() == 2);

	// Of each surface: base, then overlay
	FixedArray<FixedArray<StdVector<Vertex>, TEST_MODEL_COUNT>, 2> vertices;
	for (unsigned int surface_index = 0; surface_index < vertices.size(); ++surface_index) {
		VoxelMesher::Output surface_output;
		surface_output.mesh_flags = output.mesh_flags;
		surface_output.surfaces.push_back(output.surfaces[surface_index]);

		for (const Vertex &vertex : get_vertices(surface_output)) {
			if (vertex.shader_data == g_shader_data[OCCLUDER]) {
				continue;
			}
			bool found = false;
			for (const PlacedModel &placed_model : placed_models) {
				if (g_shader_data[placed_model.id] == vertex.shader_data) {
					check_vertex(vertex, placed_model, 1.f);
					vertices[surface_index][placed_model.id].push_back(vertex);
					found = true;
				}
			}
			ZN_TEST_ASSERT(found);
		}
	}

	for (const PlacedModel &placed_model : placed_models) {
		const StdVector<Vertex> &base_vertices = vertices[0][placed_model.id];
		const StdVector<Vertex> &overlay_vertices = vertices[1][placed_model.id];
		// Connected cubes: one side is hidden and the opposite one is not split
		ZN_TEST_ASSERT(overlay_vertices.size() == (placed_model.id == CUBE ? 4 * Cube::SIDE_COUNT : 4 * 16 + 4));

		// Both have the same data at the same place, except where there is no base
		unsigned int base_index = 0;
		unsigned int overlay_only_count = 0;
		unsigned int dark_vertex_count = 0;
		for (const Vertex &vertex : overlay_vertices) {
			if (vertex.occlusion < 1.f) {
				++dark_vertex_count;
			}
			if (placed_model.id == OTHER_CONNECTED_CUBE &&
				math::dot(vertex.normal, to_vec3f(Cube::g_side_normals[side_without_base])) > 0.5f) {
				++overlay_only_count;
				continue;
			}
			ZN_TEST_ASSERT(base_index < base_vertices.size());
			const Vertex &base_vertex = base_vertices[base_index];
			ZN_TEST_ASSERT(vertex.position == base_vertex.position);
			ZN_TEST_ASSERT(vertex.normal == base_vertex.normal);
			ZN_TEST_ASSERT(vertex.occlusion == base_vertex.occlusion);
			ZN_TEST_ASSERT(vertex.light_emission == base_vertex.light_emission);
			ZN_TEST_ASSERT(vertex.center_offset == base_vertex.center_offset);
			++base_index;
		}
		ZN_TEST_ASSERT(base_index == base_vertices.size());
		ZN_TEST_ASSERT(overlay_only_count == (placed_model.id == OTHER_CONNECTED_CUBE ? 16 : 0));
		ZN_TEST_ASSERT(dark_vertex_count > 0);
	}
}

void test_blocky_shader_data_tangents() {
	// Fluids have no tangents, but share the material of models having them
	const Ref<VoxelBlockyLibrary> library = make_library();
	const Ref<VoxelBlockyLibrary> tangents_library = make_library();
	tangents_library->set_bake_tangents(true);
	tangents_library->bake();

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_test_voxels(voxels, VoxelBuffer::DEPTH_8_BIT);
	// Hides a side of a cube, which gets a skirt
	voxels.set_voxel(OCCLUDER, Vector3i(1, 2, 2), VoxelBuffer::CHANNEL_TYPE);
	voxels.set_voxel(OCCLUDER, Vector3i(0, 2, 2), VoxelBuffer::CHANNEL_TYPE);

	for (const uint8_t lod_index : { 0, 1 }) {
		MeshingOptions options;
		options.lod_index = lod_index;
		VoxelMesher::Output output;
		build_mesh(output, voxels, tangents_library, options);

		// Tangents don't change shader data
		VoxelMesher::Output expected_output;
		build_mesh(expected_output, voxels, library, options);
		const StdVector<Vertex> vertices = get_vertices(output);
		const StdVector<Vertex> expected_vertices = get_vertices(expected_output);
		ZN_TEST_ASSERT(vertices.size() == expected_vertices.size());
		for (unsigned int i = 0; i < vertices.size(); ++i) {
			const Vertex &vertex = vertices[i];
			const Vertex &expected_vertex = expected_vertices[i];
			ZN_TEST_ASSERT(vertex.position == expected_vertex.position);
			ZN_TEST_ASSERT(vertex.shader_data == expected_vertex.shader_data);
			ZN_TEST_ASSERT(vertex.occlusion == expected_vertex.occlusion);
			ZN_TEST_ASSERT(vertex.light_emission == expected_vertex.light_emission);
			ZN_TEST_ASSERT(vertex.center_offset == expected_vertex.center_offset);
		}

		// Shader data doesn't change tangents
		options.shader_data = false;
		VoxelMesher::Output output_off;
		build_mesh(output_off, voxels, tangents_library, options);
		ZN_TEST_ASSERT(output.surfaces.size() == output_off.surfaces.size());
		ZN_TEST_ASSERT(output.surfaces.size() == expected_output.surfaces.size());
		for (unsigned int i = 0; i < output.surfaces.size(); ++i) {
			const Array &arrays = output.surfaces[i].arrays;
			ZN_TEST_ASSERT(expected_output.surfaces[i].arrays[Mesh::ARRAY_TANGENT].get_type() == Variant::NIL);
			ZN_TEST_ASSERT(arrays[Mesh::ARRAY_TANGENT] == output_off.surfaces[i].arrays[Mesh::ARRAY_TANGENT]);

			ZN_TEST_ASSERT(arrays[Mesh::ARRAY_TANGENT].get_type() == Variant::PACKED_FLOAT32_ARRAY);
			const PackedFloat32Array tangents = arrays[Mesh::ARRAY_TANGENT];
			const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
			ZN_TEST_ASSERT(tangents.size() == normals.size() * 4);
			for (int j = 0; j < normals.size(); ++j) {
				// Each vertex has its own tangent
				const Vector3 tangent(tangents[j * 4], tangents[j * 4 + 1], tangents[j * 4 + 2]);
				ZN_TEST_ASSERT(is_near(tangent.length(), 1.f, 0.001f));
				ZN_TEST_ASSERT(is_near(tangent.dot(normals[j]), 0.f, 0.001f));
			}
		}
	}
}

void test_blocky_shader_data_clamped_offsets() {
	const Vector3 triangle[] = { Vector3(0.5, 0.5, 0.5), Vector3(4.5, 0.5, -3.5), Vector3(0.5, 2.25, 0.5) };
	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(make_triangles_mesh(Span<const Vector3>(triangle, 3)));
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->set_bake_tangents(false);
	library->add_model(air);
	library->add_model(model);
	library->bake();

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, Vector3i(3, 3, 3), VoxelBuffer::DEPTH_8_BIT);
	voxels.set_voxel(1, Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE);

	VoxelMesher::Output output;
	build_mesh(output, voxels, library, MeshingOptions());
	const StdVector<Vertex> vertices = get_vertices(output);
	ZN_TEST_ASSERT(vertices.size() == 3);
	ZN_TEST_ASSERT(is_near(vertices[0].center_offset, Vector3f(0.f, 0.f, 0.f), EPSILON));
	ZN_TEST_ASSERT(is_near(vertices[1].center_offset, Vector3f(-MAX_OFFSET, 0.f, MAX_OFFSET), EPSILON));
	ZN_TEST_ASSERT(is_near(vertices[2].center_offset, Vector3f(0.f, -1.75f, 0.f), EPSILON));
}

void test_blocky_shader_data_occlusion_options() {
	const Ref<VoxelBlockyLibrary> library = make_library();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_test_voxels(voxels, VoxelBuffer::DEPTH_8_BIT);

	// Without occlusion, nothing is darkened. This includes sides split by connected textures.
	MeshingOptions no_occlusion;
	no_occlusion.occlusion = false;
	VoxelMesher::Output no_occlusion_output;
	build_mesh(no_occlusion_output, voxels, library, no_occlusion);
	for (const Vertex &vertex : get_vertices(no_occlusion_output)) {
		ZN_TEST_ASSERT(vertex.occlusion == 1.f);
	}

	// `occlusion_in_color` also works without shader data
	MeshingOptions flat_colors;
	flat_colors.shader_data = false;
	flat_colors.occlusion_in_color = false;
	VoxelMesher::Output flat_output;
	build_mesh(flat_output, voxels, library, flat_colors);
	ZN_TEST_ASSERT(flat_output.mesh_flags == 0);
	ZN_TEST_ASSERT(flat_output.surfaces.size() == no_occlusion_output.surfaces.size());
	for (unsigned int i = 0; i < flat_output.surfaces.size(); ++i) {
		const Array &flat_arrays = flat_output.surfaces[i].arrays;
		const Array &no_occlusion_arrays = no_occlusion_output.surfaces[i].arrays;
		ZN_TEST_ASSERT(flat_arrays[Mesh::ARRAY_COLOR] == no_occlusion_arrays[Mesh::ARRAY_COLOR]);
	}
}

void test_blocky_shader_data_disabled() {
	const Ref<VoxelBlockyLibrary> library = make_library();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_test_voxels(voxels, VoxelBuffer::DEPTH_8_BIT);

	for (const bool light_enabled : { false, true }) {
		for (const uint8_t lod_index : { 0, 1 }) {
			MeshingOptions options;
			options.light = light_enabled;
			options.lod_index = lod_index;
			VoxelMesher::Output output_on;
			build_mesh(output_on, voxels, library, options);
			options.shader_data = false;
			VoxelMesher::Output output_off;
			build_mesh(output_off, voxels, library, options);

			const uint32_t light_flags =
					(RenderingServerEnums::ARRAY_CUSTOM_RG_FLOAT << Mesh::ARRAY_FORMAT_CUSTOM0_SHIFT);
			ZN_TEST_ASSERT(output_off.mesh_flags == (light_enabled ? light_flags : 0));
			ZN_TEST_ASSERT(output_on.collision_surface.positions == output_off.collision_surface.positions);
			ZN_TEST_ASSERT(output_on.collision_surface.indices == output_off.collision_surface.indices);
			ZN_TEST_ASSERT(output_on.surfaces.size() == output_off.surfaces.size());

			for (unsigned int i = 0; i < output_off.surfaces.size(); ++i) {
				const Array &arrays_on = output_on.surfaces[i].arrays;
				const Array &arrays_off = output_off.surfaces[i].arrays;
				ZN_TEST_ASSERT(arrays_off.size() == Mesh::ARRAY_MAX);
				for (int j = 0; j < Mesh::ARRAY_MAX; ++j) {
					Variant::Type expected_type = Variant::NIL;
					switch (j) {
						case Mesh::ARRAY_VERTEX:
						case Mesh::ARRAY_NORMAL:
							expected_type = Variant::PACKED_VECTOR3_ARRAY;
							break;
						case Mesh::ARRAY_TEX_UV:
							expected_type = Variant::PACKED_VECTOR2_ARRAY;
							break;
						case Mesh::ARRAY_COLOR:
							expected_type = Variant::PACKED_COLOR_ARRAY;
							break;
						case Mesh::ARRAY_INDEX:
							expected_type = Variant::PACKED_INT32_ARRAY;
							break;
						case Mesh::ARRAY_TANGENT:
							// Depends on the models
							expected_type = arrays_off[j].get_type();
							break;
						case Mesh::ARRAY_CUSTOM0:
							if (light_enabled) {
								expected_type = Variant::PACKED_FLOAT32_ARRAY;
							}
							break;
						default:
							break;
					}
					ZN_TEST_ASSERT(arrays_off[j].get_type() == expected_type);
					if (j != Mesh::ARRAY_CUSTOM1 && j != Mesh::ARRAY_CUSTOM2) {
						ZN_TEST_ASSERT(arrays_on[j] == arrays_off[j]);
					}
				}
			}
		}
	}

	// Known contents: top of a cube, with another cube on one of its edges
	VoxelBuffer small_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(small_voxels, Vector3i(3, 3, 3), VoxelBuffer::DEPTH_8_BIT);
	small_voxels.set_voxel(CUBE, Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE);
	small_voxels.set_voxel(CUBE, Vector3i(2, 2, 1), VoxelBuffer::CHANNEL_TYPE);
	MeshingOptions options;
	options.shader_data = false;
	VoxelMesher::Output output;
	build_mesh(output, small_voxels, library, options);
	ZN_TEST_ASSERT(output.surfaces.size() == 1);
	const PackedVector3Array positions = output.surfaces[0].arrays[Mesh::ARRAY_VERTEX];
	const PackedVector3Array normals = output.surfaces[0].arrays[Mesh::ARRAY_NORMAL];
	const PackedColorArray colors = output.surfaces[0].arrays[Mesh::ARRAY_COLOR];
	ZN_TEST_ASSERT(positions.size() == 4 * Cube::SIDE_COUNT);
	unsigned int top_vertex_count = 0;
	for (int i = 0; i < positions.size(); ++i) {
		if (normals[i].y > 0.5f) {
			const float expected = positions[i].x > 0.5f ? 1.f - 0.8f / 3.f : 1.f;
			ZN_TEST_ASSERT(is_near(colors[i].r, expected, EPSILON));
			++top_vertex_count;
		}
	}
	ZN_TEST_ASSERT(top_vertex_count == 4);
}

} // namespace zylann::voxel::tests
