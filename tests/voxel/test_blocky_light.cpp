#include "test_blocky_light.h"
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
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

namespace {

enum TestModelID { //
	AIR = 0,
	CUBE,
	MESH,
	OPAQUE_MESH,
	FLUID,
	CONNECTED_CUBE,
	OVERLAY_CUBE,
	CUTOUT_MESH,
	HALF_CUBE,
	TEST_MODEL_COUNT
};

// In the padded buffer
const Vector3i g_padded_size(12, 8, 12);

typedef FixedArray<uint8_t, 4> Bytes4;

Ref<VoxelBlockyModelCube> make_cube() {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(16, 16));
	return cube;
}

Ref<VoxelBlockyModelMesh> make_mesh_model(const Ref<Mesh> &mesh) {
	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(mesh);
	return model;
}

// A triangle on the top side, whose vertices are not all in corners, and one inside
Ref<ArrayMesh> make_mesh_with_inner_geometry() {
	const Vector3 triangles[] = {
		Vector3(0, 1, 0), //
		Vector3(1, 1, 0.25), //
		Vector3(0.25, 1, 0.75), //
		Vector3(0.25, 0.25, 0.125), //
		Vector3(0.75, 0.5, 0.25), //
		Vector3(0.5, 0.75, 0.75), //
	};
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedInt32Array indices;
	for (const Vector3 &position : triangles) {
		indices.push_back(positions.size());
		positions.push_back(position);
		normals.push_back(Vector3(0, 1, 0));
		uvs.push_back(Vector2(position.x, position.z));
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

// The base and the overlay cover the same sides, with two materials
Ref<ArrayMesh> make_overlay_mesh() {
	const Array arrays = make_cube()->get_preview_mesh()->surface_get_arrays(0);
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	for (unsigned int i = 0; i < 2; ++i) {
		mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
		Ref<StandardMaterial3D> material;
		material.instantiate();
		mesh->surface_set_material(i, material);
	}
	return mesh;
}

Ref<VoxelBlockyLibrary> make_library() {
	StdVector<Ref<VoxelBlockyModel>> models;
	models.resize(TEST_MODEL_COUNT);

	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	models[AIR] = air;
	models[CUBE] = make_cube();
	models[MESH] = make_mesh_model(make_mesh_with_inner_geometry());
	models[MESH]->set_light_opacity(0);
	models[OPAQUE_MESH] = make_mesh_model(make_mesh_with_inner_geometry());
	models[OPAQUE_MESH]->set_light_opacity(light::MAX_LEVEL);

	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	Ref<VoxelBlockyModelFluid> fluid_model;
	fluid_model.instantiate();
	fluid_model->set_fluid(fluid);
	fluid_model->set_level(3);
	models[FLUID] = fluid_model;

	models[CONNECTED_CUBE] = make_cube();
	models[OVERLAY_CUBE] = make_mesh_model(make_overlay_mesh());
	PackedVector2Array uv_offsets;
	for (unsigned int i = 1; i < 5; ++i) {
		uv_offsets.push_back(Vector2(i / 16.f, 0.f));
	}
	for (const TestModelID id : { CONNECTED_CUBE, OVERLAY_CUBE }) {
		models[id]->set_connect_group(id);
		models[id]->set_connect_uv_offsets(uv_offsets);
	}

	Ref<VoxelBlockyModelMesh> cutout_mesh = make_mesh_model(make_cube()->get_preview_mesh());
	cutout_mesh->set_side_cutout_enabled(true);
	models[CUTOUT_MESH] = cutout_mesh;
	Ref<VoxelBlockyModelCube> half_cube = make_cube();
	half_cube->set_height(0.5f);
	models[HALF_CUBE] = half_cube;

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	// Fluids have no tangents, and share the material of other models here
	library->set_bake_tangents(false);
	for (unsigned int id = 0; id < models.size(); ++id) {
		// Tells which model a vertex comes from
		models[id]->set_shader_data(id);
		library->add_model(models[id]);
	}
	library->bake();
	return library;
}

void create_voxels(VoxelBuffer &voxels, const Vector3i size, const VoxelBuffer::Depth light_depth) {
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::DEPTH_8_BIT);
	voxels.set_channel_depth(light::CHANNEL, light_depth);
	voxels.create(size);
}

void place_test_models(VoxelBuffer &voxels) {
	const VoxelBuffer::ChannelId channel = VoxelBuffer::CHANNEL_TYPE;
	// Next to each other, so one blocks light at the corners of the other
	voxels.set_voxel(CUBE, Vector3i(2, 2, 2), channel);
	voxels.set_voxel(CUBE, Vector3i(3, 3, 3), channel);
	voxels.set_voxel(MESH, Vector3i(6, 2, 2), channel);
	voxels.set_voxel(OPAQUE_MESH, Vector3i(6, 5, 2), channel);
	voxels.set_voxel(FLUID, Vector3i(9, 2, 2), channel);
	voxels.set_voxel(CONNECTED_CUBE, Vector3i(2, 2, 6), channel);
	voxels.set_voxel(CONNECTED_CUBE, Vector3i(3, 2, 6), channel);
	voxels.set_voxel(OVERLAY_CUBE, Vector3i(2, 2, 9), channel);
	voxels.set_voxel(OVERLAY_CUBE, Vector3i(3, 2, 9), channel);
	voxels.set_voxel(CUTOUT_MESH, Vector3i(8, 2, 8), channel);
	voxels.set_voxel(HALF_CUBE, Vector3i(8, 2, 9), channel);
}

// Gives all voxels light with four unrelated levels
void fill_random_light(VoxelBuffer &voxels) {
	RandomPCG random;
	random.seed(131183);
	Box3i(Vector3i(), voxels.get_size()).for_each_cell([&voxels, &random](Vector3i pos) {
		voxels.set_voxel(random.rand() & 0xffff, pos, light::CHANNEL);
	});
}

struct MeshingOptions {
	bool light = true;
	bool colored = true;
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
	mesher->set_light_enabled(options.light);
	mesher->set_colored_light_enabled(options.colored);
	mesher->set_shader_data_enabled(true);
	const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), options.lod_index, false };
	mesher->build(output, input);
}

