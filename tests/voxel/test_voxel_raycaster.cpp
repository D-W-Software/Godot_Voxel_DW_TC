#include "test_voxel_raycaster.h"
#include "../../edition/raycast.h"
#include "../../edition/voxel_raycast_result.h"
#include "../../edition/voxel_raycaster.h"
#include "../../edition/voxel_tool.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../terrain/volume/voxel_volume.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/math/funcs.h"
#include "../../util/math/vector3d.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <cstdio>
#include <limits>

namespace zylann::voxel::tests {

namespace {

// Rays that pass the edge of a side closer than this, as a part of the size of the side, are left out. Rounding decides
// on which side of the edge they pass.
constexpr double EDGE_MARGIN = 0.0001;

constexpr uint32_t MASK_SOLID = 1;
constexpr uint32_t MASK_LIQUID = 2;
constexpr uint32_t MASK_ALL = 0xffffffff;

struct TestModel {
	StdVector<AABB> boxes;
	uint32_t mask = MASK_SOLID;
};

// The ID of a voxel is the index of its model. The first one is air.
StdVector<TestModel> make_models() {
	const AABB cube(Vector3(0, 0, 0), Vector3(1, 1, 1));
	const AABB slab(Vector3(0, 0, 0), Vector3(1, 0.5, 1));
	const AABB step(Vector3(0.5, 0.5, 0), Vector3(0.5, 0.5, 1));
	const AABB post(Vector3(0.375, 0, 0.25), Vector3(0.25, 1, 0.375));
	StdVector<TestModel> models;
	models.resize(6);
	models[1].boxes.push_back(cube);
	models[2].boxes.push_back(slab);
	// Not in the order in which most rays hit them
	models[3].boxes.push_back(slab);
	models[3].boxes.push_back(step);
	models[4].boxes.push_back(post);
	models[5].boxes.push_back(cube);
	models[5].mask = MASK_LIQUID;
	return models;
}

Ref<VoxelMesherBlocky> make_blocky_mesher(Span<const TestModel> models) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	library->add_model(air);
	for (unsigned int i = 1; i < models.size(); ++i) {
		Ref<VoxelBlockyModelCube> model;
		model.instantiate();
		model->set_collision_aabbs(to_span_const(models[i].boxes));
		model->set_collision_mask(models[i].mask);
		library->add_model(model);
	}
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

// What the reference knows about a node
struct TestVoxel {
	Vector3i position;
	unsigned int id = 0;
};

struct TestNode {
	Transform3D to_world;
	StdVector<TestVoxel> voxels;
};

struct ReferenceHit {
	bool hit = false;
	// The result depends on rounding
	bool unclear = false;
	double distance = std::numeric_limits<double>::infinity();
	unsigned int node_index = 0;
	Vector3i position;
	Vector3i previous_position;
	Vector3d normal;
};

Vector3d to_vec3d(const Vector3 v) {
	return Vector3d(v.x, v.y, v.z);
}

// Where a line goes through a box that can be turned, scaled and skewed
struct BoxCrossing {
	bool crossed = false;
	double enter = std::numeric_limits<double>::infinity();
	double exit = -std::numeric_limits<double>::infinity();
	// Side through which the line enters
	Vector3i side;
	Vector3d normal;
	// Where it is so close to an edge that rounding decides if it was crossed
	double first_edge = std::numeric_limits<double>::infinity();
};

// Checks the 6 sides one by one in world space. Nothing is turned into the space of the node, so this has nothing in
// common with the code under test. `corner` is relative to the origin of the ray.
BoxCrossing cross_box(const Vector3d corner, const FixedArray<Vector3d, 3> &edges, const Vector3d dir) {
	BoxCrossing crossing;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const Vector3d u = edges[(axis + 1) % 3];
		const Vector3d v = edges[(axis + 2) % 3];
		const Vector3d n = math::cross(u, v);
		const double n_length = math::length(n);
		const double facing = math::dot(n, dir) / n_length;
		if (Math::abs(facing) < 1e-9) {
			// The line is parallel to both sides. If it goes through the box, it does it through other sides.
			continue;
		}
		for (unsigned int side = 0; side < 2; ++side) {
			const Vector3d side_corner = side == 0 ? corner : corner + edges[axis];
			const double t = math::dot(n, side_corner) / (n_length * facing);
			const Vector3d q = dir * t - side_corner;
			const double a = math::dot(math::cross(q, v), n) / (n_length * n_length);
			const double b = math::dot(math::cross(u, q), n) / (n_length * n_length);
			const double nearest_edge = math::min(math::min(a, 1.0 - a), math::min(b, 1.0 - b));
			if (Math::abs(nearest_edge) < EDGE_MARGIN) {
				crossing.first_edge = math::min(crossing.first_edge, t);
			}
			if (nearest_edge < 0.0) {
				continue;
			}
			crossing.crossed = true;
			if (t < crossing.enter) {
				crossing.enter = t;
				crossing.side = Vector3i();
				crossing.side[axis] = side == 0 ? -1 : 1;
				crossing.normal = n * ((facing > 0 ? -1.0 : 1.0) / n_length);
			}
			crossing.exit = math::max(crossing.exit, t);
		}
	}
	return crossing;
}

// Slow and simple: checks every collision box of every voxel
ReferenceHit raycast_reference(
		Span<const TestNode> nodes,
		Span<const TestModel> models,
		const Vector3 origin,
		const Vector3 direction,
		const double max_distance,
		const uint32_t mask
) {
	ReferenceHit result;
	double first_edge = std::numeric_limits<double>::infinity();
	const Vector3d dir = to_vec3d(direction) / math::length(to_vec3d(direction));

	for (unsigned int node_index = 0; node_index < nodes.size(); ++node_index) {
		const TestNode &node = nodes[node_index];
		FixedArray<Vector3d, 3> axes;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			axes[axis] = to_vec3d(node.to_world.basis.get_column(axis));
		}
		const Vector3d node_origin = to_vec3d(node.to_world.origin) - to_vec3d(origin);

		for (const TestVoxel &voxel : node.voxels) {
			const TestModel &model = models[voxel.id];
			if ((model.mask & mask) == 0) {
				continue;
			}
			const Vector3d voxel_corner = node_origin + axes[0] * double(voxel.position.x) +
					axes[1] * double(voxel.position.y) + axes[2] * double(voxel.position.z);
			const BoxCrossing cell = cross_box(voxel_corner, axes, dir);
			if (cell.first_edge > -EDGE_MARGIN) {
				first_edge = math::min(first_edge, cell.first_edge);
			}
			// The voxel in which the ray starts is not hit
			if (!cell.crossed || cell.enter < 0.0) {
				continue;
			}
			for (const AABB &box : model.boxes) {
				const Vector3d box_corner = voxel_corner + axes[0] * double(box.position.x) +
						axes[1] * double(box.position.y) + axes[2] * double(box.position.z);
				FixedArray<Vector3d, 3> edges;
				for (unsigned int axis = 0; axis < 3; ++axis) {
					edges[axis] = axes[axis] * double(box.size[axis]);
				}
				const BoxCrossing crossing = cross_box(box_corner, edges, dir);
				first_edge = math::min(first_edge, crossing.first_edge);
				if (Math::abs(crossing.enter - max_distance) < EDGE_MARGIN) {
					result.unclear = true;
				}
				if (!crossing.crossed || crossing.enter > max_distance) {
					continue;
				}
				if (result.hit && Math::abs(crossing.enter - result.distance) < EDGE_MARGIN &&
					node_index != result.node_index) {
					// Equally far. Whether that is exactly the same is tested elsewhere.
					result.unclear = true;
				}
				if (crossing.enter < result.distance) {
					result.hit = true;
					result.distance = crossing.enter;
					result.node_index = node_index;
					result.position = voxel.position;
					result.previous_position = voxel.position + cell.side;
					result.normal = crossing.normal;
				}
			}
		}
	}
	if (first_edge <= math::min(result.distance, max_distance) + EDGE_MARGIN) {
		result.unclear = true;
	}
	return result;
}

