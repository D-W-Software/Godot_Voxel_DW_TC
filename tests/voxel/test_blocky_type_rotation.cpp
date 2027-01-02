#include "test_blocky_type_rotation.h"
#include "../../meshers/blocky/types/voxel_blocky_attribute_axis.h"
#include "../../meshers/blocky/types/voxel_blocky_attribute_custom.h"
#include "../../meshers/blocky/types/voxel_blocky_attribute_direction.h"
#include "../../meshers/blocky/types/voxel_blocky_attribute_rotation.h"
#include "../../meshers/blocky/types/voxel_blocky_type.h"
#include "../../meshers/blocky/types/voxel_blocky_type_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/godot/core/string.h"
#include "../../util/godot/core/typed_array.h"
#include "../../util/io/log.h"
#include "../../util/math/conv.h"
#include "../../util/math/funcs.h"
#include "../../util/math/ortho_basis.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace zylann::voxel::tests {

namespace {

constexpr godot::VoxelBuffer::ChannelId CHANNEL = godot::VoxelBuffer::CHANNEL_TYPE;
constexpr int ATLAS_SIZE = 8;

// A cube with its own texture on each side, which is also not as high as a voxel. So it looks different in each
// rotation.
Ref<VoxelBlockyModelCube> make_cube(const int atlas_row) {
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	cube->set_atlas_size_in_tiles(Vector2i(ATLAS_SIZE, ATLAS_SIZE));
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		cube->set_tile(static_cast<VoxelBlockyModel::Side>(side), Vector2i(side, atlas_row));
	}
	cube->set_height(0.75f);
	return cube;
}

Ref<VoxelBlockyType> make_type(const String &name, const Ref<VoxelBlockyAttribute> &attribute, const int atlas_row) {
	Ref<VoxelBlockyType> type;
	type.instantiate();
	type->set_unique_name(StringName(name));
	type->set_base_model(make_cube(atlas_row));
	if (attribute.is_valid()) {
		TypedArray<VoxelBlockyAttribute> attributes;
		attributes.append(attribute);
		type->set("attributes", attributes);
	}
	return type;
}

Ref<VoxelBlockyTypeLibrary> make_library(const TypedArray<VoxelBlockyType> &types) {
	Ref<VoxelBlockyTypeLibrary> library;
	library.instantiate();
	library->set("types", types);
	library->bake();
	return library;
}

Ref<VoxelBlockyType> make_air_type() {
	Ref<VoxelBlockyType> type;
	type.instantiate();
	type->set_unique_name("air");
	return type;
}

// The following don't use the functions that are tested

// One turn brings +X to +Z
Vector3f turn_vector(Vector3f v, const int turns) {
	for (int i = 0; i < turns; ++i) {
		v = Vector3f(-v.z, v.y, v.x);
	}
	return v;
}

Vector3i turn_position(Vector3i position, Vector3i size, const int turns) {
	for (int i = 0; i < turns; ++i) {
		position = Vector3i(size.z - 1 - position.z, position.y, position.x);
		size = Vector3i(size.z, size.y, size.x);
	}
	return position;
}

int to_int(const float v) {
	return static_cast<int>(std::lround(v));
}

// Corner of a side: direction of the side, position and texture coordinates, in steps of 1/1000
using Corner = std::array<int, 8>;

template <typename F>
StdVector<Corner> get_corners(const blocky::BakedModel &model, const F turn) {
	StdVector<Corner> corners;
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		const Vector3f normal = turn(to_vec3f(Cube::g_side_normals[side]));
		const blocky::BakedModel::SideSurface &surface = model.model.sides_surfaces[side][0];
		for (size_t i = 0; i < surface.positions.size(); ++i) {
			const Vector3f position = turn(surface.positions[i] - Vector3f(0.5f));
			corners.push_back(
					Corner{
							to_int(normal.x),
							to_int(normal.y),
							to_int(normal.z),
							to_int(position.x * 1000.f),
							to_int(position.y * 1000.f),
							to_int(position.z * 1000.f),
							to_int(surface.uvs[i].x * 1000.f),
							to_int(surface.uvs[i].y * 1000.f) //
					}
			);
		}
	}
	std::sort(corners.begin(), corners.end());
	return corners;
}