uint32_t get_custom0_format(const VoxelMesher::Output &output) {
	return (output.mesh_flags >> Mesh::ARRAY_FORMAT_CUSTOM0_SHIFT) & Mesh::ARRAY_FORMAT_CUSTOM_MASK;
}

struct Vertex {
	Vector3f position;
	Vector3f normal;
	int model_id;
	unsigned int surface_index;
	// Sky light and block light. Red, green and blue are equal if the mesh has light without color.
	FixedArray<float, 4> light;
};

// Gets the vertices of all surfaces, read back from a mesh made with the format given to Godot.
StdVector<Vertex> get_vertices(const VoxelMesher::Output &output) {
	const uint32_t format = get_custom0_format(output);
	const bool colored = format == RenderingServerEnums::ARRAY_CUSTOM_RGBA8_UNORM;
	ZN_TEST_ASSERT(colored || format == RenderingServerEnums::ARRAY_CUSTOM_RG_FLOAT);

	StdVector<Vertex> vertices;
	for (unsigned int surface_index = 0; surface_index < output.surfaces.size(); ++surface_index) {
		Ref<ArrayMesh> mesh;
		mesh.instantiate();
		mesh->add_surface_from_arrays(
				output.primitive_type,
				output.surfaces[surface_index].arrays,
				Array(),
				Dictionary(),
				output.mesh_flags
		);
		ZN_TEST_ASSERT(mesh->get_surface_count() == 1);
		const Array arrays = mesh->surface_get_arrays(0);
		const PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
		const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
		const PackedByteArray shader_data = arrays[Mesh::ARRAY_CUSTOM1];
		PackedByteArray bytes;
		PackedFloat32Array floats;
		if (colored) {
			ZN_TEST_ASSERT(arrays[Mesh::ARRAY_CUSTOM0].get_type() == Variant::PACKED_BYTE_ARRAY);
			bytes = arrays[Mesh::ARRAY_CUSTOM0];
			ZN_TEST_ASSERT(bytes.size() == positions.size() * 4);
		} else {
			ZN_TEST_ASSERT(arrays[Mesh::ARRAY_CUSTOM0].get_type() == Variant::PACKED_FLOAT32_ARRAY);
			floats = arrays[Mesh::ARRAY_CUSTOM0];
			ZN_TEST_ASSERT(floats.size() == positions.size() * 2);
		}

		for (int i = 0; i < positions.size(); ++i) {
			Vertex vertex;
			vertex.position = to_vec3f(positions[i]);
			vertex.normal = to_vec3f(normals[i]);
			vertex.model_id = shader_data[i * 4];
			vertex.surface_index = surface_index;
			for (unsigned int c = 0; c < vertex.light.size(); ++c) {
				vertex.light[c] = colored ? bytes[i * 4 + c] / 255.f : floats[i * 2 + (c == 0 ? 0 : 1)];
			}
			vertices.push_back(vertex);
		}
	}
	return vertices;
}