double rand_double(RandomPCG &rng, const double min_value, const double max_value) {
	return min_value + (max_value - min_value) * (double(rng.rand()) / double(0xffffffff));
}

Vector3 rand_vector3(RandomPCG &rng, const double extent) {
	const double x = rand_double(rng, -extent, extent);
	const double y = rand_double(rng, -extent, extent);
	const double z = rand_double(rng, -extent, extent);
	return Vector3(x, y, z);
}

Vector3 rand_direction(RandomPCG &rng) {
	while (true) {
		const Vector3 v = rand_vector3(rng, 1.0);
		const real_t length = v.length();
		if (length > 0.1 && length < 1.0) {
			return v / length;
		}
	}
}

// From a fifth to five times the size
double rand_scale(RandomPCG &rng) {
	return Math::pow(5.0, rand_double(rng, -1.0, 1.0));
}

Basis rand_rotation(RandomPCG &rng) {
	// One after the other, because compilers differ in which argument they evaluate first
	const Vector3 axis = rand_direction(rng);
	const double angle = rand_double(rng, 0.0, math::TAU<double>);
	return Basis(axis, angle);
}

constexpr unsigned int TRANSFORM_KIND_COUNT = 7;

Transform3D rand_transform(RandomPCG &rng, const unsigned int kind) {
	const Vector3 origin = rand_vector3(rng, 50.0);
	Vector3 scale;
	scale.x = rand_scale(rng);
	scale.y = rand_scale(rng);
	scale.z = rand_scale(rng);
	switch (kind) {
		case 0:
			return Transform3D(Basis(), origin);
		case 1:
			return Transform3D(rand_rotation(rng), origin);
		case 2:
			return Transform3D(rand_rotation(rng) * Basis::from_scale(Vector3(scale.x, scale.x, scale.x)), origin);
		case 3:
			return Transform3D(rand_rotation(rng) * Basis::from_scale(scale), origin);
		case 4:
			// Mirrored
			return Transform3D(rand_rotation(rng) * Basis::from_scale(Vector3(scale.x, -scale.y, scale.z)), origin);
		case 5: {
			// Turned under a parent that is scaled, so voxels are skewed
			const Basis turned = rand_rotation(rng);
			return Transform3D(Basis::from_scale(scale) * turned, origin);
		}
		default:
			// Far away. Coordinates have steps of about a hundredth there.
			return Transform3D(rand_rotation(rng), origin + rand_direction(rng) * 100000.0);
	}
}