StdVector<Corner> get_corners(const blocky::BakedModel &model, const int turns) {
	return get_corners(model, [turns](const Vector3f v) { return turn_vector(v, turns); });
}

// Direction in which a side of the base model is. Zero if the model has no such side.
Vector3i get_side_direction(const blocky::BakedModel &model, const int base_side, const int turns) {
	for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
		// Neighbor tiles have corners in common, so the center tells which tile it is
		const blocky::BakedModel::SideSurface &surface = model.model.sides_surfaces[side][0];
		float u = 0.f;
		for (const Vector2f &uv : surface.uvs) {
			u += uv.x / surface.uvs.size();
		}
		if (!surface.uvs.empty() && static_cast<int>(u * ATLAS_SIZE) == base_side) {
			const Vector3f direction = turn_vector(to_vec3f(Cube::g_side_normals[side]), turns);
			return Vector3i(to_int(direction.x), to_int(direction.y), to_int(direction.z));
		}
	}
	return Vector3i();
}

Ref<godot::VoxelBuffer> make_buffer(const Vector3i size) {
	Ref<godot::VoxelBuffer> buffer;
	buffer.instantiate();
	buffer->create(size.x, size.y, size.z);
	return buffer;
}

int turn_id(const VoxelBlockyTypeLibrary &library, const int id, const int turns, bool &is_mapped) {
	Ref<godot::VoxelBuffer> buffer = make_buffer(Vector3i(1, 1, 1));
	buffer->get_buffer().fill(id, CHANNEL);
	const PackedInt32Array unmapped_ids = library.rotate_buffer_90(buffer, turns, CHANNEL);
	is_mapped = unmapped_ids.size() == 0;
	const int turned_id = buffer->get_buffer().get_voxel(Vector3i(), CHANNEL);
	if (!is_mapped) {
		ZN_TEST_ASSERT(unmapped_ids.size() == 1 && unmapped_ids[0] == id);
		ZN_TEST_ASSERT(turned_id == id);
	}
	return turned_id;
}

// Returns how many IDs were mapped. An ID must be mapped if, and only if, there are models that look like the turned
// one, for each number of turns.
unsigned int check_models(const Ref<VoxelBlockyAttribute> &attribute, const bool is_axis) {
	TypedArray<VoxelBlockyType> types;
	types.append(make_air_type());
	types.append(make_type("turning", attribute, 0));
	const Ref<VoxelBlockyTypeLibrary> library = make_library(types);
	const StdVector<blocky::BakedModel> &models = library->get_baked_data().models;
	ZN_TEST_ASSERT(models.size() == attribute->get_used_values().size() + 1);

	// The base model lies along the default axis
	Vector3i default_direction;
	default_direction[is_axis ? attribute->get_default_value() : 0] = 1;
	const int base_side = Cube::dir_to_side(default_direction);

	const auto looks_same = [&models, is_axis, base_side](const int id, const int turned_id, const int turns) {
		if (is_axis) {
			// An axis has no direction, so the other models only have to lie along the same line
			const Vector3i expected = get_side_direction(models[id], base_side, turns);
			const Vector3i direction = get_side_direction(models[turned_id], base_side, 0);
			ZN_TEST_ASSERT(expected != Vector3i() && direction != Vector3i());
			return direction == expected || direction == -expected;
		}
		return get_corners(models[id], turns) == get_corners(models[turned_id], 0);
	};

	unsigned int mapped_count = 0;
	for (unsigned int id = 1; id < models.size(); ++id) {
		ZN_TEST_ASSERT(get_corners(models[id], 0).size() == 4 * Cube::SIDE_COUNT);
		bool has_models = true;
		for (int turns = 1; turns < 4; ++turns) {
			bool has_model = false;
			for (unsigned int other_id = 1; other_id < models.size(); ++other_id) {
				has_model = has_model || looks_same(id, other_id, turns);
			}
			has_models = has_models && has_model;
		}
		for (int turns = 1; turns < 4; ++turns) {
			bool is_mapped;
			const int turned_id = turn_id(**library, id, turns, is_mapped);
			ZN_TEST_ASSERT(is_mapped == has_models);
			if (is_mapped) {
				ZN_TEST_ASSERT(looks_same(id, turned_id, turns));
				++mapped_count;
			}
			// The same in the other direction
			bool is_mapped2;
			ZN_TEST_ASSERT(turn_id(**library, id, turns - 4, is_mapped2) == turned_id);
			ZN_TEST_ASSERT(is_mapped2 == is_mapped);
		}
	}
	return mapped_count;
}

