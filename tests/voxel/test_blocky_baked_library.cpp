#include "test_blocky_baked_library.h"
#include "../../meshers/blocky/types/voxel_blocky_type.h"
#include "../../meshers/blocky/types/voxel_blocky_type_library.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/mesh.h"
#include "../../util/godot/classes/standard_material_3d.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/string.h"
#include "../../util/godot/core/typed_array.h"
#include "../../util/io/log.h"
#include "../../util/math/funcs.h"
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
	ZN_TEST_ASSERT(library->get_baked_data().connectivity_opaque == new_library->get_baked_data().connectivity_opaque);

	// Lists keep their memory
	const BakedModel &cube = models[5];
	const Vector3f *positions = cube.model.sides_surfaces[0][0].positions.data();
	const AABB *aabbs = cube.box_collision_aabbs.data();
	ZN_TEST_ASSERT(positions != nullptr && aabbs != nullptr);
	library->bake();
	ZN_TEST_ASSERT(cube.model.sides_surfaces[0][0].positions.data() == positions);
	ZN_TEST_ASSERT(cube.box_collision_aabbs.data() == aabbs);
}

namespace {

// A model of the tests below: a level of one of several fluids, or something else
struct FluidState {
	static constexpr int AIR = -2;
	static constexpr int CUBE = -1;
	int fluid;
	int level = 0;
};

// Each has its own material and settings, so they can be told apart
StdVector<Ref<VoxelBlockyFluid>> make_fluids(const unsigned int count) {
	StdVector<Ref<VoxelBlockyFluid>> fluids;
	for (unsigned int i = 0; i < count; ++i) {
		Ref<StandardMaterial3D> material;
		material.instantiate();
		Ref<VoxelBlockyFluid> fluid;
		fluid.instantiate();
		fluid->set_material(material);
		fluid->set_dip_when_flowing_down(i % 2 == 1);
		fluids.push_back(fluid);
	}
	return fluids;
}

StdVector<Ref<VoxelBlockyModel>> make_models(
		const StdVector<Ref<VoxelBlockyFluid>> &fluids,
		const StdVector<FluidState> &states
) {
	StdVector<Ref<VoxelBlockyModel>> models;
	for (const FluidState &state : states) {
		if (state.fluid == FluidState::AIR) {
			models.push_back(make_empty());
			continue;
		}
		if (state.fluid == FluidState::CUBE) {
			models.push_back(make_cube());
			continue;
		}
		Ref<VoxelBlockyModelFluid> model;
		model.instantiate();
		model->set_fluid(fluids[state.fluid]);
		model->set_level(state.level);
		models.push_back(model);
	}
	return models;
}

Ref<VoxelBlockyLibraryBase> make_library(const bool with_types) {
	if (with_types) {
		Ref<VoxelBlockyTypeLibrary> library;
		library.instantiate();
		return library;
	}
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	return library;
}

// The ID of each model is its index in the list, in both kinds of library
void bake(VoxelBlockyLibraryBase &library, const bool with_types, const StdVector<Ref<VoxelBlockyModel>> &models) {
	if (with_types) {
		TypedArray<VoxelBlockyType> types;
		for (unsigned int i = 0; i < models.size(); ++i) {
			Ref<VoxelBlockyType> type;
			type.instantiate();
			type->set_unique_name(StringName(String("type_{0}").format(varray(i))));
			type->set_base_model(models[i]);
			types.append(type);
		}
		library.set("types", types);
	} else {
		TypedArray<VoxelBlockyModel> array;
		for (const Ref<VoxelBlockyModel> &model : models) {
			array.append(model);
		}
		library.set("models", array);
	}
	library.bake();
}

// Meshes a row where the given models touch, and another where they don't
void build_mesh(VoxelMesher::Output &output, const Ref<VoxelBlockyLibraryBase> &library, Span<const uint16_t> ids) {
	const int count = ids.size();
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3i(2 * count + 2, 4, 7));
	voxels.fill(library->get_baked_data().models.size(), VoxelBuffer::CHANNEL_TYPE); // Unknown IDs are like air
	for (int i = 0; i < count; ++i) {
		voxels.set_voxel(ids[i], Vector3i(1 + i, 1, 1), VoxelBuffer::CHANNEL_TYPE);
		voxels.set_voxel(ids[i], Vector3i(1 + 2 * i, 1, 4), VoxelBuffer::CHANNEL_TYPE);
	}
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), 0, false };
	mesher->build(output, input);
}

