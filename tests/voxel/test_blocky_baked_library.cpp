#include "test_blocky_baked_library.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/mesh.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/io/log.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <initializer_list>

namespace zylann::voxel::tests {

using namespace blocky;

namespace {

// A box that covers the voxel from 0 to a height
Ref<VoxelBlockyModel> make_box_mesh_model(const real_t height, const bool side_cutout_enabled) {
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedInt32Array indices;
	const Vector3 size(1, height, 1);
	for (unsigned int axis = 0; axis < 3; ++axis) {
		for (unsigned int direction = 0; direction < 2; ++direction) {
			Vector3 normal;
			normal[axis] = direction == 0 ? -1 : 1;
			const int first_vertex = positions.size();
			for (unsigned int i = 0; i < 4; ++i) {
				Vector3 position;
				position[axis] = direction;
				position[(axis + 1) % 3] = i & 1;
				position[(axis + 2) % 3] = i >> 1;
				positions.push_back(position * size);
				normals.push_back(normal);
				uvs.push_back(Vector2(i & 1, i >> 1));
			}
			for (const int i : { 0, 1, 2, 2, 1, 3 }) {
				indices.push_back(first_vertex + i);
			}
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

	Ref<VoxelBlockyModelMesh> model;
	model.instantiate();
	model->set_mesh(mesh);
	model->set_side_cutout_enabled(side_cutout_enabled);
	return model;
}

// Changes all properties that models share, so none of them has the default value
void set_all_properties(VoxelBlockyModel &model) {
	model.set_color(Color(0.1, 0.2, 0.3, 0.4));
	model.set_transparency_index(3);
	model.set_random_tickable(true);
	model.set_tags_mask(6);
	model.set_collision_mask(5);
	const AABB aabb(Vector3(), Vector3(1, 0.5, 1));
	model.set_collision_aabbs(Span<const AABB>(&aabb, 1));
	model.set_mesh_collision_enabled(0, false);
	model.set_light_emission(7);
	model.set_light_opacity(8);
	model.set_shader_data(9);
	model.set_connect_group(10);
}

Ref<VoxelBlockyModel> make_changed_cube() {
	Ref<VoxelBlockyModelCube> model;
	model.instantiate();
	set_all_properties(**model);
	return model;
}

Ref<VoxelBlockyModel> make_cube() {
	Ref<VoxelBlockyModelCube> model;
	model.instantiate();
	return model;
}

Ref<VoxelBlockyModel> make_empty() {
	Ref<VoxelBlockyModelEmpty> model;
	model.instantiate();
	return model;
}

Ref<VoxelBlockyModel> make_fluid() {
	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	Ref<VoxelBlockyModelFluid> model;
	model.instantiate();
	model->set_fluid(fluid);
	model->set_level(4);
	set_all_properties(**model);
	return model;
}

void bake(VoxelBlockyLibrary &library, std::initializer_list<Ref<VoxelBlockyModel>> models) {
	TypedArray<VoxelBlockyModel> array;
	for (const Ref<VoxelBlockyModel> &model : models) {
		array.append(model);
	}
	library.set("models", array);
	library.bake();
}

bool is_same(const BakedModel::SideSurface &a, const BakedModel::SideSurface &b) {
	return a.positions == b.positions && a.uvs == b.uvs && a.indices == b.indices && a.tangents == b.tangents;
}

// Prints everything that is different
bool is_same(const BakedModel &a, const BakedModel &b) {
	bool same = true;
	const auto check = [&same](const bool condition, const char *name) {
		if (!condition) {
			ZN_PRINT_ERROR(format("Different {}", name));
			same = false;
		}
	};
	check(a.color == b.color, "color");
	check(a.transparency_index == b.transparency_index, "transparency_index");
	check(a.culls_neighbors == b.culls_neighbors, "culls_neighbors");
	check(a.contributes_to_ao == b.contributes_to_ao, "contributes_to_ao");
	check(a.empty == b.empty, "empty");
	check(a.is_random_tickable == b.is_random_tickable, "is_random_tickable");
	check(a.is_transparent == b.is_transparent, "is_transparent");
	check(a.cutout_sides_enabled == b.cutout_sides_enabled, "cutout_sides_enabled");
	check(a.fluid_index == b.fluid_index, "fluid_index");
	check(a.fluid_level == b.fluid_level, "fluid_level");
	check(a.lod_skirts == b.lod_skirts, "lod_skirts");
	check(a.box_collision_mask == b.box_collision_mask, "box_collision_mask");
	check(a.tags_mask == b.tags_mask, "tags_mask");
	check(a.box_collision_aabbs == b.box_collision_aabbs, "box_collision_aabbs");
	check(a.light_emission == b.light_emission, "light_emission");
	check(a.light_opacity == b.light_opacity, "light_opacity");
	check(a.light_emission_rgb == b.light_emission_rgb, "light_emission_rgb");
	check(a.shader_data == b.shader_data, "shader_data");
	check(a.connect_group == b.connect_group, "connect_group");
	check(a.connectable_sides_mask == b.connectable_sides_mask, "connectable_sides_mask");

	check(a.model.surface_count == b.model.surface_count, "surface_count");
	check(a.model.empty_sides_mask == b.model.empty_sides_mask, "empty_sides_mask");
	check(a.model.full_sides_mask == b.model.full_sides_mask, "full_sides_mask");
	check(a.model.side_pattern_indices == b.model.side_pattern_indices, "side_pattern_indices");
	for (unsigned int i = 0; i < MAX_SURFACES; ++i) {
		const BakedModel::Surface &sa = a.model.surfaces[i];
		const BakedModel::Surface &sb = b.model.surfaces[i];
		check(sa.material_id == sb.material_id, "material_id");
		check(sa.collision_enabled == sb.collision_enabled, "collision_enabled");
		check(sa.positions == sb.positions && sa.normals == sb.normals && sa.uvs == sb.uvs, "surfaces");
		check(sa.indices == sb.indices && sa.tangents == sb.tangents, "surfaces");
	}
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		const auto &cutouts_a = a.model.cutout_side_surfaces[side];
		const auto &cutouts_b = b.model.cutout_side_surfaces[side];
		check(cutouts_a.size() == cutouts_b.size(), "count of cutout_side_surfaces");
		for (const auto &pair : cutouts_a) {
			const auto it = cutouts_b.find(pair.first);
			if (it == cutouts_b.end()) {
				check(false, "shapes in cutout_side_surfaces");
				continue;
			}
			for (unsigned int i = 0; i < MAX_SURFACES; ++i) {
				check(is_same(pair.second[i], it->second[i]), "cutout_side_surfaces");
			}
		}
		for (unsigned int i = 0; i < MAX_SURFACES; ++i) {
			check(is_same(a.model.sides_surfaces[side][i], b.model.sides_surfaces[side][i]), "sides_surfaces");
		}
	}
	return same;
}

} // namespace

// Baking a library again gives the same models as baking a new one, whatever models had the same IDs before
void test_blocky_library_bake_again() {
	const Ref<VoxelBlockyModel> no_model;
	const Ref<VoxelBlockyModel> cutout_cube = make_box_mesh_model(1, true);
	const std::initializer_list<Ref<VoxelBlockyModel>> old_models = {
		make_changed_cube(), // Removed
		make_fluid(), // Removed
		make_changed_cube(), // Replaced by an empty model
		make_fluid(), // Replaced by an empty model
		make_cube(), // Full sides are replaced by lower ones
		cutout_cube, // Sides are not cut anymore
		make_box_mesh_model(0.25, false), // With another shape, `cutout_cube` below has other cutouts
		cutout_cube,
	};
	const std::initializer_list<Ref<VoxelBlockyModel>> new_models = {
		no_model,	 no_model,	  make_empty(), make_empty(), make_box_mesh_model(0.5, false),
		make_cube(), make_cube(), cutout_cube,
	};

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	bake(**library, old_models);
	// Otherwise this would not test anything
	const StdVector<BakedModel> &models = library->get_baked_data().models;
	ZN_TEST_ASSERT(models.size() == old_models.size());
	ZN_TEST_ASSERT(models[4].model.full_sides_mask == 0b111111);
	ZN_TEST_ASSERT(models[7].model.cutout_side_surfaces[Cube::SIDE_POSITIVE_X].size() == 1);

	bake(**library, new_models);

	Ref<VoxelBlockyLibrary> new_library;
	new_library.instantiate();
	bake(**new_library, new_models);
	const StdVector<BakedModel> &expected_models = new_library->get_baked_data().models;
	ZN_TEST_ASSERT(models.size() == expected_models.size());
	bool all_same = true;
	for (unsigned int i = 0; i < models.size(); ++i) {
		if (!is_same(models[i], expected_models[i])) {
			ZN_PRINT_ERROR(format("Model {} is not the same", i));
			all_same = false;
		}
	}
	ZN_TEST_ASSERT(all_same);
	ZN_TEST_ASSERT(
			library->get_baked_data().connectivity_opaque == new_library->get_baked_data().connectivity_opaque
	);

	// Lists keep their memory
	const BakedModel &cube = models[5];
	const Vector3f *positions = cube.model.sides_surfaces[0][0].positions.data();
	const AABB *aabbs = cube.box_collision_aabbs.data();
	ZN_TEST_ASSERT(positions != nullptr && aabbs != nullptr);
	library->bake();
	ZN_TEST_ASSERT(cube.model.sides_surfaces[0][0].positions.data() == positions);
	ZN_TEST_ASSERT(cube.box_collision_aabbs.data() == aabbs);
}

} // namespace zylann::voxel::tests