template <typename T>
Ref<T> make_attribute(const int default_value) {
	Ref<T> attribute;
	attribute.instantiate();
	attribute->set_default_value(default_value);
	return attribute;
}

// Checks models that were made from the base model, which is turned like the default value: turned back from it, and
// then to their own value, it must look the same.
void check_baked_models(const Ref<VoxelBlockyAttribute> &attribute) {
	const auto make_base_model = []() {
		Ref<VoxelBlockyModelCube> cube = make_cube(0);
		const AABB box(Vector3(0.125, 0.0, 0.25), Vector3(0.5, 0.75, 0.125));
		cube->set_collision_aabbs(Span<const AABB>(&box, 1));
		return cube;
	};
	Ref<VoxelBlockyType> plain_type = make_type("plain", Ref<VoxelBlockyAttribute>(), 0);
	plain_type->set_base_model(make_base_model());
	Ref<VoxelBlockyType> turning_type = make_type("turning", attribute, 0);
	turning_type->set_base_model(make_base_model());

	TypedArray<VoxelBlockyType> types;
	types.append(make_air_type());
	types.append(plain_type);
	types.append(turning_type);
	const Ref<VoxelBlockyTypeLibrary> library = make_library(types);
	const StdVector<blocky::BakedModel> &models = library->get_baked_data().models;
	ZN_TEST_ASSERT(models.size() == attribute->get_used_values().size() + 2);
	const blocky::BakedModel &base_model = models[1];
	ZN_TEST_ASSERT(base_model.box_collision_aabbs.size() == 1);

	const math::OrthoBasis default_basis = math::get_ortho_basis_from_index(
			attribute->get_ortho_rotation_index_from_value(attribute->get_default_value())
	);
	for (const uint8_t value : attribute->get_used_values()) {
		const math::OrthoBasis basis =
				math::get_ortho_basis_from_index(attribute->get_ortho_rotation_index_from_value(value));
		const auto turn = [&default_basis, &basis](const Vector3f v) {
			return to_vec3f(basis.x) * math::dot(v, to_vec3f(default_basis.x)) +
					to_vec3f(basis.y) * math::dot(v, to_vec3f(default_basis.y)) +
					to_vec3f(basis.z) * math::dot(v, to_vec3f(default_basis.z));
		};
		const int id = library->get_model_index_single_attribute("turning", value);
		ZN_TEST_ASSERT(id > 1);
		const blocky::BakedModel &model = models[id];
		ZN_TEST_ASSERT(get_corners(model, 0) == get_corners(base_model, turn));

		ZN_TEST_ASSERT(model.box_collision_aabbs.size() == 1);
		const AABB base_box = base_model.box_collision_aabbs[0];
		const Vector3f corner0 = turn(to_vec3f(base_box.position) - Vector3f(0.5f));
		const Vector3f corner1 = turn(to_vec3f(base_box.position + base_box.size) - Vector3f(0.5f));
		const Vector3f min_corner = math::min(corner0, corner1) + Vector3f(0.5f);
		const Vector3f max_corner = math::max(corner0, corner1) + Vector3f(0.5f);
		const Vector3f position = to_vec3f(model.box_collision_aabbs[0].position);
		const Vector3f size = to_vec3f(model.box_collision_aabbs[0].size);
		// These numbers have no rounding errors
		const bool is_box_turned = position == min_corner && size == max_corner - min_corner;
		if (!is_box_turned) {
			ZN_PRINT_ERROR(
					format("Attribute {} with default {}, value {}: the base box at {} with size {} became {} with "
						   "size {}, expected {} with size {}",
						   GodotStringWrapper(attribute->get_attribute_name()),
						   static_cast<int>(attribute->get_default_value()),
						   static_cast<int>(value),
						   to_vec3f(base_box.position),
						   to_vec3f(base_box.size),
						   position,
						   size,
						   min_corner,
						   max_corner - min_corner)
			);
		}
		ZN_TEST_ASSERT(is_box_turned);
	}
}