// Largest error of light stored in 8 bits
constexpr float MAX_ERROR = 0.5f / 255.f + 0.00001f;

bool is_near(const float a, const float b, const float max_error) {
	return Math::abs(a - b) <= max_error;
}

Bytes4 to_bytes(const FixedArray<float, 4> &light) {
	Bytes4 bytes;
	for (unsigned int i = 0; i < light.size(); ++i) {
		bytes[i] = static_cast<uint8_t>(light[i] * 255.f + 0.5f);
	}
	return bytes;
}

Bytes4 make_bytes(const uint8_t sky, const uint8_t red, const uint8_t green, const uint8_t blue) {
	Bytes4 bytes;
	bytes[0] = sky;
	bytes[1] = red;
	bytes[2] = green;
	bytes[3] = blue;
	return bytes;
}

// Each color must be smoothed like light that has only this level and no color.
void check_colors_against_uncolored_light(
		const StdVector<Vertex> &vertices,
		const VoxelBuffer &voxels,
		const Ref<VoxelBlockyLibrary> &library,
		const uint8_t lod_index
) {
	for (unsigned int c = 1; c < 4; ++c) {
		VoxelBuffer uncolored_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(uncolored_voxels, voxels.get_size(), light::UNCOLORED_DEPTH);
		uncolored_voxels.copy_channel_from(voxels, VoxelBuffer::CHANNEL_TYPE);
		Box3i(Vector3i(), voxels.get_size()).for_each_cell([&voxels, &uncolored_voxels, c](Vector3i pos) {
			const light::Levels levels = light::get_levels(voxels, pos);
			const uint8_t block = c == 1 ? levels.red : (c == 2 ? levels.green : levels.blue);
			uncolored_voxels.set_voxel(light::pack(levels.sky, block), pos, light::CHANNEL);
		});

		MeshingOptions options;
		options.colored = false;
		options.lod_index = lod_index;
		VoxelMesher::Output output;
		build_mesh(output, uncolored_voxels, library, options);
		const StdVector<Vertex> uncolored_vertices = get_vertices(output);

		ZN_TEST_ASSERT(uncolored_vertices.size() == vertices.size());
		for (unsigned int i = 0; i < vertices.size(); ++i) {
			ZN_TEST_ASSERT(uncolored_vertices[i].position == vertices[i].position);
			ZN_TEST_ASSERT(is_near(vertices[i].light[0], uncolored_vertices[i].light[0], MAX_ERROR));
			ZN_TEST_ASSERT(is_near(vertices[i].light[c], uncolored_vertices[i].light[1], MAX_ERROR));
		}
	}
}

} // namespace

