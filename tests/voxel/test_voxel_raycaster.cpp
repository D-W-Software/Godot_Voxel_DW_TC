#include "test_voxel_raycaster.h"
#include "../../edition/voxel_raycast_result.h"
#include "../../edition/voxel_tool.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../terrain/volume/voxel_volume.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/math/funcs.h"
#include "../../util/math/vector3d.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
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
	return Basis(rand_direction(rng), rand_double(rng, 0.0, math::TAU<double>));
}

constexpr unsigned int TRANSFORM_KIND_COUNT = 7;

Transform3D rand_transform(RandomPCG &rng, const unsigned int kind) {
	const Vector3 origin = rand_vector3(rng, 50.0);
	const Vector3 scale(rand_scale(rng), rand_scale(rng), rand_scale(rng));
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
			const char *difference =
					find_difference(expected, tool->raycast(origin, direction, max_distance, mask), stats);
			if (difference != nullptr) {
				ZN_PRINT_ERROR(format("Wrong {} in round {} with ray {}", difference, round, ray_index));
				ZN_TEST_ASSERT(false);
			}
		}
		memdelete(volume);
		// Checks the test itself
		ZN_TEST_ASSERT(stats.hits > 40 && stats.misses > 20 && stats.unclear < 40);
	}
}

} // namespace zylann::voxel::tests