// The side of the base model that points to the default direction must point to the direction of each variant
void check_baked_directions(const Ref<VoxelBlockyAttribute> &attribute, Span<const Vector3i> directions) {
	TypedArray<VoxelBlockyType> types;
	types.append(make_air_type());
	types.append(make_type("turning", attribute, 0));
	const Ref<VoxelBlockyTypeLibrary> library = make_library(types);
	const int base_side = Cube::dir_to_side(directions[attribute->get_default_value()]);
	const bool is_axis = directions.size() == VoxelBlockyAttributeAxis::AXIS_COUNT;
	for (const uint8_t value : attribute->get_used_values()) {
		const int id = library->get_model_index_single_attribute("turning", value);
		const Vector3i direction = get_side_direction(library->get_baked_data().models[id], base_side, 0);
		ZN_TEST_ASSERT(direction == directions[value] || (is_axis && direction == -directions[value]));
	}
}

} // namespace

// Defaults that are not turned: these models never depended on the order of the two rotations
void test_blocky_type_rotation_baked_models_default_not_turned() {
	check_baked_models(make_attribute<VoxelBlockyAttributeDirection>(VoxelBlockyAttributeDirection::DIR_NEGATIVE_Z));
	check_baked_models(make_attribute<VoxelBlockyAttributeAxis>(VoxelBlockyAttributeAxis::AXIS_Z));
	const Ref<VoxelBlockyAttributeRotation> rotation =
			make_attribute<VoxelBlockyAttributeRotation>(math::ORTHO_ROTATION_IDENTITY);
	check_baked_models(rotation);
	rotation->set_horizontal_roll_enabled(true);
	check_baked_models(rotation);
}

void test_blocky_type_rotation_baked_models() {
	using Axis = VoxelBlockyAttributeAxis;
	using Direction = VoxelBlockyAttributeDirection;
	using Rotation = VoxelBlockyAttributeRotation;

	const Vector3i directions[Direction::DIR_COUNT] = { Vector3i(-1, 0, 0), Vector3i(1, 0, 0),	Vector3i(0, -1, 0),
														Vector3i(0, 1, 0),	Vector3i(0, 0, -1), Vector3i(0, 0, 1) };
	const Vector3i axes[Axis::AXIS_COUNT] = { Vector3i(1, 0, 0), Vector3i(0, 1, 0), Vector3i(0, 0, 1) };

	for (int default_value = 0; default_value < Direction::DIR_COUNT; ++default_value) {
		for (int horizontal_only = 0; horizontal_only < 2; ++horizontal_only) {
			const Ref<Direction> attribute = make_attribute<Direction>(default_value);
			attribute->set_horizontal_only(horizontal_only == 1);
			check_baked_models(attribute);
			check_baked_directions(attribute, Span<const Vector3i>(directions, Direction::DIR_COUNT));
		}
	}
	for (int default_value = 0; default_value < Axis::AXIS_COUNT; ++default_value) {
		for (int horizontal_only = 0; horizontal_only < 2; ++horizontal_only) {
			const Ref<Axis> attribute = make_attribute<Axis>(default_value);
			attribute->set_horizontal_only(horizontal_only == 1);
			check_baked_models(attribute);
			check_baked_directions(attribute, Span<const Vector3i>(axes, Axis::AXIS_COUNT));
		}
	}
	for (int default_value = 0; default_value < math::ORTHO_ROTATION_COUNT; ++default_value) {
		const Ref<Rotation> attribute = make_attribute<Rotation>(default_value);
		attribute->set_horizontal_roll_enabled(true);
		check_baked_models(attribute);
		attribute->set_horizontal_roll_enabled(false);
		check_baked_models(attribute);
	}
}