// Fills a volume with random voxels, and returns what is in it
void fill_randomly(
		VoxelTool &tool,
		RandomPCG &rng,
		const unsigned int voxel_count,
		const int extent,
		const unsigned int model_count,
		StdVector<TestVoxel> &out_voxels
) {
	const Vector3i size = Vector3iUtil::create(2 * extent);
	StdVector<unsigned int> ids;
	ids.resize(Vector3iUtil::get_volume_u64(size), 0);
	for (unsigned int i = 0; i < voxel_count; ++i) {
		ids[rng.rand(ids.size())] = 1 + rng.rand(model_count - 1);
	}
	for (unsigned int i = 0; i < ids.size(); ++i) {
		if (ids[i] != 0) {
			const Vector3i position = Vector3iUtil::from_zxy_index(i, size) - Vector3iUtil::create(extent);
			tool.set_voxel(position, ids[i]);
			out_voxels.push_back(TestVoxel{ position, ids[i] });
		}
	}
}

struct RayStats {
	unsigned int hits = 0;
	unsigned int misses = 0;
	unsigned int unclear = 0;
};

StdString to_text(const double distance, const Vector3 normal) {
	// Enough digits to tell numbers with 32 bits apart
	char text[200];
	snprintf(
			text,
			sizeof(text),
			"distance %.9g, normal (%.9g, %.9g, %.9g)",
			distance,
			double(normal.x),
			double(normal.y),
			double(normal.z)
	);
	return text;
}

StdString to_text(const Ref<VoxelRaycastResult> &hit) {
	if (hit.is_null()) {
		return "no hit";
	}
	return format(
			"voxel {}, previous voxel {}, {}",
			hit->position,
			hit->previous_position,
			to_text(hit->distance_along_ray, hit->normal)
	);
}

StdString to_text(const ReferenceHit &hit) {
	if (!hit.hit) {
		return "no hit";
	}
	return format(
			"voxel {}, previous voxel {}, {}",
			hit.position,
			hit.previous_position,
			to_text(hit.distance, Vector3(hit.normal.x, hit.normal.y, hit.normal.z))
	);
}

// Like `ZN_TEST_ASSERT`, and prints what was hit if it fails
#define TEST_HIT(m_condition, m_hit)                                                                                   \
	if (!(m_condition)) {                                                                                              \
		ZN_PRINT_ERROR(format("Unexpected result: {}", to_text(m_hit)));                                               \
		ZN_TEST_ASSERT(m_condition);                                                                                   \
	}

// Tells what is different from the reference, or returns null
const char *find_difference(const ReferenceHit &expected, const Ref<VoxelRaycastResult> &hit, RayStats &stats) {
	if (expected.unclear) {
		++stats.unclear;
		return nullptr;
	}
	if (!expected.hit) {
		++stats.misses;
		return hit.is_valid() ? "hit something" : nullptr;
	}
	++stats.hits;
	if (hit.is_null()) {
		return "hit nothing";
	}
	if (hit->position != expected.position) {
		return "voxel";
	}
	if (hit->previous_position != expected.previous_position) {
		return "previous voxel";
	}
	// What a number with 32 bits can hold
	if (!(Math::abs(hit->distance_along_ray - expected.distance) < 0.000001 + 0.0000003 * expected.distance)) {
		return "distance";
	}
	if (!(math::distance(to_vec3d(hit->normal), expected.normal) < 0.00001)) {
		return "normal";
	}
	return nullptr;
}

} // namespace

// Rays at one volume find the same as a search through all boxes
void test_raycast_volume_random() {
	const StdVector<TestModel> models = make_models();
	StdVector<TestModel> cubes_models;
	cubes_models.resize(2);
	cubes_models[1] = models[1];

	RandomPCG rng;
	rng.seed(131183);
	unsigned int hit_count = 0;

	for (unsigned int round = 0; round < 12 * TRANSFORM_KIND_COUNT; ++round) {
		const unsigned int kind = round % TRANSFORM_KIND_COUNT;
		const bool use_cubes = (round / TRANSFORM_KIND_COUNT) % 3 == 2;
		Span<const TestModel> used_models = to_span_const(use_cubes ? cubes_models : models);

		VoxelVolume *volume = memnew(VoxelVolume);
		Ref<VoxelTool> tool = volume->get_voxel_tool();
		if (use_cubes) {
			Ref<VoxelMesherCubes> mesher;
			mesher.instantiate();
			volume->set_mesher(mesher);
			tool->set_channel(VoxelBuffer::CHANNEL_COLOR);
		} else {
			volume->set_mesher(make_blocky_mesher(used_models));
			tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
		}
		TestNode node;
		const int extent = 10;
		fill_randomly(**tool, rng, 250, extent, used_models.size(), node.voxels);
		node.to_world = rand_transform(rng, kind);
		volume->set_transform(node.to_world);

		RayStats stats;
		for (unsigned int ray_index = 0; ray_index < 200; ++ray_index) {
			// Every fourth ray starts inside
			const double start_extent = (ray_index % 4) == 0 ? extent : 4.0 * extent;
			const Vector3 origin = node.to_world.xform(rand_vector3(rng, start_extent));
			const Vector3 target = node.to_world.xform(rand_vector3(rng, 1.2 * extent));
			const Vector3 direction = (target - origin).normalized();
			const float max_distance = origin.distance_to(target) * rand_double(rng, 0.5, 2.0);
			const uint32_t mask = (ray_index % 3) == 0 ? MASK_SOLID : MASK_ALL;
			const ReferenceHit expected = raycast_reference(
					Span<const TestNode>(&node, 1), used_models, origin, direction, max_distance, mask
			);
			Ref<VoxelRaycastResult> hit = tool->raycast(origin, direction, max_distance, mask);
			const char *difference = find_difference(expected, hit, stats);
			if (difference != nullptr) {
				ZN_PRINT_ERROR(
						format("Wrong {} in round {} with ray {}: {}. Expected {}",
							   difference,
							   round,
							   ray_index,
							   to_text(hit),
							   to_text(expected))
				);
				ZN_TEST_ASSERT(false);
			}
		}
		memdelete(volume);
		// Checks the test itself
		if (stats.hits < 10 || stats.misses < 50 || stats.unclear > 10) {
			ZN_PRINT_ERROR(format(
					"Round {} has {} hits, {} misses, {} unclear", round, stats.hits, stats.misses, stats.unclear
			));
			ZN_TEST_ASSERT(false);
		}
		hit_count += stats.hits;
	}
	ZN_TEST_ASSERT(hit_count > 3000);
}