bool is_same_mesh(
		const Ref<VoxelBlockyLibraryBase> &library_a,
		const Ref<VoxelBlockyLibraryBase> &library_b,
		Span<const uint16_t> ids
) {
	VoxelMesher::Output a;
	VoxelMesher::Output b;
	build_mesh(a, library_a, ids);
	build_mesh(b, library_b, ids);
	ZN_TEST_ASSERT(b.surfaces.size() > 0);
	if (a.surfaces.size() != b.surfaces.size()) {
		return false;
	}
	for (unsigned int i = 0; i < a.surfaces.size(); ++i) {
		if (a.surfaces[i].material_index != b.surfaces[i].material_index ||
			a.surfaces[i].arrays != b.surfaces[i].arrays) {
			return false;
		}
	}
	return true;
}

// Checks the first models of a library: everything about their fluids is as expected, or as in a new library
bool check_fluids(
		const Ref<VoxelBlockyLibraryBase> &library,
		const Ref<VoxelBlockyLibraryBase> &new_library,
		const StdVector<Ref<VoxelBlockyFluid>> &fluids,
		const StdVector<FluidState> &states
) {
	const BakedLibrary &baked = library->get_baked_data();
	const BakedLibrary &new_baked = new_library->get_baked_data();
	ZN_TEST_ASSERT(baked.models.size() >= states.size());
	ZN_TEST_ASSERT(new_baked.models.size() == states.size());
	bool same = true;
	for (unsigned int i = 0; i < states.size(); ++i) {
		const FluidState &state = states[i];
		const BakedModel &model = baked.models[i];
		if (!is_same(model, new_baked.models[i])) {
			ZN_PRINT_ERROR(format("Model {} is not the same", i));
			same = false;
		}
		if (state.fluid < 0) {
			ZN_TEST_ASSERT(model.fluid_index == NULL_FLUID_INDEX);
			continue;
		}
		ZN_TEST_ASSERT(model.fluid_index < baked.fluids.size());
		ZN_TEST_ASSERT(model.fluid_level == state.level);
		int max_level = 1;
		for (const FluidState &other_state : states) {
			if (other_state.fluid == state.fluid) {
				max_level = math::max(max_level, other_state.level);
			}
		}
		const BakedFluid &fluid = baked.fluids[model.fluid_index];
		const VoxelBlockyFluid &config = **fluids[state.fluid];
		if (fluid.max_level != max_level) {
			ZN_PRINT_ERROR(
					format("The highest level of fluid {} is {} instead of {}",
						   state.fluid,
						   static_cast<int>(fluid.max_level),
						   max_level)
			);
			same = false;
		}
		ZN_TEST_ASSERT(library->get_material_by_index(fluid.material_id) == config.get_material());
		ZN_TEST_ASSERT(fluid.dip_when_flowing_down == config.get_dip_when_flowing_down());
		for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
			ZN_TEST_ASSERT(fluid.side_surfaces[side].positions.size() == 4);
			ZN_TEST_ASSERT(fluid.side_surfaces[side].indices.size() == 6);
		}
	}
	return same;
}

} // namespace