// Every way the mesher makes geometry
void test_blocky_light_colored_geometry() {
	const Ref<VoxelBlockyLibrary> library = make_library();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, g_padded_size, light::COLORED_DEPTH);
	place_test_models(voxels);
	fill_random_light(voxels);

	VoxelMesher::Output output;
	build_mesh(output, voxels, library, MeshingOptions());
	ZN_TEST_ASSERT(get_custom0_format(output) == RenderingServerEnums::ARRAY_CUSTOM_RGBA8_UNORM);
	const StdVector<Vertex> vertices = get_vertices(output);
	check_colors_against_uncolored_light(vertices, voxels, library, 0);

	FixedArray<unsigned int, TEST_MODEL_COUNT> vertex_counts;
	fill(vertex_counts, 0u);
	FixedArray<unsigned int, TEST_MODEL_COUNT> colored_vertex_counts;
	fill(colored_vertex_counts, 0u);
	FixedArray<unsigned int, 3> overlay_vertex_counts;
	fill(overlay_vertex_counts, 0u);
	ZN_TEST_ASSERT(output.surfaces.size() == overlay_vertex_counts.size());

	for (const Vertex &vertex : vertices) {
		ZN_TEST_ASSERT(vertex.model_id > AIR && vertex.model_id < TEST_MODEL_COUNT);
		++vertex_counts[vertex.model_id];
		const Bytes4 bytes = to_bytes(vertex.light);
		if (bytes[1] != bytes[2] && bytes[2] != bytes[3] && bytes[1] != bytes[3]) {
			++colored_vertex_counts[vertex.model_id];
		}
		if (vertex.model_id == OVERLAY_CUBE) {
			++overlay_vertex_counts[vertex.surface_index];
		}
		if (vertex.model_id == MESH || vertex.model_id == OPAQUE_MESH) {
			const Vector3i pos = vertex.model_id == MESH ? Vector3i(6, 2, 2) : Vector3i(6, 5, 2);
			if (vertex.position.y < pos.y - VoxelMesherBlocky::PADDING + 0.9f) {
				// Inside
				light::Levels levels = light::get_levels(voxels, pos);
				if (vertex.model_id == OPAQUE_MESH) {
					levels = light::Levels();
					for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
						const light::Levels side_levels =
								light::get_levels(voxels, pos + Cube::g_side_normals[side]);
						levels.sky = math::max(levels.sky, side_levels.sky);
						levels.red = math::max(levels.red, side_levels.red);
						levels.green = math::max(levels.green, side_levels.green);
						levels.blue = math::max(levels.blue, side_levels.blue);
					}
				}
				// Levels are multiples of 1/15, which 8 bits store exactly
				ZN_TEST_ASSERT(
						bytes == make_bytes(levels.sky * 17, levels.red * 17, levels.green * 17, levels.blue * 17)
				);
			}
		}
	}

	ZN_TEST_ASSERT(vertex_counts[CUBE] == 2 * 4 * Cube::SIDE_COUNT);
	ZN_TEST_ASSERT(vertex_counts[MESH] == 6);
	ZN_TEST_ASSERT(vertex_counts[OPAQUE_MESH] == 6);
	// Of each cube, one side is hidden, the opposite one is not split, and the others are split in four
	ZN_TEST_ASSERT(vertex_counts[CONNECTED_CUBE] == 2 * (4 * 16 + 4));
	unsigned int overlay_surface_count = 0;
	for (unsigned int i = 0; i < overlay_vertex_counts.size(); ++i) {
		if (overlay_vertex_counts[i] > 0) {
			ZN_TEST_ASSERT(overlay_vertex_counts[i] == 2 * (4 * 16 + 4));
			++overlay_surface_count;
		}
	}
	ZN_TEST_ASSERT(overlay_surface_count == 2);
	for (unsigned int id = AIR + 1; id < TEST_MODEL_COUNT; ++id) {
		ZN_TEST_ASSERT(colored_vertex_counts[id] > 0);
	}
}