namespace {

// A terrain or a volume that is never in a scene tree, and what is in it
struct SceneNode {
	VoxelNode *node;
	TestNode reference;
};

// Terrain in which only the blocks that touch a box around the origin are loaded
VoxelTerrain *make_terrain(const int loaded_extent) {
	VoxelTerrain *terrain = memnew(VoxelTerrain);
	VoxelData &data = terrain->get_storage();
	// Otherwise, very long rays that hit nothing take seconds
	data.set_bounds(Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(1024)));
	const Box3i blocks = Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(loaded_extent))
								 .downscaled(data.get_block_size());
	blocks.for_each_cell([&data](const Vector3i block_position) {
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels->create(Vector3iUtil::create(data.get_block_size()));
		ZN_TEST_ASSERT(data.try_set_block(block_position, VoxelDataBlock(voxels, 0)));
	});
	return terrain;
}

Ref<VoxelTool> make_tool(VoxelNode &node) {
	Ref<VoxelTool> tool = node.get_voxel_tool();
	tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
	tool->set_value(1);
	return tool;
}

SceneNode make_node(
		RandomPCG &rng,
		const bool is_terrain,
		const Ref<VoxelMesher> &mesher,
		const unsigned int model_count,
		const unsigned int voxel_count,
		const int extent,
		const Transform3D &to_world
) {
	SceneNode scene_node;
	if (is_terrain) {
		scene_node.node = make_terrain(extent);
	} else {
		scene_node.node = memnew(VoxelVolume);
	}
	scene_node.node->set_mesher(mesher);
	scene_node.node->set_transform(to_world);
	Ref<VoxelTool> tool = make_tool(*scene_node.node);
	fill_randomly(**tool, rng, voxel_count, extent, model_count, scene_node.reference.voxels);
	scene_node.reference.to_world = to_world;
	return scene_node;
}

bool is_same_hit(const Ref<VoxelRaycastResult> &a, const Ref<VoxelRaycastResult> &b) {
	if (a.is_null() || b.is_null()) {
		return a.is_null() && b.is_null();
	}
	return a->node.get() == b->node.get() && a->position == b->position &&
			a->previous_position == b->previous_position && a->distance_along_ray == b->distance_along_ray &&
			a->normal == b->normal;
}

Array make_node_list(const StdVector<SceneNode> &nodes) {
	Array list;
	for (const SceneNode &scene_node : nodes) {
		list.push_back(scene_node.node);
	}
	return list;
}

void shuffle(Array list, RandomPCG &rng) {
	for (int i = list.size() - 1; i > 0; --i) {
		const int j = rng.rand(i + 1);
		const Variant v = list[i];
		list[i] = list[j];
		list[j] = v;
	}
}

// Volumes around the origin, of which the boxes often overlap, and sometimes terrains
StdVector<SceneNode> make_scene(
		RandomPCG &rng,
		const Ref<VoxelMesher> &mesher,
		const unsigned int model_count,
		const unsigned int terrain_count
) {
	StdVector<SceneNode> nodes;
	for (unsigned int i = 0; i < 8; ++i) {
		Transform3D to_world = rand_transform(rng, rng.rand(TRANSFORM_KIND_COUNT - 1));
		to_world.origin *= 0.4;
		const bool is_terrain = i < terrain_count;
		nodes.push_back(
				make_node(rng, is_terrain, mesher, model_count, is_terrain ? 400 : 60, is_terrain ? 16 : 5, to_world)
		);
	}
	return nodes;
}

void free_scene(StdVector<SceneNode> &nodes) {
	for (SceneNode &scene_node : nodes) {
		memdelete(scene_node.node);
	}
	nodes.clear();
}

} // namespace