// Baking a library again gives the same fluids as baking a new one, whatever levels fluids had before
void test_blocky_library_bake_fluids_again() {
	struct Case {
		const char *name;
		StdVector<FluidState> old_states;
		StdVector<FluidState> new_states;
	};
	constexpr int CUBE = FluidState::CUBE;
	StdVector<Case> cases = {
		{ "highest level removed", { { 0, 0 }, { 0, 3 }, { 0, 7 } }, { { 0, 0 }, { 0, 3 } } },
		{ "highest level changed", { { 0, 0 }, { 0, 3 }, { 0, 7 } }, { { 0, 0 }, { 0, 3 }, { 0, 5 } } },
		{ "highest level replaced by a cube", { { 0, 7 }, { 0, 0 }, { 0, 3 } }, { { CUBE }, { 0, 0 }, { 0, 3 } } },
		{ "only the lowest level left", { { 0, 0 }, { 0, 7 } }, { { 0, 0 } } },
		{ "higher level added", { { 0, 0 }, { 0, 3 } }, { { 0, 0 }, { 0, 3 }, { 0, 255 } } },
		{ "highest level first", { { 0, 7 }, { 0, 0 }, { 0, 3 } }, { { 0, 5 }, { 0, 0 }, { 0, 3 } } },
		{ "first fluid removed", { { 0, 7 }, { 1, 0 }, { 1, 3 } }, { { CUBE }, { 1, 0 }, { 1, 3 } } },
		{ "fluids reordered", { { 0, 7 }, { 1, 3 }, { 2, 5 } }, { { 2, 5 }, { 0, 7 }, { 1, 3 } } },
		{ "fluid replaced", { { 0, 0 }, { 0, 7 }, { 1, 9 } }, { { 2, 0 }, { 2, 3 }, { 1, 9 } } },
		{ "no fluid left", { { 0, 7 }, { 1, 9 } }, { { CUBE }, { CUBE } } },
	};
	const StdVector<Ref<VoxelBlockyFluid>> fluids = make_fluids(3);

	for (Case &c : cases) {
		// The mesher never draws ID 0
		c.old_states.insert(c.old_states.begin(), FluidState{ FluidState::AIR });
		c.new_states.insert(c.new_states.begin(), FluidState{ FluidState::AIR });
	}

	bool all_same = true;
	for (const bool with_types : { false, true }) {
		for (const Case &c : cases) {
			const StdVector<Ref<VoxelBlockyModel>> old_models = make_models(fluids, c.old_states);
			const StdVector<Ref<VoxelBlockyModel>> new_models = make_models(fluids, c.new_states);
			const Ref<VoxelBlockyLibraryBase> library = make_library(with_types);
			const Ref<VoxelBlockyLibraryBase> new_library = make_library(with_types);
			StdVector<uint16_t> ids;
			for (unsigned int i = 0; i < new_models.size(); ++i) {
				ids.push_back(i);
			}
			bake(**new_library, with_types, new_models);

			bake(**library, with_types, old_models);
			bake(**library, with_types, new_models);
			bool same = check_fluids(library, new_library, fluids, c.new_states);
			if (!is_same_mesh(library, new_library, to_span(ids))) {
				ZN_PRINT_ERROR("The mesh is not the same");
				same = false;
			}

			// Back and forth, without any change in between, and with the same models as before
			bake(**library, with_types, old_models);
			bake(**library, with_types, new_models);
			library->bake();
			same = check_fluids(library, new_library, fluids, c.new_states) && same;

			if (!same) {
				ZN_PRINT_ERROR(format("Failed case: {}, {}", c.name, with_types ? "with types" : "with models"));
				all_same = false;
			}
		}
	}
	ZN_TEST_ASSERT(all_same);

	// Lists keep their memory
	const Ref<VoxelBlockyLibraryBase> library = make_library(false);
	bake(**library, false, make_models(fluids, { { 0, 7 } }));
	const Vector3f *positions = library->get_baked_data().fluids[0].side_surfaces[0].positions.data();
	library->bake();
	ZN_TEST_ASSERT(library->get_baked_data().fluids[0].side_surfaces[0].positions.data() == positions);
}