// Known values: top of a cube, with a lamp of another color at each of two corners
void test_blocky_light_colored_values() {
	const Ref<VoxelBlockyLibrary> library = make_library();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, Vector3i(3, 3, 3), light::COLORED_DEPTH);
	voxels.set_voxel(CUBE, Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE);
	for (int z = 0; z < 3; ++z) {
		for (int x = 0; x < 3; ++x) {
			voxels.set_voxel(light::pack_colored(15, 0), Vector3i(x, 2, z), light::CHANNEL);
		}
	}
	voxels.set_voxel(light::pack_colored(15, light::pack_rgb(15, 0, 12)), Vector3i(2, 2, 2), light::CHANNEL);
	voxels.set_voxel(light::pack_colored(15, light::pack_rgb(0, 15, 0)), Vector3i(0, 2, 2), light::CHANNEL);

	VoxelMesher::Output output;
	build_mesh(output, voxels, library, MeshingOptions());
	unsigned int top_vertex_count = 0;
	for (const Vertex &vertex : get_vertices(output)) {
		const Bytes4 bytes = to_bytes(vertex.light);
		if (vertex.normal.y > 0.5f) {
			++top_vertex_count;
			// Each corner is the average of four voxels
			if (vertex.position.z < 0.5f) {
				ZN_TEST_ASSERT(bytes == make_bytes(255, 0, 0, 0));
			} else if (vertex.position.x > 0.5f) {
				ZN_TEST_ASSERT(bytes == make_bytes(255, 64, 0, 51));
			} else {
				ZN_TEST_ASSERT(bytes == make_bytes(255, 0, 64, 0));
			}
		} else if (vertex.normal.y < -0.5f) {
			ZN_TEST_ASSERT(bytes == make_bytes(0, 0, 0, 0));
		}
	}
	ZN_TEST_ASSERT(top_vertex_count == 4);
}

// White light gives the values of light without color, and light without color is white in a mesh with colors.
void test_blocky_light_colored_white() {
	const Ref<VoxelBlockyLibrary> library = make_library();

	for (const bool uniform : { false, true }) {
		VoxelBuffer uncolored_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(uncolored_voxels, g_padded_size, light::UNCOLORED_DEPTH);
		place_test_models(uncolored_voxels);
		VoxelBuffer white_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		create_voxels(white_voxels, g_padded_size, light::COLORED_DEPTH);
		place_test_models(white_voxels);
		if (uniform) {
			uncolored_voxels.fill(light::pack(9, 6), light::CHANNEL);
			white_voxels.fill(light::pack_colored(9, light::pack_rgb(6, 6, 6)), light::CHANNEL);
		} else {
			fill_random_light(white_voxels);
			Box3i(Vector3i(), g_padded_size).for_each_cell([&uncolored_voxels, &white_voxels](Vector3i pos) {
				const light::Levels levels = light::get_levels(white_voxels, pos);
				uncolored_voxels.set_voxel(light::pack(levels.sky, levels.red), pos, light::CHANNEL);
				white_voxels.set_voxel(
						light::pack_colored(levels.sky, light::pack_rgb(levels.red, levels.red, levels.red)),
						pos,
						light::CHANNEL
				);
			});
		}

		MeshingOptions uncolored_options;
		uncolored_options.colored = false;
		VoxelMesher::Output uncolored_output;
		build_mesh(uncolored_output, uncolored_voxels, library, uncolored_options);
		ZN_TEST_ASSERT(get_custom0_format(uncolored_output) == RenderingServerEnums::ARRAY_CUSTOM_RG_FLOAT);
		const StdVector<Vertex> expected = get_vertices(uncolored_output);
		ZN_TEST_ASSERT(expected.size() > 0);

		for (const VoxelBuffer *voxels : { &uncolored_voxels, &white_voxels }) {
			VoxelMesher::Output output;
			build_mesh(output, *voxels, library, MeshingOptions());
			// The format comes from the option, not from the buffer
			ZN_TEST_ASSERT(get_custom0_format(output) == RenderingServerEnums::ARRAY_CUSTOM_RGBA8_UNORM);
			const StdVector<Vertex> vertices = get_vertices(output);
			ZN_TEST_ASSERT(vertices.size() == expected.size());
			for (unsigned int i = 0; i < vertices.size(); ++i) {
				const Bytes4 bytes = to_bytes(vertices[i].light);
				ZN_TEST_ASSERT(bytes[1] == bytes[2] && bytes[1] == bytes[3]);
				for (unsigned int c = 0; c < 4; ++c) {
					ZN_TEST_ASSERT(is_near(vertices[i].light[c], expected[i].light[c], MAX_ERROR));
				}
			}
		}
	}
}