// The nearest hit of several nodes is the one that a search through all of their boxes finds, in any order of the list
void test_raycast_nodes_random() {
	const StdVector<TestModel> models = make_models();
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));

	RandomPCG rng;
	rng.seed(4242);

	unsigned int terrain_hits = 0;
	unsigned int volume_hits = 0;

	for (unsigned int round = 0; round < 60; ++round) {
		StdVector<SceneNode> nodes = make_scene(rng, mesher, models.size(), round % 3);
		StdVector<TestNode> reference_nodes;
		for (const SceneNode &scene_node : nodes) {
			reference_nodes.push_back(scene_node.reference);
		}
		const Array list = make_node_list(nodes);
		Array shuffled = list.duplicate();
		shuffle(shuffled, rng);

		RayStats stats;
		for (unsigned int ray_index = 0; ray_index < 100; ++ray_index) {
			const Vector3 origin = rand_vector3(rng, (ray_index % 4) == 0 ? 10.0 : 60.0);
			const Vector3 target = rand_vector3(rng, 25.0);
			const Vector3 direction = (target - origin).normalized();
			const float max_distance = origin.distance_to(target) * rand_double(rng, 0.5, 2.0);
			const uint32_t mask = (ray_index % 3) == 0 ? MASK_SOLID : MASK_ALL;
			const ReferenceHit expected = raycast_reference(
					to_span_const(reference_nodes), to_span_const(models), origin, direction, max_distance, mask
			);
			Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(origin, direction, list, max_distance, mask);
			const char *difference = find_difference(expected, hit, stats);
			if (difference == nullptr && expected.hit && !expected.unclear) {
				if (hit->node.get() != nodes[expected.node_index].node) {
					difference = "node";
				}
				if (expected.node_index < round % 3) {
					++terrain_hits;
				} else {
					++volume_hits;
				}
			}
			Ref<VoxelRaycastResult> shuffled_hit =
					VoxelRaycaster::cast_ray(origin, direction, shuffled, max_distance, mask);
			if (difference == nullptr && !is_same_hit(hit, shuffled_hit)) {
				difference = "result in another order";
			}
			if (difference != nullptr) {
				ZN_PRINT_ERROR(
						format("Wrong {} in round {} with ray {}: {}. In another order {}. Expected {}",
							   difference,
							   round,
							   ray_index,
							   to_text(hit),
							   to_text(shuffled_hit),
							   to_text(expected))
				);
				ZN_TEST_ASSERT(false);
			}
		}
		ZN_TEST_ASSERT(stats.unclear < 20);
		free_scene(nodes);
	}
	ZN_TEST_ASSERT(terrain_hits > 300 && volume_hits > 300);
}

// The result with many nodes is the nearest of the results with each one of them, also with collision boxes that stick
// out of their voxel, which the reference doesn't know
void test_raycast_nodes_one_by_one() {
	StdVector<TestModel> models = make_models();
	models.resize(4);
	models[1].boxes[0] = AABB(Vector3(0, 0, 0), Vector3(1, 1.5, 1));
	models[2].boxes[0] = AABB(Vector3(-0.5, 0.25, -0.5), Vector3(2, 0.5, 2));
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));

	RandomPCG rng;
	rng.seed(777);
	unsigned int hit_count = 0;

	for (unsigned int round = 0; round < 60; ++round) {
		StdVector<SceneNode> nodes = make_scene(rng, mesher, models.size(), round % 4);
		const Array list = make_node_list(nodes);
		for (unsigned int ray_index = 0; ray_index < 200; ++ray_index) {
			const Vector3 origin = rand_vector3(rng, 40.0);
			const Vector3 direction = (rand_vector3(rng, 20.0) - origin).normalized();
			const float max_distance = 60.f;

			Ref<VoxelRaycastResult> nearest;
			for (const SceneNode &scene_node : nodes) {
				Array single;
				single.push_back(scene_node.node);
				Ref<VoxelRaycastResult> hit =
						VoxelRaycaster::cast_ray(origin, direction, single, max_distance, MASK_ALL);
				if (hit.is_valid() && (nearest.is_null() || hit->distance_along_ray < nearest->distance_along_ray)) {
					nearest = hit;
				}
			}
			hit_count += nearest.is_valid() ? 1 : 0;
			Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(origin, direction, list, max_distance, MASK_ALL);
			if (!is_same_hit(nearest, hit)) {
				ZN_PRINT_ERROR(
						format("Different in round {} with ray {}: {}. One by one: {}",
							   round,
							   ray_index,
							   to_text(hit),
							   to_text(nearest))
				);
				ZN_TEST_ASSERT(false);
			}
		}
		free_scene(nodes);
	}
	ZN_TEST_ASSERT(hit_count > 3000);
}

// If hits are equally far, the first node of the list wins, also between a terrain and volumes
void test_raycast_nodes_ties() {
	StdVector<TestModel> models = make_models();
	models.resize(2);
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));

	RandomPCG rng;
	rng.seed(99);
	unsigned int hit_count = 0;

	for (unsigned int round = 0; round < 50; ++round) {
		const Transform3D to_world = rand_transform(rng, round % TRANSFORM_KIND_COUNT);
		// The same voxels. One of the volumes has more behind and beside them, so it is entered earlier.
		StdVector<SceneNode> nodes;
		for (unsigned int i = 0; i < 4; ++i) {
			nodes.push_back(make_node(rng, i == 1, mesher, 2, 0, 16, to_world));
			make_tool(*nodes.back().node)->do_box(Vector3i(-3, -3, -3), Vector3i(3, 3, 3));
		}
		make_tool(*nodes[3].node)->set_voxel(Vector3i(-12, -12, -12), 1);
		make_tool(*nodes[3].node)->set_voxel(Vector3i(12, 12, 12), 1);

		Array list = make_node_list(nodes);
		for (unsigned int ray_index = 0; ray_index < 40; ++ray_index) {
			shuffle(list, rng);
			const Vector3 origin = to_world.xform(rand_direction(rng) * 11.0);
			const Vector3 direction = (to_world.xform(rand_vector3(rng, 3.0)) - origin).normalized();
			Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(origin, direction, list, 1000.f, MASK_ALL);
			ZN_TEST_ASSERT(hit.is_valid());
			if (Math::abs(hit->position.x) > 3) {
				// One of the two other voxels
				continue;
			}
			++hit_count;
			TEST_HIT(hit->node.get() == Object::cast_to<VoxelNode>(list[0].get_validated_object()), hit);
		}
		free_scene(nodes);
	}
	ZN_TEST_ASSERT(hit_count > 1500);
}