// Turned types must look like their turned model, whatever the default value is
void test_blocky_type_rotation_models() {
	using Axis = VoxelBlockyAttributeAxis;
	using Direction = VoxelBlockyAttributeDirection;
	using Rotation = VoxelBlockyAttributeRotation;

	for (int default_value = 0; default_value < Direction::DIR_COUNT; ++default_value) {
		const Ref<Direction> attribute = make_attribute<Direction>(default_value);
		// Up and down have only one rotation, so they can't be mapped
		ZN_TEST_ASSERT(check_models(attribute, false) == 4 * 3);
		attribute->set_horizontal_only(true);
		ZN_TEST_ASSERT(check_models(attribute, false) == 4 * 3);
	}
	for (int default_value = 0; default_value < Axis::AXIS_COUNT; ++default_value) {
		const Ref<Axis> attribute = make_attribute<Axis>(default_value);
		ZN_TEST_ASSERT(check_models(attribute, true) == 3 * 3);
		attribute->set_horizontal_only(true);
		ZN_TEST_ASSERT(check_models(attribute, true) == 2 * 3);
	}
	for (int default_value = 0; default_value < math::ORTHO_ROTATION_COUNT; ++default_value) {
		const Ref<Rotation> attribute = make_attribute<Rotation>(default_value);
		attribute->set_horizontal_roll_enabled(true);
		// All rotations exist
		ZN_TEST_ASSERT(check_models(attribute, false) == math::ORTHO_ROTATION_COUNT * 3);
		attribute->set_horizontal_roll_enabled(false);
		// The used rotations can be turned into each other
		ZN_TEST_ASSERT(check_models(attribute, false) == attribute->get_used_values().size() * 3);
	}
}

// Models that were made for a value are expected to be turned like it says. Other attributes remain.
void test_blocky_type_rotation_own_models() {
	using Direction = VoxelBlockyAttributeDirection;

	const Ref<Direction> direction = make_attribute<Direction>(Direction::DIR_POSITIVE_X);
	Ref<VoxelBlockyAttributeCustom> open;
	open.instantiate();
	open->set_attribute_name("open");
	Ref<VoxelBlockyType> type = make_type("door", direction, 0);
	TypedArray<VoxelBlockyAttribute> attributes;
	attributes.append(open);
	attributes.append(direction);
	type->set("attributes", attributes);

	StdVector<VoxelBlockyType::VariantKey> keys;
	type->generate_keys(keys, true);
	ZN_TEST_ASSERT(keys.size() == 12);
	for (size_t i = 0; i < keys.size(); ++i) {
		// Some have no model of their own
		if (i % 5 != 0) {
			type->set_variant(keys[i], make_cube(i % ATLAS_SIZE));
		}
	}
	TypedArray<VoxelBlockyType> types;
	types.append(make_air_type());
	types.append(type);
	const Ref<VoxelBlockyTypeLibrary> library = make_library(types);

	// One turn brings +X to +Z
	const int directions[4] = {
		Direction::DIR_POSITIVE_X, Direction::DIR_POSITIVE_Z, Direction::DIR_NEGATIVE_X, Direction::DIR_NEGATIVE_Z
	};
	const auto get_id = [&library](const int direction_value, const int open_value) {
		Dictionary values;
		values["direction"] = direction_value;
		values["open"] = open_value;
		const int id = library->get_model_index_with_attributes("door", values);
		ZN_TEST_ASSERT(id > 0);
		return id;
	};
	for (int open_value = 0; open_value < 2; ++open_value) {
		for (int turns = 1; turns < 4; ++turns) {
			bool is_mapped;
			for (int i = 0; i < 4; ++i) {
				const int turned_id = turn_id(**library, get_id(directions[i], open_value), turns, is_mapped);
				ZN_TEST_ASSERT(is_mapped);
				ZN_TEST_ASSERT(turned_id == get_id(directions[(i + turns) % 4], open_value));
			}
			turn_id(**library, get_id(Direction::DIR_POSITIVE_Y, open_value), turns, is_mapped);
			ZN_TEST_ASSERT(!is_mapped);
		}
	}
}