// Models of fluids beyond the limit are like models that were not set, and all other fluids work.
// `project/tests/blocky_fluid_limit.gd` checks the error.
void test_blocky_library_too_many_fluids() {
	constexpr unsigned int FLUID_COUNT = 256;
	constexpr unsigned int MAX_SUPPORTED_FLUIDS = 255;
	const StdVector<Ref<VoxelBlockyFluid>> fluids = make_fluids(FLUID_COUNT);
	StdVector<FluidState> states;
	for (unsigned int i = 0; i < FLUID_COUNT; ++i) {
		states.push_back({ static_cast<int>(i), 0 });
		states.push_back({ static_cast<int>(i), 3 });
	}
	const unsigned int first_refused_id = 2 * MAX_SUPPORTED_FLUIDS;
	states.push_back({ FluidState::CUBE });
	const uint16_t cube_id = states.size() - 1;
	const StdVector<Ref<VoxelBlockyModel>> models = make_models(fluids, states);

	// What is expected: the same without the models of the last fluid
	StdVector<Ref<VoxelBlockyModel>> supported_models = models;
	supported_models[first_refused_id] = Ref<VoxelBlockyModel>();
	supported_models[first_refused_id + 1] = Ref<VoxelBlockyModel>();
	const Ref<VoxelBlockyLibraryBase> expected_library = make_library(false);
	bake(**expected_library, false, supported_models);
	const BakedLibrary &expected = expected_library->get_baked_data();

	for (const bool with_types : { false, true }) {
		const Ref<VoxelBlockyLibraryBase> library = make_library(with_types);
		bake(**library, with_types, models);
		const BakedLibrary &baked = library->get_baked_data();
		ZN_TEST_ASSERT(baked.models.size() == models.size());
		ZN_TEST_ASSERT(baked.fluids.size() == MAX_SUPPORTED_FLUIDS);
		for (unsigned int i = 0; i < MAX_SUPPORTED_FLUIDS; ++i) {
			const BakedFluid &fluid = baked.fluids[i];
			ZN_TEST_ASSERT(baked.models[2 * i].fluid_index == i);
			ZN_TEST_ASSERT(baked.models[2 * i + 1].fluid_index == i);
			ZN_TEST_ASSERT(fluid.max_level == 3);
			ZN_TEST_ASSERT(library->get_material_by_index(fluid.material_id) == fluids[i]->get_material());
		}
		ZN_TEST_ASSERT(baked.models[first_refused_id].empty);
		for (unsigned int i = 0; i < models.size(); ++i) {
			BakedModel expected_model = expected.models[i];
			if (with_types && expected_model.empty) {
				// Types always add this from their base model. It does nothing without collision boxes.
				expected_model.box_collision_mask = models[i]->get_collision_mask();
			}
			if (!is_same(baked.models[i], expected_model)) {
				ZN_PRINT_ERROR(format("Model {} is not the same", i));
				ZN_TEST_ASSERT(false);
			}
		}
		ZN_TEST_ASSERT(baked.indexed_materials_count == expected.indexed_materials_count);
		ZN_TEST_ASSERT(baked.connectivity_opaque == expected.connectivity_opaque);

		// Nothing is drawn for the refused models, and what is next to them is drawn as if they were air
		const uint16_t last_id = first_refused_id - 1;
		const uint16_t refused_id = first_refused_id;
		const uint16_t ids[] = { last_id, refused_id, cube_id, static_cast<uint16_t>(refused_id + 1), refused_id };
		ZN_TEST_ASSERT(is_same_mesh(library, expected_library, Span<const uint16_t>(ids, 5)));

		// The last fluid works once there is room for it
		StdVector<Ref<VoxelBlockyModel>> fewer_models(models.begin() + 2, models.end());
		const StdVector<FluidState> fewer_states(states.begin() + 2, states.end());
		const Ref<VoxelBlockyLibraryBase> new_library = make_library(with_types);
		bake(**library, with_types, fewer_models);
		bake(**new_library, with_types, fewer_models);
		ZN_TEST_ASSERT(check_fluids(library, new_library, fluids, fewer_states));
		ZN_TEST_ASSERT(baked.models[first_refused_id - 1].fluid_index == MAX_SUPPORTED_FLUIDS - 1);
	}
}

} // namespace zylann::voxel::tests