// Terrains, also where nothing is loaded, and volumes give the same results as the raycast of terrains, also if the ray
// starts in a voxel
void test_raycast_nodes_same_as_terrain() {
	StdVector<TestModel> models = make_models();
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));

	RandomPCG rng;
	rng.seed(2027);
	unsigned int hit_count = 0;
	unsigned int start_count = 0;

	for (unsigned int round = 0; round < 30; ++round) {
		// Not far away, where the raycast of terrains is less precise
		const Transform3D to_world = rand_transform(rng, round % (TRANSFORM_KIND_COUNT - 1));
		const uint64_t voxels_seed = rng.rand();
		StdVector<SceneNode> nodes;
		for (unsigned int i = 0; i < 2; ++i) {
			RandomPCG voxels_rng;
			voxels_rng.seed(voxels_seed);
			nodes.push_back(make_node(voxels_rng, i == 0, mesher, models.size(), 1200, 8, to_world));
		}
		VoxelData &data = nodes[0].node->get_storage();
		Ref<VoxelTool> volume_tool = make_tool(*nodes[1].node);

		for (unsigned int ray_index = 0; ray_index < 200; ++ray_index) {
			// Half of them start where voxels are
			const Vector3 origin_local = rand_vector3(rng, (ray_index % 2) == 0 ? 8.0 : 60.0);
			const Vector3 origin = to_world.xform(origin_local);
			const Vector3 direction = (to_world.xform(rand_vector3(rng, 8.0)) - origin).normalized();
			const float max_distance = 300.f;
			const ReferenceHit expected = raycast_reference(
					Span<const TestNode>(&nodes[0].reference, 1),
					to_span_const(models),
					origin,
					direction,
					max_distance,
					MASK_ALL
			);
			if (expected.unclear) {
				continue;
			}
			Ref<VoxelRaycastResult> old_hit =
					raycast_generic_world(data, mesher, to_world, origin, direction, max_distance, MASK_ALL, 0, true);
			hit_count += old_hit.is_valid() ? 1 : 0;
			start_count += volume_tool->get_voxel(math::floor_to_int(origin_local)) != 0 ? 1 : 0;

			for (unsigned int i = 0; i < 3; ++i) {
				Ref<VoxelRaycastResult> hit;
				if (i == 2) {
					hit = volume_tool->raycast(origin, direction, max_distance, MASK_ALL);
				} else {
					Array list;
					list.push_back(nodes[i].node);
					hit = VoxelRaycaster::cast_ray(origin, direction, list, max_distance, MASK_ALL);
				}
				if (hit.is_valid() != old_hit.is_valid() ||
					(hit.is_valid() &&
					 (hit->position != old_hit->position || hit->previous_position != old_hit->previous_position ||
					  !(Math::abs(hit->distance_along_ray - old_hit->distance_along_ray) < 0.001f) ||
					  !(hit->normal.distance_to(old_hit->normal) < 0.001f)))) {
					ZN_PRINT_ERROR(
							format("Different in round {} with ray {}, way {}: {}. Raycast of terrains: {}",
								   round,
								   ray_index,
								   i,
								   to_text(hit),
								   to_text(old_hit))
					);
					ZN_TEST_ASSERT(false);
				}
			}
		}
		free_scene(nodes);
	}
	ZN_TEST_ASSERT(hit_count > 1500 && start_count > 250);
}