// Compared with the same done voxel by voxel. Four turns must give the same buffer.
void test_blocky_type_rotation_random_buffers() {
	RandomPCG rng;
	rng.seed(351);

	TypedArray<VoxelBlockyType> types;
	types.append(make_air_type());
	types.append(make_type("plain", Ref<VoxelBlockyAttribute>(), 0));
	types.append(make_type("direction", make_attribute<VoxelBlockyAttributeDirection>(1), 1));
	types.append(make_type("axis", make_attribute<VoxelBlockyAttributeAxis>(0), 2));
	types.append(make_type("rotation", make_attribute<VoxelBlockyAttributeRotation>(13), 3));
	const Ref<VoxelBlockyTypeLibrary> library = make_library(types);
	const int model_count = library->get_baked_data().models.size();
	// Some IDs are not in the library
	const int id_count = model_count + 3;

	// Turning single voxels is tested separately. -1: not mapped.
	StdVector<std::array<int, 4>> turned_ids;
	for (int id = 0; id < id_count; ++id) {
		std::array<int, 4> ids = { id, id, id, id };
		for (int turns = 1; turns < 4; ++turns) {
			bool is_mapped;
			ids[turns] = turn_id(**library, id, turns, is_mapped);
			if (!is_mapped) {
				ids[turns] = -1;
			}
		}
		turned_ids.push_back(ids);
	}

	for (unsigned int buffer_index = 0; buffer_index < 60; ++buffer_index) {
		const Vector3i size(1 + rng.rand(9), 1 + rng.rand(9), 1 + rng.rand(9));
		const Ref<godot::VoxelBuffer> original = make_buffer(size);
		VoxelBuffer &voxels = original->get_buffer();
		if (rng.rand(4) == 0) {
			voxels.set_channel_depth(CHANNEL, VoxelBuffer::DEPTH_8_BIT);
		}
		const bool is_uniform = rng.rand(5) == 0;
		if (is_uniform) {
			voxels.fill(rng.rand(id_count), CHANNEL);
		}
		Box3i(Vector3i(), size).for_each_cell([&](const Vector3i position) {
			if (!is_uniform && rng.rand(3) != 0) {
				voxels.set_voxel(rng.rand(id_count), position, CHANNEL);
			}
			voxels.set_voxel(rng.rand(256), position, VoxelBuffer::CHANNEL_COLOR);
			if (rng.rand(5) == 0) {
				voxels.get_or_create_voxel_metadata(position)->set_u64(rng.rand());
			}
		});

		const auto copy = [&voxels, size]() {
			const Ref<godot::VoxelBuffer> buffer = make_buffer(size);
			voxels.copy_to(buffer->get_buffer(), true);
			return buffer;
		};

		for (int turns = -5; turns < 9; ++turns) {
			const int positive_turns = (turns + 8) % 4;
			const Ref<godot::VoxelBuffer> turned = copy();
			const PackedInt32Array unmapped_ids = library->rotate_buffer_90(turned, turns, CHANNEL);
			StdVector<int> expected_unmapped_ids;
			const VoxelBuffer &turned_voxels = turned->get_buffer();
			ZN_TEST_ASSERT(
					turned_voxels.get_size() == (positive_turns % 2 == 0 ? size : Vector3i(size.z, size.y, size.x))
			);
			ZN_TEST_ASSERT(turned_voxels.get_voxel_metadata().size() == voxels.get_voxel_metadata().size());

			Box3i(Vector3i(), size).for_each_cell([&](const Vector3i position) {
				const Vector3i turned_position = turn_position(position, size, positive_turns);
				const int id = voxels.get_voxel(position, CHANNEL);
				int expected_id = turned_ids[id][positive_turns];
				if (expected_id < 0) {
					expected_id = id;
					expected_unmapped_ids.push_back(id);
				}
				ZN_TEST_ASSERT(static_cast<int>(turned_voxels.get_voxel(turned_position, CHANNEL)) == expected_id);
				ZN_TEST_ASSERT(
						turned_voxels.get_voxel(turned_position, VoxelBuffer::CHANNEL_COLOR) ==
						voxels.get_voxel(position, VoxelBuffer::CHANNEL_COLOR)
				);
				const VoxelMetadata *metadata = voxels.get_voxel_metadata(position);
				const VoxelMetadata *turned_metadata = turned_voxels.get_voxel_metadata(turned_position);
				ZN_TEST_ASSERT((metadata == nullptr) == (turned_metadata == nullptr));
				ZN_TEST_ASSERT(metadata == nullptr || metadata->equals(*turned_metadata));
			});

			std::sort(expected_unmapped_ids.begin(), expected_unmapped_ids.end());
			expected_unmapped_ids.erase(
					std::unique(expected_unmapped_ids.begin(), expected_unmapped_ids.end()), expected_unmapped_ids.end()
			);
			ZN_TEST_ASSERT(unmapped_ids.size() == static_cast<int64_t>(expected_unmapped_ids.size()));
			for (size_t i = 0; i < expected_unmapped_ids.size(); ++i) {
				ZN_TEST_ASSERT(unmapped_ids[i] == expected_unmapped_ids[i]);
			}
		}

		const Ref<godot::VoxelBuffer> turned = copy();
		for (int i = 0; i < 4; ++i) {
			library->rotate_buffer_90(turned, 1, CHANNEL);
		}
		ZN_TEST_ASSERT(turned->get_buffer().equals(voxels));
		ZN_TEST_ASSERT(turned->get_buffer().get_voxel_metadata().size() == voxels.get_voxel_metadata().size());
		const FlatMapMoveOnly<Vector3i, VoxelMetadata> &metadata_map = voxels.get_voxel_metadata();
		for (unsigned int i = 0; i < metadata_map.size(); ++i) {
			const VoxelMetadata *metadata = turned->get_buffer().get_voxel_metadata(metadata_map.get_key_at_index(i));
			ZN_TEST_ASSERT(metadata != nullptr && metadata->equals(metadata_map.get_value_at_index(i)));
		}
	}
}