void test_blocky_light_colored_lod_skirts() {
	const Ref<VoxelBlockyLibrary> library = make_library();
	const Vector3i cube_pos(1, 2, 2);
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, Vector3i(6, 6, 6), light::COLORED_DEPTH);
	voxels.set_voxel(CUBE, cube_pos, VoxelBuffer::CHANNEL_TYPE);
	// In the padding: hides a side of the cube, but the skirt shows it again
	voxels.set_voxel(CUBE, cube_pos + Vector3i(-1, 0, 0), VoxelBuffer::CHANNEL_TYPE);
	fill_random_light(voxels);

	for (uint8_t lod_index = 0; lod_index < 3; ++lod_index) {
		MeshingOptions options;
		options.lod_index = lod_index;
		VoxelMesher::Output output;
		build_mesh(output, voxels, library, options);
		const StdVector<Vertex> vertices = get_vertices(output);
		check_colors_against_uncolored_light(vertices, voxels, library, lod_index);

		unsigned int skirt_vertex_count = 0;
		for (const Vertex &vertex : vertices) {
			if (vertex.normal.x < -0.5f) {
				// Full sky light, no block light
				ZN_TEST_ASSERT(to_bytes(vertex.light) == make_bytes(255, 0, 0, 0));
				++skirt_vertex_count;
			}
		}
		ZN_TEST_ASSERT(skirt_vertex_count == (lod_index == 0 ? 0 : 4));
		ZN_TEST_ASSERT(vertices.size() == 20 + skirt_vertex_count);
	}
}

void test_blocky_light_colored_options() {
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	ZN_TEST_ASSERT(!mesher->is_colored_light_enabled());
	mesher->set_colored_light_enabled(true);
	ZN_TEST_ASSERT(mesher->is_colored_light_enabled());
	// Does nothing alone
	ZN_TEST_ASSERT((mesher->get_used_channels_mask() & (1 << light::CHANNEL)) == 0);

	const Ref<VoxelBlockyLibrary> library = make_library();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	create_voxels(voxels, g_padded_size, light::COLORED_DEPTH);
	place_test_models(voxels);
	fill_random_light(voxels);

	MeshingOptions options;
	options.light = false;
	VoxelMesher::Output unlit_output;
	build_mesh(unlit_output, voxels, library, options);
	ZN_TEST_ASSERT(get_custom0_format(unlit_output) == 0);

	// Colors change nothing but `CUSTOM0`
	VoxelMesher::Output output;
	build_mesh(output, voxels, library, MeshingOptions());
	ZN_TEST_ASSERT(output.surfaces.size() == unlit_output.surfaces.size());
	for (unsigned int i = 0; i < output.surfaces.size(); ++i) {
		const Array &arrays = output.surfaces[i].arrays;
		const Array &unlit_arrays = unlit_output.surfaces[i].arrays;
		ZN_TEST_ASSERT(unlit_arrays[Mesh::ARRAY_CUSTOM0].get_type() == Variant::NIL);
		for (int j = 0; j < Mesh::ARRAY_MAX; ++j) {
			if (j != Mesh::ARRAY_CUSTOM0) {
				ZN_TEST_ASSERT(arrays[j] == unlit_arrays[j]);
			}
		}
	}
}

} // namespace zylann::voxel::tests