// Rays beside, over and through a gap of a volume, and the voxels before those that are hit
void test_raycast_volume_gaps() {
	StdVector<TestModel> models = make_models();
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));
	RandomPCG rng;
	rng.seed(5);

	for (unsigned int round = 0; round < 5 * TRANSFORM_KIND_COUNT; ++round) {
		const Transform3D to_world = rand_transform(rng, round % TRANSFORM_KIND_COUNT);
		VoxelVolume *volume = memnew(VoxelVolume);
		volume->set_mesher(mesher);
		volume->set_transform(to_world);
		Ref<VoxelTool> tool = make_tool(*volume);
		// A wall with a hole, and a slab on top of it
		tool->do_box(Vector3i(-4, 0, 0), Vector3i(4, 7, 0));
		tool->set_voxel(Vector3i(1, 3, 0), 0);
		tool->set_voxel(Vector3i(2, 8, 0), 2);
		Array list;
		list.push_back(volume);

		const auto cast = [&](const Vector3 from_local, const Vector3 to_local) {
			const Vector3 from = to_world.xform(from_local);
			const Vector3 motion = to_world.xform(to_local) - from;
			Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(from, motion, list, 1.f, MASK_ALL);
			// Both functions have the same rules
			Ref<VoxelRaycastResult> tool_hit = tool->raycast(from, motion, 1.f, MASK_ALL);
			ZN_TEST_ASSERT(hit.is_valid() == tool_hit.is_valid());
			if (hit.is_valid()) {
				TEST_HIT(hit->position == tool_hit->position, tool_hit);
				TEST_HIT(hit->distance_along_ray == tool_hit->distance_along_ray, tool_hit);
				ZN_TEST_ASSERT(hit->node.get() == volume && tool_hit->node.get() == nullptr);
			}
			return hit;
		};

		// Through the hole, also at an angle
		ZN_TEST_ASSERT(cast(Vector3(1.5, 3.5, -9), Vector3(1.5, 3.5, 9)).is_null());
		ZN_TEST_ASSERT(cast(Vector3(-0.5, 3.5, -2), Vector3(3.5, 3.5, 3)).is_null());
		// Beside, over, and over the lower half of the slab inside of the used box
		ZN_TEST_ASSERT(cast(Vector3(5.1, 3.5, -9), Vector3(5.1, 3.5, 9)).is_null());
		ZN_TEST_ASSERT(cast(Vector3(-4.1, 3.5, -9), Vector3(-4.1, 3.5, 9)).is_null());
		ZN_TEST_ASSERT(cast(Vector3(2.5, 9.1, -9), Vector3(2.5, 9.1, 9)).is_null());
		ZN_TEST_ASSERT(cast(Vector3(2.5, 8.6, -9), Vector3(2.5, 8.6, 9)).is_null());
		ZN_TEST_ASSERT(cast(Vector3(0.5, 8.1, -9), Vector3(0.5, 8.1, 9)).is_null());
		// Away from it, and not far enough
		ZN_TEST_ASSERT(cast(Vector3(0.5, 3.5, -1), Vector3(0.5, 3.5, -9)).is_null());
		ZN_TEST_ASSERT(cast(Vector3(0.5, 3.5, -5), Vector3(0.5, 3.5, -0.1)).is_null());

		// The voxel before it is outside of the used box
		FixedArray<Vector3i, 5> sides;
		sides[0] = Vector3i(0, 0, -1);
		sides[1] = Vector3i(0, 0, 1);
		sides[2] = Vector3i(0, -1, 0);
		sides[3] = Vector3i(-1, 0, 0);
		sides[4] = Vector3i(1, 0, 0);
		FixedArray<Vector3i, 5> targets;
		targets[0] = Vector3i(-2, 4, 0);
		targets[1] = Vector3i(-2, 4, 0);
		targets[2] = Vector3i(-2, 0, 0);
		targets[3] = Vector3i(-4, 2, 0);
		targets[4] = Vector3i(4, 2, 0);
		for (unsigned int i = 0; i < sides.size(); ++i) {
			const Vector3 center = Vector3(targets[i]) + Vector3(0.5, 0.5, 0.5);
			Ref<VoxelRaycastResult> hit = cast(center + Vector3(sides[i]) * 6.0, center);
			ZN_TEST_ASSERT(hit.is_valid());
			TEST_HIT(hit->position == targets[i], hit);
			TEST_HIT(hit->previous_position == targets[i] + sides[i], hit);
			ZN_TEST_ASSERT(!volume->get_used_box().contains(hit->previous_position));
		}
		// In the hole, before its side
		Ref<VoxelRaycastResult> hit = cast(Vector3(1.5, 3.5, 0.5), Vector3(3.5, 3.5, 0.5));
		ZN_TEST_ASSERT(hit.is_valid());
		TEST_HIT(hit->position == Vector3i(2, 3, 0) && hit->previous_position == Vector3i(1, 3, 0), hit);
		// Starting in a voxel: that one is not hit, but the next one
		hit = cast(Vector3(-1.5, 3.5, 0.5), Vector3(-3.5, 3.5, 0.5));
		ZN_TEST_ASSERT(hit.is_valid());
		TEST_HIT(hit->position == Vector3i(-3, 3, 0) && hit->previous_position == Vector3i(-2, 3, 0), hit);
		memdelete(volume);
	}
}

// Collision boxes that stick out of their voxel, and voxels at the bounds of a terrain
void test_raycast_nodes_borders() {
	StdVector<TestModel> models = make_models();
	models.resize(4);
	models[2].boxes[0] = AABB(Vector3(0, 0, 0), Vector3(1, 1.5, 1));
	// Above its voxel
	models[3].boxes.clear();
	models[3].boxes.push_back(AABB(Vector3(0, 1.5, 0), Vector3(1, 0.5, 1)));
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));
	RandomPCG rng;
	const Vector3 down(0, -1, 0);

	for (unsigned int terrain_count = 0; terrain_count < 3; ++terrain_count) {
		StdVector<SceneNode> nodes;
		nodes.push_back(make_node(rng, terrain_count > 0, mesher, 4, 0, 16, Transform3D()));
		nodes.push_back(make_node(rng, terrain_count > 1, mesher, 4, 0, 16, Transform3D(Basis(), Vector3(0, 0.25, 0))));

		// The ray is in the voxel of the other node first, but hits the box that sticks out before
		make_tool(*nodes[0].node)->set_voxel(Vector3i(0, 0, 0), 2);
		make_tool(*nodes[1].node)->set_voxel(Vector3i(0, 0, 0), 1);
		for (const bool reversed : { false, true }) {
			Array list = make_node_list(nodes);
			if (reversed) {
				list.reverse();
			}
			Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(Vector3(0.5, 10, 0.5), down, list, 20.f, MASK_ALL);
			TEST_HIT(hit.is_valid() && hit->node.get() == nodes[0].node, hit);
			TEST_HIT(hit->position == Vector3i() && hit->distance_along_ray == 8.5f, hit);
		}

		for (const SceneNode &scene_node : nodes) {
			VoxelNode &node = *scene_node.node;
			node.set_transform(Transform3D());
			Array list;
			list.push_back(&node);

			// The box is behind the origin when the ray gets to its voxel
			make_tool(node)->set_voxel(Vector3i(0, 0, 0), 3);
			Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(Vector3(0.5, 3, 0.5), down, list, 20.f, MASK_ALL);
			TEST_HIT(hit.is_valid() && hit->position == Vector3i() && hit->distance_along_ray == 1.f, hit);
			hit = VoxelRaycaster::cast_ray(Vector3(0.5, 1.25, 0.5), down, list, 20.f, MASK_ALL);
			TEST_HIT(hit.is_null(), hit);

			// At the sides of the bounds of a terrain, and of the used box of a volume
			node.get_storage().set_bounds(Box3i(Vector3i(-16, -16, -16), Vector3i(32, 32, 32)));
			make_tool(node)->set_voxel(Vector3i(3, 15, 3), 1);
			make_tool(node)->set_voxel(Vector3i(3, -16, 3), 1);
			hit = VoxelRaycaster::cast_ray(Vector3(3.5, 30, 3.5), down, list, 20.f, MASK_ALL);
			TEST_HIT(hit.is_valid() && hit->position == Vector3i(3, 15, 3), hit);
			TEST_HIT(hit->previous_position == Vector3i(3, 16, 3) && hit->distance_along_ray == 14.f, hit);
			hit = VoxelRaycaster::cast_ray(Vector3(3.5, -30, 3.5), -down, list, 20.f, MASK_ALL);
			TEST_HIT(hit.is_valid() && hit->position == Vector3i(3, -16, 3), hit);
			TEST_HIT(hit->previous_position == Vector3i(3, -17, 3) && hit->distance_along_ray == 14.f, hit);
		}
		free_scene(nodes);
	}
}