void test_blocky_type_rotation_unmapped_ids() {
	// Turned IDs that an 8-bit channel can't have
	TypedArray<VoxelBlockyType> types;
	types.append(make_air_type());
	for (int i = 1; i < 253; ++i) {
		types.append(make_type(String("plain_{0}").format(varray(i)), Ref<VoxelBlockyAttribute>(), 0));
	}
	types.append(make_type("direction", make_attribute<VoxelBlockyAttributeDirection>(0), 1));
	const Ref<VoxelBlockyTypeLibrary> library = make_library(types);
	const int first_id = library->get_model_index_single_attribute("direction", 0);
	ZN_TEST_ASSERT(first_id == 253);

	// The values are -X, +X, -Y, +Y, -Z and +Z. One turn brings -X to -Z, which is 257.
	const Ref<godot::VoxelBuffer> wide = make_buffer(Vector3i(2, 1, 1));
	wide->get_buffer().set_voxel(253, Vector3i(0, 0, 0), CHANNEL);
	wide->get_buffer().set_voxel(5, Vector3i(1, 0, 0), CHANNEL);
	const Ref<godot::VoxelBuffer> narrow = make_buffer(Vector3i(2, 1, 1));
	narrow->get_buffer().set_channel_depth(CHANNEL, VoxelBuffer::DEPTH_8_BIT);
	narrow->get_buffer().set_voxel(253, Vector3i(0, 0, 0), CHANNEL);
	narrow->get_buffer().set_voxel(5, Vector3i(1, 0, 0), CHANNEL);

	ZN_TEST_ASSERT(library->rotate_buffer_90(wide, 1, CHANNEL).size() == 0);
	ZN_TEST_ASSERT(wide->get_buffer().get_voxel(Vector3i(0, 0, 0), CHANNEL) == 257);
	ZN_TEST_ASSERT(wide->get_buffer().get_voxel(Vector3i(0, 0, 1), CHANNEL) == 5);

	const PackedInt32Array unmapped_ids = library->rotate_buffer_90(narrow, 1, CHANNEL);
	ZN_TEST_ASSERT(unmapped_ids.size() == 1 && unmapped_ids[0] == 253);
	ZN_TEST_ASSERT(narrow->get_buffer().get_voxel(Vector3i(0, 0, 0), CHANNEL) == 253);
	ZN_TEST_ASSERT(narrow->get_buffer().get_voxel(Vector3i(0, 0, 1), CHANNEL) == 5);

	// Two turns bring -X to +X, which is 254 and would fit. But one turn doesn't, so this is not mapped either.
	bool is_mapped;
	ZN_TEST_ASSERT(turn_id(**library, 253, 2, is_mapped) == 254 && is_mapped);
	const PackedInt32Array unmapped_ids2 = library->rotate_buffer_90(narrow, 2, CHANNEL);
	ZN_TEST_ASSERT(unmapped_ids2.size() == 1 && unmapped_ids2[0] == 253);
	ZN_TEST_ASSERT(narrow->get_buffer().get_voxel(Vector3i(0, 0, 1), CHANNEL) == 253);
}

} // namespace zylann::voxel::tests