// Nodes without a thickness, tiny and huge ones, and rays that are very long or have no length
void test_raycast_nodes_extremes() {
	StdVector<TestModel> models = make_models();
	Ref<VoxelMesherBlocky> mesher = make_blocky_mesher(to_span_const(models));
	RandomPCG rng;
	rng.seed(31);

	StdVector<SceneNode> nodes;
	nodes.push_back(make_node(rng, false, mesher, 2, 0, 16, Transform3D()));
	nodes.push_back(make_node(rng, true, mesher, 2, 0, 16, Transform3D()));
	const float infinity = std::numeric_limits<float>::infinity();

	for (SceneNode &scene_node : nodes) {
		VoxelNode &node = *scene_node.node;
		make_tool(node)->do_box(Vector3i(-3, -3, -3), Vector3i(3, 3, 3));
		Array list;
		list.push_back(&node);

		for (unsigned int i = 0; i < 300; ++i) {
			// At least one axis is zero, on a node that is turned under none to two parents
			Vector3 scale(1, 1, 1);
			const unsigned int axes = 1 + rng.rand(7);
			for (unsigned int axis = 0; axis < 3; ++axis) {
				if ((axes & (1 << axis)) != 0) {
					scale[axis] = 0;
				}
			}
			Basis basis = Basis::from_scale(scale);
			if ((i % 3) > 0) {
				basis = basis * rand_rotation(rng);
			}
			if ((i % 3) > 1) {
				basis = rand_rotation(rng) * basis;
			}
			node.set_transform(Transform3D(basis, Vector3(1, 2, 3)));
			const Vector3 origin = rand_vector3(rng, 10.0);
			const Vector3 direction = (Vector3(1, 2, 3) - origin).normalized();
			ZN_TEST_ASSERT(VoxelRaycaster::cast_ray(origin, direction, list, infinity, MASK_ALL).is_null());
		}

		for (const double scale : { 1e-6, 1e-3, 1.0, 1e3, 1e6 }) {
			// Tiny ones are near the world origin, where steps of coordinates are much smaller than their voxels
			const Transform3D to_world(
					rand_rotation(rng) * Basis::from_scale(Vector3(scale, scale, scale)),
					Vector3(1, 2, 3) * math::min(scale, 1.0)
			);
			node.set_transform(to_world);
			const Vector3 origin = to_world.xform(Vector3(0.5, 10, 0.5));
			const Vector3 motion = to_world.xform(Vector3(0.5, 0.5, 0.5)) - origin;
			for (const float max_distance : { 1.f, 1e10f, infinity }) {
				Ref<VoxelRaycastResult> hit = VoxelRaycaster::cast_ray(origin, motion, list, max_distance, MASK_ALL);
				ZN_TEST_ASSERT(hit.is_valid());
				TEST_HIT(hit->position == Vector3i(0, 3, 0) && hit->previous_position == Vector3i(0, 4, 0), hit);
				TEST_HIT(Math::abs(hit->distance_along_ray / scale - 6.0) < 0.001, hit);
				// Backwards
				hit = VoxelRaycaster::cast_ray(origin, -motion, list, -max_distance, MASK_ALL);
				TEST_HIT(hit.is_valid() && hit->position == Vector3i(0, 3, 0), hit);
				ZN_TEST_ASSERT(VoxelRaycaster::cast_ray(origin, -motion, list, max_distance, MASK_ALL).is_null());
			}
			ZN_TEST_ASSERT(VoxelRaycaster::cast_ray(origin, motion, list, 0.f, MASK_ALL).is_null());
			ZN_TEST_ASSERT(VoxelRaycaster::cast_ray(origin, Vector3(), list, infinity, MASK_ALL).is_null());
		}
	}
	free_scene(nodes);
}

} // namespace zylann::voxel::tests
