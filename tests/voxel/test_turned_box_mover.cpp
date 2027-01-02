#include "test_turned_box_mover.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/fixed_lod/voxel_box_mover.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/print_string.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/math/vector3d.h"
#include "../../util/memory/memory.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <initializer_list>
#include <limits>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 16;
constexpr double MARGIN = 0.001;
// Motions are rounded to 32 bits, and so are positions when they are added. Transforms of nodes are not exact either.
constexpr double ROUNDING = 0.00004;

enum ModelID { //
	MODEL_AIR = 0,
	MODEL_CUBE,
	MODEL_BOTTOM_HALF,
	MODEL_TOP_HALF,
	MODEL_STAIRS,
	MODEL_PILLAR,
	MODEL_COUNT
};

double get_random(RandomPCG &rng, const double min_value, const double max_value) {
	return min_value + (max_value - min_value) * rng.randd();
}

Vector3 get_random_vector(RandomPCG &rng, const double max_value) {
	const double x = get_random(rng, -max_value, max_value);
	const double y = get_random(rng, -max_value, max_value);
	const double z = get_random(rng, -max_value, max_value);
	return Vector3(x, y, z);
}

StdVector<AABB> get_model_boxes(const uint32_t model) {
	StdVector<AABB> boxes;
	switch (model) {
		case MODEL_CUBE:
			boxes.push_back(AABB(Vector3(0, 0, 0), Vector3(1, 1, 1)));
			break;
		case MODEL_BOTTOM_HALF:
			boxes.push_back(AABB(Vector3(0, 0, 0), Vector3(1, 0.5, 1)));
			break;
		case MODEL_TOP_HALF:
			boxes.push_back(AABB(Vector3(0, 0.5, 0), Vector3(1, 0.5, 1)));
			break;
		case MODEL_STAIRS:
			boxes.push_back(AABB(Vector3(0, 0, 0), Vector3(1, 0.5, 1)));
			boxes.push_back(AABB(Vector3(0.5, 0.5, 0), Vector3(0.5, 0.5, 1)));
			break;
		case MODEL_PILLAR:
			boxes.push_back(AABB(Vector3(0.375, 0, 0.375), Vector3(0.25, 1, 0.25)));
			break;
		default:
			break;
	}
	return boxes;
}

Ref<VoxelMesherBlocky> make_mesher() {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	for (uint32_t i = 0; i < MODEL_COUNT; ++i) {
		const StdVector<AABB> boxes = get_model_boxes(i);
		Ref<VoxelBlockyModelEmpty> model;
		model.instantiate();
		model->set_collision_aabbs(to_span(boxes));
		library->add_model(model);
	}
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

// Terrains and volumes are the same for the C++ part of the box mover
struct TestNode {
	std::shared_ptr<VoxelData> data;
	Transform3D to_world;
	Box3i box;

	BoxMoverNode get_mover_node(const VoxelMesher &mesher) const {
		BoxMoverNode node;
		node.voxels = data.get();
		node.mesher = &mesher;
		node.to_world = to_world;
		node.used_box = box;
		node.has_used_box = true;
		return node;
	}
};

template <typename F>
TestNode make_node(const Box3i box, const Transform3D to_world, F get_value) {
	TestNode node;
	node.data = make_shared_instance<VoxelData>();
	node.to_world = to_world;
	node.box = box;
	node.data->set_bounds(
			Box3i::from_min_max(
					math::floordiv(box.position, BLOCK_SIZE) * BLOCK_SIZE,
					math::ceildiv(box.position + box.size, BLOCK_SIZE) * BLOCK_SIZE
			)
	);
	box.downscaled(BLOCK_SIZE).for_each_cell([&](const Vector3i bpos) {
		std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels->create(Vector3iUtil::create(BLOCK_SIZE));
		const Box3i block_box(bpos * BLOCK_SIZE, Vector3iUtil::create(BLOCK_SIZE));
		block_box.clipped(box).for_each_cell([&](const Vector3i pos) {
			voxels->set_voxel(get_value(pos), pos - block_box.position, VoxelBuffer::CHANNEL_TYPE);
		});
		ZN_TEST_ASSERT(node.data->try_set_block(bpos, VoxelDataBlock(voxels, 0)));
	});
	return node;
}

// The slow and simple test the results are compared with. It knows nothing about the code of the box mover: boxes are
// eight corners, and for each possible axis all corners are projected on it.
struct SlowBox {
	Vector3d corners[8];
	Vector3d edges[3];
	// Sphere around it
	Vector3d middle;
	double radius;
};

struct SlowSeparation {
	double distance;
	// From `b` to `a`
	Vector3d normal;
};

Vector3d to_double(const Vector3 v) {
	return Vector3d(v.x, v.y, v.z);
}

SlowBox make_slow_box(const Vector3d begin, const Vector3d x, const Vector3d y, const Vector3d z) {
	SlowBox box;
	for (unsigned int i = 0; i < 8; ++i) {
		box.corners[i] = begin + x * double(i & 1) + y * double((i >> 1) & 1) + z * double((i >> 2) & 1);
	}
	box.edges[0] = x / math::length(x);
	box.edges[1] = y / math::length(y);
	box.edges[2] = z / math::length(z);
	box.middle = (box.corners[0] + box.corners[7]) * 0.5;
	box.radius = math::length(box.corners[7] - box.middle);
	return box;
}

SlowBox make_slow_box(const Vector3d pos, const AABB aabb) {
	return make_slow_box(
			pos + to_double(aabb.position),
			Vector3d(aabb.size.x, 0, 0),
			Vector3d(0, aabb.size.y, 0),
			Vector3d(0, 0, aabb.size.z)
	);
}

SlowBox make_slow_box(const Vector3 pos, const AABB aabb) {
	return make_slow_box(to_double(pos), aabb);
}

SlowSeparation get_slow_separation(const SlowBox &a, const SlowBox &b) {
	Vector3d axes[15];
	unsigned int count = 0;
	for (unsigned int i = 0; i < 3; ++i) {
		axes[count++] = a.edges[i];
		axes[count++] = b.edges[i];
		for (unsigned int j = 0; j < 3; ++j) {
			const Vector3d axis = math::cross(a.edges[i], b.edges[j]);
			const double length = math::length(axis);
			if (length > 0.00001) {
				axes[count++] = axis / length;
			}
		}
	}
	SlowSeparation result = { -std::numeric_limits<double>::max(), Vector3d() };
	for (unsigned int i = 0; i < count; ++i) {
		double min_a = std::numeric_limits<double>::max();
		double max_a = -min_a;
		double min_b = min_a;
		double max_b = -min_a;
		for (unsigned int c = 0; c < 8; ++c) {
			const double pa = math::dot(axes[i], a.corners[c]);
			const double pb = math::dot(axes[i], b.corners[c]);
			min_a = math::min(min_a, pa);
			max_a = math::max(max_a, pa);
			min_b = math::min(min_b, pb);
			max_b = math::max(max_b, pb);
		}
		if (min_a - max_b > result.distance) {
			result = { min_a - max_b, axes[i] };
		}
		if (min_b - max_a > result.distance) {
			result = { min_b - max_a, -axes[i] };
		}
	}
	return result;
}

// Tells if the spheres around two boxes don't touch, which is faster than getting the distance
bool is_far(const SlowBox &a, const SlowBox &b) {
	const double min_distance = a.radius + b.radius + 0.1;
	return math::length_squared(a.middle - b.middle) > min_distance * min_distance;
}

struct SlowWorld {
	StdVector<SlowBox> boxes;

	void add(const TestNode &node) {
		const Basis &basis = node.to_world.basis;
		node.box.for_each_cell([&](const Vector3i pos) {
			for (const AABB &box : get_model_boxes(node.data->get_voxel(pos, VoxelBuffer::CHANNEL_TYPE, {}).i)) {
				const Vector3d p = to_double(pos) + to_double(box.position);
				boxes.push_back(make_slow_box(
						to_double(node.to_world.origin) + to_double(basis.get_column(0)) * p.x +
								to_double(basis.get_column(1)) * p.y + to_double(basis.get_column(2)) * p.z,
						to_double(basis.get_column(0)) * box.size.x,
						to_double(basis.get_column(1)) * box.size.y,
						to_double(basis.get_column(2)) * box.size.z
				));
			}
		});
	}

	// Negative if the box is in something. Large if nothing is near.
	double get_distance(const Vector3 pos, const AABB aabb) const {
		return get_distance(to_double(pos), aabb);
	}

	double get_distance(const Vector3d pos, const AABB aabb) const {
		const SlowBox a = make_slow_box(pos, aabb);
		double distance = std::numeric_limits<double>::max();
		for (const SlowBox &b : boxes) {
			if (!is_far(a, b)) {
				distance = math::min(distance, get_slow_separation(a, b).distance);
			}
		}
		return distance;
	}

	// Gets what is not farther from a position than a distance, to search less
	SlowWorld get_near(const Vector3 pos, const double max_distance) const {
		SlowWorld near_world;
		for (const SlowBox &b : boxes) {
			if (math::length(b.middle - to_double(pos)) < max_distance + b.radius) {
				near_world.boxes.push_back(b);
			}
		}
		return near_world;
	}

	// How deep the box is in something
	double get_depth(const Vector3d pos, const AABB aabb) const {
		return math::max(-get_distance(pos, aabb), 0.0);
	}

	// Tells if something stops the box within a distance
	bool is_blocked(const Vector3 pos, const AABB aabb, const Vector3 direction, const double max_distance) const {
		const SlowBox a = make_slow_box(pos, aabb);
		for (const SlowBox &b : boxes) {
			const SlowSeparation s = get_slow_separation(a, b);
			if (s.distance <= max_distance && math::dot(s.normal, to_double(direction)) < 0) {
				return true;
			}
		}
		return false;
	}
};

AABB make_centered_aabb(const Vector3 size) {
	return AABB(-size * 0.5, size);
}

AABB make_random_aabb(RandomPCG &rng) {
	const double x = get_random(rng, 0.2, 1.2);
	const double y = get_random(rng, 0.3, 2.0);
	const double z = get_random(rng, 0.2, 1.2);
	return make_centered_aabb(Vector3(x, y, z));
}

// Prints the result if it is not as expected, because the condition alone does not tell much
bool check(const bool condition, const BoxMoveInfo &info) {
	if (!condition) {
		print_line(format(
				"Unexpected result: motion {} ground {} (node {}, voxel {}, normal {}) sides {} climbed {} stuck {} "
				"loaded {}",
				info.motion,
				info.on_ground,
				info.ground_node_index,
				info.ground_voxel,
				info.ground_normal,
				int(info.blocked_sides),
				info.climbed_height,
				info.stuck,
				info.area_loaded
		));
	}
	return condition;
}

Basis make_random_basis(RandomPCG &rng, const unsigned int kind) {
	const real_t yaw = get_random(rng, -4, 4);
	const Basis turned(Vector3(0, 1, 0), yaw);
	switch (kind) {
		case 0:
			return Basis();
		case 1:
			return turned;
		case 2:
			// Like a ship
			return Basis(Vector3(1, 0, 0), get_random(rng, -0.3, 0.3)) * turned;
		default:
			return Basis(get_random_vector(rng, 1).normalized(), yaw) * turned;
	}
}

} // namespace

void test_turned_box_mover_random_volumes() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	RandomPCG rng;
	rng.seed(131183);

	unsigned int blocked_count = 0;
	unsigned int climb_count = 0;
	unsigned int ground_count = 0;
	unsigned int narrow_count = 0;
	unsigned int move_count = 0;

	for (unsigned int world_index = 0; world_index < 400; ++world_index) {
		StdVector<TestNode> test_nodes;
		SlowWorld slow_world;
		StdVector<BoxMoverNode> nodes;
		const unsigned int node_count = 1 + rng.rand(3);
		double margin = MARGIN;
		const Vector3 world_center = get_random_vector(rng, world_index % 2 == 0 ? 10 : 500);

		for (unsigned int i = 0; i < node_count; ++i) {
			Basis basis = make_random_basis(rng, rng.rand(4));
			if (rng.rand(3) == 0) {
				const double scale = get_random(rng, 0.5, 2);
				basis = basis * Basis::from_scale(Vector3(1, 1, 1) * scale);
				// With only one node that is not turned, the margin is that of `move_box`, which is in voxels
				margin = math::max(margin, scale * MARGIN);
			}
			const Box3i box(
					-Vector3i(1 + rng.rand(3), 1 + rng.rand(3), 1 + rng.rand(3)),
					Vector3i(3 + rng.rand(4), 3 + rng.rand(4), 3 + rng.rand(4))
			);
			const Transform3D to_world(basis, world_center + get_random_vector(rng, 2));
			const int floor_y = box.position.y;
			const unsigned int density = 3 + rng.rand(6);
			test_nodes.push_back(make_node(box, to_world, [&](const Vector3i pos) {
				return pos.y == floor_y ? uint32_t(MODEL_CUBE) : (rng.rand(density) == 0 ? rng.rand(MODEL_COUNT) : 0);
			}));
			slow_world.add(test_nodes.back());
		}
		for (const TestNode &node : test_nodes) {
			nodes.push_back(node.get_mover_node(**mesher));
		}

		Ref<VoxelBoxMover> mover_ref;
		mover_ref.instantiate();
		VoxelBoxMover &mover = **mover_ref;
		mover.set_step_climbing_enabled(rng.rand(2) == 0);
		mover.set_falling_step_climbing_enabled(rng.rand(2) == 0);

		for (unsigned int start_index = 0; start_index < 6; ++start_index) {
			const AABB aabb = make_random_aabb(rng);
			Vector3 pos;
			bool found = false;
			for (unsigned int i = 0; i < 20 && !found; ++i) {
				pos = world_center + get_random_vector(rng, 2.5);
				found = slow_world.get_distance(pos, aabb) > 0;
			}
			if (!found) {
				continue;
			}
			Vector3 motion;
			for (unsigned int i = 0; i < 24; ++i) {
				if (i % 12 == 0) {
					motion = get_random_vector(rng, rng.rand(4) == 0 ? 2 : 0.3);
					if (rng.rand(3) == 0) {
						motion = Vector3(motion.x, 0, 0);
					} else if (rng.rand(3) == 0) {
						motion = Vector3(0, motion.y, 0);
					} else if (rng.rand(3) != 0) {
						// Walk, with gravity
						motion.y = -0.1;
					}
				}
				const BoxMoveInfo info = mover.move_box_against(pos, motion, aabb, to_span(nodes));
				const Vector3 end = pos + info.motion;
				const double distance = slow_world.get_distance(end, aabb);
				++move_count;

				const bool inside = distance < (slow_world.get_distance(pos, aabb) < ROUNDING ? -ROUNDING : 0.0);
				// Something that only moves along one axis and gets nowhere has to be at what stops it
				const bool single_axis = (motion.x != 0) + (motion.y != 0) + (motion.z != 0) == 1;
				const bool stopped = info.blocked_sides != 0 && !info.stepped_up && single_axis &&
						info.motion.length() < 0.5 * margin;
				const bool too_far = stopped && !slow_world.is_blocked(end, aabb, motion, margin + ROUNDING);
				if (inside || too_far || info.stuck || !info.area_loaded) {
					print_line(
							format("world {} start {} move {}: pos {} size {} motion {} result {} distance {} inside "
								   "{} far {} "
								   "stuck {} climbed {}",
								   world_index,
								   start_index,
								   i,
								   pos,
								   aabb.size,
								   motion,
								   info.motion,
								   distance,
								   inside,
								   too_far,
								   info.stuck,
								   info.stepped_up)
					);
				}
				ZN_TEST_ASSERT(!inside);
				ZN_TEST_ASSERT(!too_far);
				ZN_TEST_ASSERT(!info.stuck);
				ZN_TEST_ASSERT(info.area_loaded);
				blocked_count += stopped;
				climb_count += info.stepped_up;
				ground_count += info.on_ground;
				narrow_count += distance < MARGIN - ROUNDING;
				pos = end;
			}
		}
	}

	print_line(
			format("{} moves, {} stopped, {} climbed, {} on ground, {} closer than the margin",
				   move_count,
				   blocked_count,
				   climb_count,
				   ground_count,
				   narrow_count)
	);
	ZN_TEST_ASSERT(blocked_count > 500);
	ZN_TEST_ASSERT(climb_count > 60);
	ZN_TEST_ASSERT(ground_count > 1000);
	// Only where there is no room for it
	ZN_TEST_ASSERT(narrow_count < move_count / 50);
}

// A box that is in a closed room can't get out, no matter how fast it is
void test_turned_box_mover_closed_rooms() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	RandomPCG rng;
	rng.seed(1312);

	for (unsigned int room_index = 0; room_index < 100; ++room_index) {
		const Box3i inside(Vector3i(0, 0, 0), Vector3i(2 + rng.rand(3), 2 + rng.rand(3), 2 + rng.rand(3)));
		const Transform3D to_world(
				make_random_basis(rng, 1 + rng.rand(3)), get_random_vector(rng, room_index % 2 == 0 ? 10 : 300)
		);
		const TestNode room = make_node(inside.padded(1), to_world, [&](const Vector3i pos) {
			return inside.contains(pos) ? 0u : uint32_t(MODEL_CUBE);
		});
		const BoxMoverNode node = room.get_mover_node(**mesher);

		Ref<VoxelBoxMover> mover_ref;
		mover_ref.instantiate();
		VoxelBoxMover &mover = **mover_ref;
		mover.set_step_climbing_enabled(true);
		const AABB aabb = make_centered_aabb(Vector3(0.6, 0.9, 0.6));
		Vector3 pos = to_world.xform(Vector3(inside.size) * 0.5);

		for (unsigned int i = 0; i < 100; ++i) {
			const Vector3 motion = get_random_vector(rng, rng.rand(8) == 0 ? 6 : 1);
			const BoxMoveInfo info = mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(&node, 1));
			pos += info.motion;
			const Vector3 local_pos = to_world.affine_inverse().xform(pos);
			if (!AABB(Vector3(), inside.size).has_point(local_pos)) {
				print_line(format("room {} move {}: motion {} result {}", room_index, i, motion, info.motion));
				ZN_TEST_ASSERT(false);
			}
		}
	}
}

// What is in a terrain, or in a terrain and volumes that are not turned, gives the same results
void test_turned_box_mover_same_as_move_box() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	RandomPCG rng;
	rng.seed(9071);

	unsigned int climb_count = 0;
	unsigned int ground_count = 0;
	unsigned int move_count = 0;
	unsigned int different_count = 0;

	for (unsigned int world_index = 0; world_index < 200; ++world_index) {
		const Box3i box(Vector3i(-6, -4, -6), Vector3i(12, 8, 12));
		const TestNode whole = make_node(box, Transform3D(), [&](const Vector3i pos) {
			if (pos.y == 0 && rng.rand(3) == 0) {
				return uint32_t(MODEL_BOTTOM_HALF);
			}
			return pos.y < 0 ? uint32_t(MODEL_CUBE) : (rng.rand(6) == 0 ? rng.rand(MODEL_COUNT) : 0);
		});
		// The same voxels in two nodes, with different origins
		const Vector3i offset(rng.rand(20), rng.rand(20), rng.rand(20));
		const TestNode part_a = make_node(box, Transform3D(), [&](const Vector3i pos) {
			return pos.x < 0 ? whole.data->get_voxel(pos, VoxelBuffer::CHANNEL_TYPE, {}).i : 0;
		});
		const TestNode part_b = make_node(
				Box3i(box.position + offset, box.size),
				Transform3D(Basis(), -Vector3(offset)),
				[&](const Vector3i pos) {
					const Vector3i whole_pos = pos - offset;
					return whole_pos.x >= 0 ? whole.data->get_voxel(whole_pos, VoxelBuffer::CHANNEL_TYPE, {}).i : 0;
				}
		);
		const BoxMoverNode whole_node = whole.get_mover_node(**mesher);
		const BoxMoverNode part_nodes[] = { part_a.get_mover_node(**mesher), part_b.get_mover_node(**mesher) };

		Ref<VoxelBoxMover> mover_ref;
		mover_ref.instantiate();
		VoxelBoxMover &mover = **mover_ref;
		mover.set_step_climbing_enabled(rng.rand(3) != 0);
		mover.set_falling_step_climbing_enabled(rng.rand(2) == 0);

		SlowWorld slow_world;
		slow_world.add(whole);

		for (unsigned int start_index = 0; start_index < 6; ++start_index) {
			const AABB aabb = make_random_aabb(rng);
			Vector3 pos;
			bool found = false;
			for (unsigned int i = 0; i < 20 && !found; ++i) {
				pos = get_random_vector(rng, 4);
				pos.y = aabb.size.y * 0.5 + get_random(rng, 0, 1.5);
				found = slow_world.get_distance(pos, aabb) > MARGIN;
			}
			if (!found) {
				continue;
			}
			const Vector3 direction = get_random_vector(rng, 0.3);
			for (unsigned int i = 0; i < 12; ++i) {
				const Vector3 motion(direction.x, i < 6 ? -0.1 : direction.y, direction.z);
				const BoxMoveInfo expected = mover.move_box(pos, motion, aabb, *whole.data, whole.to_world, **mesher);

				mover.testing_set_always_exact(false);
				const BoxMoveInfo same =
						mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(&whole_node, 1));
				ZN_TEST_ASSERT(check(same.motion == expected.motion, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.on_ground == expected.on_ground, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.ground_voxel == expected.ground_voxel, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.ground_position == expected.ground_position, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.blocked_sides == expected.blocked_sides, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.stepped_up == expected.stepped_up, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.climbed_height == expected.climbed_height, same) || check(false, expected));
				ZN_TEST_ASSERT(check(same.area_loaded == expected.area_loaded, same) || check(false, expected));

				mover.testing_set_always_exact(true);
				for (unsigned int method = 0; method < 2; ++method) {
					const BoxMoveInfo info = method == 0
							? mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(&whole_node, 1))
							: mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(part_nodes, 2));
					const Vector3 difference = (info.motion - expected.motion).abs();
					const bool same_motion =
							math::max(difference.x, math::max(difference.y, difference.z)) <= MARGIN + ROUNDING;
					Vector3i ground_voxel = info.ground_voxel;
					if (info.ground_node_index == 1) {
						ground_voxel -= offset;
					}
					if (!same_motion || info.on_ground != expected.on_ground ||
						info.stepped_up != expected.stepped_up || ground_voxel != expected.ground_voxel ||
						info.blocked_sides != expected.blocked_sides) {
						++different_count;
						if (different_count < 12) {
							print_line(
									format("world {} start {} move {} method {}: pos {} size {} motion {} expected {} "
										   "({} {} {} "
										   "{}) result {} ({} {} {} {})",
										   world_index,
										   start_index,
										   i,
										   method,
										   pos,
										   aabb.size,
										   motion,
										   expected.motion,
										   expected.on_ground,
										   expected.stepped_up,
										   expected.ground_voxel,
										   int(expected.blocked_sides),
										   info.motion,
										   info.on_ground,
										   info.stepped_up,
										   ground_voxel,
										   int(info.blocked_sides))
							);
						}
					}
				}
				++move_count;
				climb_count += expected.stepped_up;
				ground_count += expected.on_ground;
				pos += expected.motion;
			}
		}
	}
	print_line(format(
			"{} moves, {} climbed, {} on ground, {} different", move_count, climb_count, ground_count, different_count
	));
	ZN_TEST_ASSERT(climb_count > 100);
	ZN_TEST_ASSERT(ground_count > 2500);
	ZN_TEST_ASSERT(different_count == 0);
}

namespace {

TestNode make_platform(const Basis basis, const Vector3 position) {
	return make_node(Box3i(Vector3i(-12, -1, -12), Vector3i(24, 1, 24)), Transform3D(basis, position), [](Vector3i) {
		return uint32_t(MODEL_CUBE);
	});
}

} // namespace

void test_turned_box_mover_rests_on_slopes() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));

	for (const double distance : { 0.0, 100.0, 3000.0, 30000.0 }) {
		for (const double angle : { 0.0, 1.0, 8.0, 20.0, 44.0, 45.0 }) {
			for (const double yaw : { 0.0, 30.0, 77.0 }) {
				const Basis basis = Basis(Vector3(0, 1, 0), math::deg_to_rad(yaw)) *
						Basis(Vector3(1, 0, 0), math::deg_to_rad(angle));
				const TestNode platform = make_platform(basis, Vector3(distance, distance * 0.5, -distance));
				const BoxMoverNode node = platform.get_mover_node(**mesher);
				Ref<VoxelBoxMover> mover_ref;
				mover_ref.instantiate();
				VoxelBoxMover &mover = **mover_ref;
				mover.set_step_climbing_enabled(true);

				Vector3 pos = platform.to_world.origin + Vector3(0.3, 2, 0.1);
				double velocity = 0;
				Vector3 rest_pos;
				// A move only depends on the position and the motion. So if both stay exactly the same, one second
				// tells as much as the 60 seconds after landing that are simulated once.
				const unsigned int frame_count = distance == 100.0 && angle == 20.0 && yaw == 30.0 ? 3720 : 180;
				for (unsigned int i = 0; i < frame_count; ++i) {
					velocity -= 20.0 / 60.0;
					const BoxMoveInfo info = mover.move_box_against(
							pos, Vector3(0, velocity / 60.0, 0), aabb, Span<const BoxMoverNode>(&node, 1)
					);
					pos += info.motion;
					if (info.on_ground) {
						velocity = 0;
					}
					if (i == 120) {
						rest_pos = pos;
					}
					// `move_box` is used where nothing is turned. It can give motions that are too small to change the
					// position.
					const bool is_moved = pos != rest_pos || (angle != 0 && info.motion != Vector3());
					if (i >= 120 && (!info.on_ground || is_moved)) {
						print_line(
								format("distance {} angle {} yaw {} frame {}: motion {} on ground {}",
									   distance,
									   angle,
									   yaw,
									   i,
									   info.motion,
									   info.on_ground)
						);
						ZN_TEST_ASSERT(false);
					}
				}
				ZN_TEST_ASSERT(Math::abs(pos.x - platform.to_world.origin.x - 0.3) < 0.01);
			}
		}
	}

	// Too steep
	const TestNode platform = make_platform(Basis(Vector3(1, 0, 0), math::deg_to_rad(50.0)), Vector3());
	const BoxMoverNode node = platform.get_mover_node(**mesher);
	Ref<VoxelBoxMover> mover_ref;
	mover_ref.instantiate();
	VoxelBoxMover &mover = **mover_ref;
	Vector3 pos(0, 2, 0);
	for (unsigned int i = 0; i < 60; ++i) {
		const BoxMoveInfo info =
				mover.move_box_against(pos, Vector3(0, -0.1, 0), aabb, Span<const BoxMoverNode>(&node, 1));
		pos += info.motion;
		ZN_TEST_ASSERT(!info.on_ground);
	}
	ZN_TEST_ASSERT(pos.z > 1);
}

// The sides of steps lean away from a box that walks down a slope, so it has to go farther than its motion to get on
// them
void test_turned_box_mover_climbs_leaning_steps() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	Ref<VoxelBoxMover> mover_ref;
	mover_ref.instantiate();
	VoxelBoxMover &mover = **mover_ref;
	mover.set_step_climbing_enabled(true);

	for (const double angle : { 8.0, 20.0, 35.0 }) {
		const Basis basis(Vector3(1, 0, 0), math::deg_to_rad(angle));
		const TestNode stairs = make_node(
				Box3i(Vector3i(-4, 0, -4), Vector3i(8, 2, 12)),
				Transform3D(basis, Vector3(10, 20, 30)),
				[](const Vector3i pos) {
					return uint32_t(pos.y == 0 ? MODEL_CUBE : (pos.z >= 2 ? MODEL_BOTTOM_HALF : MODEL_AIR));
				}
		);
		const BoxMoverNode node = stairs.get_mover_node(**mesher);
		for (const double speed : { 0.2, 0.02 }) {
			Vector3 pos = stairs.to_world.xform(Vector3(0, 1, 0)) + Vector3(0, 1.3, 0);
			BoxMoveInfo info;
			while (!info.on_ground) {
				info = mover.move_box_against(pos, Vector3(0, -0.5, 0), aabb, Span<const BoxMoverNode>(&node, 1));
				ZN_TEST_ASSERT(check(info.motion.y < 0, info));
				pos += info.motion;
			}
			unsigned int climb_count = 0;
			const unsigned int frame_count = 4.0 / speed;
			for (unsigned int i = 0; i < frame_count; ++i) {
				info = mover.move_box_against(pos, Vector3(0, -0.05, speed), aabb, Span<const BoxMoverNode>(&node, 1));
				pos += info.motion;
				climb_count += info.stepped_up;
			}
			const Vector3 local_pos = stairs.to_world.affine_inverse().xform(pos);
			if (climb_count != 1 || !info.on_ground || info.ground_voxel.y != 1 || local_pos.z < 2.5) {
				print_line(
						format("angle {} speed {}: {} climbed, ground {}, end {}",
							   angle,
							   speed,
							   climb_count,
							   info.on_ground,
							   local_pos)
				);
				ZN_TEST_ASSERT(false);
			}
		}
	}
}

// A box in the air only gets on a step it was above of at the start of the move, and only if that is enabled
void test_turned_box_mover_climbs_when_falling() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	const Transform3D to_world(Basis(Vector3(0, 1, 0), math::deg_to_rad(30.0)), Vector3(10, 20, 30));
	const TestNode step = make_node(Box3i(Vector3i(-4, 0, -4), Vector3i(8, 2, 8)), to_world, [](const Vector3i pos) {
		return uint32_t(pos.y == 0 ? MODEL_CUBE : (pos.z >= 2 ? MODEL_BOTTOM_HALF : MODEL_AIR));
	});
	const BoxMoverNode node = step.get_mover_node(**mesher);
	const Vector3 motion = to_world.basis.xform(Vector3(0, -0.1, 0.1));
	// From the side of the step to the middle of the box
	const double half_width = 0.3 * (Math::cos(math::deg_to_rad(30.0)) + Math::sin(math::deg_to_rad(30.0)));

	for (const bool enabled : { false, true }) {
		Ref<VoxelBoxMover> mover_ref;
		mover_ref.instantiate();
		VoxelBoxMover &mover = **mover_ref;
		mover.set_step_climbing_enabled(true);
		mover.set_falling_step_climbing_enabled(enabled);

		// Height above the top of the step
		for (const double height : { 0.03, -0.2 }) {
			const Vector3 pos = to_world.xform(Vector3(0.1, 1.5 + height + 0.9, 2.0 - half_width - 0.01));
			const BoxMoveInfo info = mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(&node, 1));
			const Vector3 local_motion = to_world.basis.xform_inv(info.motion);
			const bool climbs = enabled && height > 0;
			ZN_TEST_ASSERT(check(info.stepped_up == climbs && info.on_ground == climbs, info));
			ZN_TEST_ASSERT(check(Math::abs(local_motion.y - (climbs ? MARGIN - height : -0.1)) < ROUNDING, info));
			ZN_TEST_ASSERT(check(Math::abs(local_motion.z - (climbs ? 0.1 : 0.01 - MARGIN)) < ROUNDING, info));
		}
	}
}

// A box that walks against a wall at an angle goes along it with the part of its speed that is in that direction
void test_turned_box_mover_slides() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	Ref<VoxelBoxMover> mover_ref;
	mover_ref.instantiate();
	VoxelBoxMover &mover = **mover_ref;
	mover.set_step_climbing_enabled(true);

	for (const double yaw : { 0.0, 30.0, 45.0 }) {
		// The second and third ones lean the wall towards and away from the box, and the others tilt the way along
		// it
		for (const Vector2 tilt : { Vector2(),
									Vector2(0, 8),
									Vector2(0, -8),
									Vector2(8, 0),
									Vector2(-8, 0),
									Vector2(8, 8),
									Vector2(-8, 8) }) {
			const Basis basis = Basis(Vector3(0, 1, 0), math::deg_to_rad(yaw)) *
					Basis(Vector3(1, 0, 0), math::deg_to_rad(tilt.x)) *
					Basis(Vector3(0, 0, 1), math::deg_to_rad(tilt.y));
			// Walls begin at 2 on X, and at 4 on Z
			const TestNode room = make_node(
					Box3i(Vector3i(-4, 0, -4), Vector3i(8, 5, 10)),
					Transform3D(basis, Vector3(10, 20, 30)),
					[](const Vector3i pos) {
						return pos.y == 0 || pos.x >= 2 || pos.z >= 4 ? uint32_t(MODEL_CUBE) : 0u;
					}
			);
			const BoxMoverNode node = room.get_mover_node(**mesher);
			const Span<const BoxMoverNode> nodes(&node, 1);
			const Vector3 along = (basis.get_column(2) * Vector3(1, 0, 1)).normalized();
			const Vector3 aside = Vector3(along.z, 0, -along.x);
			const Vector3 gravity(0, -0.05, 0);

			Vector3 pos = room.to_world.xform(Vector3(0.5, 2.5, -2));
			for (unsigned int i = 0; i < 30; ++i) {
				pos += mover.move_box_against(pos, aside * 0.1 + gravity, aabb, nodes).motion;
			}
			// Where the edge between the floor and the wall is not level, the box leaves the wall a bit in some moves
			const double tolerance = tilt.x != 0 && tilt.y != 0 ? 0.0035 : 0.001;
			for (unsigned int i = 0; i < 10; ++i) {
				const BoxMoveInfo info = mover.move_box_against(pos, aside * 0.1 + along * 0.15 + gravity, aabb, nodes);
				pos += info.motion;
				if (!info.on_ground || Math::abs(info.motion.dot(along) - 0.15) > tolerance ||
					Math::abs(info.motion.dot(aside)) > tolerance) {
					print_line(
							format("yaw {} tilt {} move {}: along {} aside {}",
								   yaw,
								   tilt,
								   i,
								   info.motion.dot(along),
								   info.motion.dot(aside))
					);
					ZN_TEST_ASSERT(check(false, info));
				}
			}
			// In the corner it stands still
			for (unsigned int i = 0; i < 40; ++i) {
				const BoxMoveInfo info = mover.move_box_against(pos, aside * 0.1 + along * 0.15 + gravity, aabb, nodes);
				pos += info.motion;
				ZN_TEST_ASSERT(check(info.on_ground && (i < 30 || info.motion.length() < ROUNDING), info));
			}
			ZN_TEST_ASSERT(room.to_world.affine_inverse().xform(pos).z > 3);
		}
	}
}

// Walks in all directions. The box has to keep its horizontal speed and stay on the ground.
void test_turned_box_mover_walks_on_slopes() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));

	for (const double frame_rate : { 30.0, 60.0, 144.0 }) {
		for (const double angle : { 8.0, 30.0 }) {
			for (const double yaw : { 0.0, 30.0, 45.0, 90.0 }) {
				const Basis basis = Basis(Vector3(0, 1, 0), math::deg_to_rad(yaw)) *
						Basis(Vector3(1, 0, 0), math::deg_to_rad(angle));
				const TestNode platform = make_platform(basis, Vector3(100, 20, -300));
				const BoxMoverNode node = platform.get_mover_node(**mesher);
				Ref<VoxelBoxMover> mover_ref;
				mover_ref.instantiate();
				VoxelBoxMover &mover = **mover_ref;
				mover.set_step_climbing_enabled(true);

				for (unsigned int direction = 0; direction < 16; ++direction) {
					const Vector3 walk =
							Basis(Vector3(0, 1, 0), direction * math::PI<real_t> / 8).xform(Vector3(6, 0, 0));
					Vector3 pos = platform.to_world.origin + Vector3(0, 1.5, 0);
					for (unsigned int i = 0; i < 20; ++i) {
						pos += mover.move_box_against(
											pos, Vector3(0, -0.1, 0), aabb, Span<const BoxMoverNode>(&node, 1)
						)
									   .motion;
					}
					const Vector3 start = pos;
					const unsigned int frame_count = frame_rate;
					for (unsigned int i = 0; i < frame_count; ++i) {
						const Vector3 motion = (walk + Vector3(0, -20.0 / frame_rate, 0)) / frame_rate;
						const BoxMoveInfo info =
								mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(&node, 1));
						pos += info.motion;
						// The ground is the voxel below the middle, also where others carry the box
						const Vector3 up = basis.get_column(1);
						const Vector3 bottom = pos - Vector3(0, 0.9, 0) - platform.to_world.origin;
						const Vector3 local_below = basis.xform_inv(bottom - Vector3(0, bottom.dot(up) / up.y, 0));
						const Vector3 to_middle =
								(local_below - (Vector3(info.ground_voxel) + Vector3(0.5, 1, 0.5))).abs();
						const bool is_ground_voxel_right = math::max(to_middle.x, to_middle.z) < 0.5 + 0.02 &&
								to_middle.y < 0.01 && info.ground_normal.dot(up) > 0.9999;
						if (!info.on_ground || info.stepped_up || !is_ground_voxel_right) {
							print_line(
									format("rate {} angle {} yaw {} direction {} frame {}: motion {} ground {} {} "
										   "below {} normal {}",
										   frame_rate,
										   angle,
										   yaw,
										   direction,
										   i,
										   info.motion,
										   info.on_ground,
										   info.ground_voxel,
										   local_below,
										   info.ground_normal)
							);
							ZN_TEST_ASSERT(false);
						}
					}
					const Vector3 difference = pos - start - walk;
					ZN_TEST_ASSERT(Math::abs(difference.x) < 0.005 && Math::abs(difference.z) < 0.005);
				}
			}
		}
	}
}

namespace {

// Starts in the middle of one of the grown boxes more often than not, if `inside` is true
Vector3 get_start_position(RandomPCG &rng, const SlowWorld &world, const Vector3 center, const double range) {
	if (world.boxes.size() > 0 && rng.rand(4) != 0) {
		const SlowBox &box = world.boxes[rng.rand(world.boxes.size())];
		return Vector3(box.middle.x, box.middle.y, box.middle.z) + get_random_vector(rng, 0.8);
	}
	return center + get_random_vector(rng, range);
}

struct TestWorld {
	StdVector<TestNode> nodes;
	StdVector<BoxMoverNode> mover_nodes;
	SlowWorld slow_world;
	double max_scale = 0;
};

// Floors, thin walls and blocks at any angle
void make_random_world(
		RandomPCG &rng,
		const VoxelMesher &mesher,
		const Vector3 center,
		const unsigned int max_density,
		// If true, most of the voxels are full
		const bool is_dense,
		TestWorld &world
) {
	const unsigned int node_count = 1 + rng.rand(3);
	for (unsigned int i = 0; i < node_count; ++i) {
		Basis basis = make_random_basis(rng, rng.rand(4));
		double scale = 1;
		if (rng.rand(3) == 0) {
			scale = get_random(rng, 0.5, 2);
			basis = basis * Basis::from_scale(Vector3(scale, scale, scale));
		}
		if (rng.rand(5) == 0) {
			// Mirrored
			basis = basis * Basis::from_scale(Vector3(-1, 1, 1));
		}
		world.max_scale = math::max(world.max_scale, scale);
		const Box3i box(
				-Vector3i(1 + rng.rand(3), 1 + rng.rand(3), 1 + rng.rand(3)),
				Vector3i(3 + rng.rand(4), 3 + rng.rand(4), 3 + rng.rand(4))
		);
		const int floor_y = box.position.y;
		const unsigned int density = 2 + rng.rand(max_density);
		world.nodes.push_back(
				make_node(box, Transform3D(basis, center + get_random_vector(rng, 2)), [&](const Vector3i pos) {
					if (is_dense && rng.rand(4) != 0) {
						return uint32_t(MODEL_CUBE);
					}
					return pos.y == floor_y ? uint32_t(MODEL_BOTTOM_HALF)
											: (rng.rand(density) == 0 ? rng.rand(MODEL_COUNT) : 0);
				})
		);
		world.slow_world.add(world.nodes.back());
	}
	for (const TestNode &node : world.nodes) {
		world.mover_nodes.push_back(node.get_mover_node(mesher));
	}
}

} // namespace

// Follows the way of fast boxes in small steps. They must not go through anything, no matter how thin it is.
void test_turned_box_mover_way() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	RandomPCG rng;
	rng.seed(77123);

	static constexpr double STEP = 0.02;
	// Shorter than this, a box could be between two steps while it goes over a corner
	static constexpr double LONG_MOTION = 1.5;

	unsigned int move_count = 0;
	unsigned int long_count = 0;
	unsigned int stopped_long_count = 0;
	unsigned int climb_count = 0;
	double max_depth = 0;

	for (unsigned int world_index = 0; world_index < 300; ++world_index) {
		TestWorld world;
		const Vector3 center = get_random_vector(rng, 10);
		make_random_world(rng, **mesher, center, 6, false, world);

		Ref<VoxelBoxMover> mover_ref;
		mover_ref.instantiate();
		VoxelBoxMover &mover = **mover_ref;
		mover.testing_set_always_exact(true);
		mover.set_step_climbing_enabled(rng.rand(4) != 0);
		mover.set_falling_step_climbing_enabled(rng.rand(2) == 0);

		for (unsigned int i = 0; i < 20; ++i) {
			const AABB aabb = make_random_aabb(rng);
			Vector3 pos = center + get_random_vector(rng, 3.5);
			if (world.slow_world.get_distance(pos, aabb) < MARGIN) {
				continue;
			}
			Vector3 motion = get_random_vector(rng, rng.rand(3) == 0 ? 0.5 : 5);
			if (rng.rand(3) != 0) {
				// Walk on what is below
				motion.y *= 0.05;
				pos += mover.move_box_against(pos, Vector3(0, -4, 0), aabb, to_span(world.mover_nodes)).motion;
			}
			const BoxMoveInfo info = mover.move_box_against(pos, motion, aabb, to_span(world.mover_nodes));
			const StdVector<Vector3d> &path = mover.testing_get_path();
			if (path.size() == 0) {
				// Nothing is near
				ZN_TEST_ASSERT(info.motion == motion);
				continue;
			}
			++move_count;
			const bool is_long = motion.length() > LONG_MOTION;
			long_count += is_long;
			stopped_long_count += is_long && info.blocked_sides != 0;
			climb_count += info.stepped_up;

			// The way begins and ends where it should
			ZN_TEST_ASSERT(path[0] == Vector3d());
			ZN_TEST_ASSERT(math::length(path[path.size() - 1] - to_double(info.motion)) < ROUNDING);

			double highest_rise = 0;
			for (unsigned int corner = 1; corner < path.size(); ++corner) {
				const Vector3d begin = path[corner - 1];
				const Vector3d leg = path[corner] - begin;
				const double length = math::length(leg);
				if (leg.x == 0 && leg.z == 0) {
					highest_rise = math::max(highest_rise, leg.y);
				}
				const unsigned int step_count = 1 + static_cast<unsigned int>(length / STEP);
				for (unsigned int step = 1; step <= step_count; ++step) {
					const Vector3d p = begin + leg * (double(step) / step_count);
					const double depth = world.slow_world.get_depth(to_double(pos) + p, aabb);
					max_depth = math::max(max_depth, depth);
					if (depth > ROUNDING) {
						print_line(
								format("world {} move {}: pos {} size {} motion {} result {} leg {} of {} depth {} "
									   "climbed {}",
									   world_index,
									   i,
									   pos,
									   aabb.size,
									   motion,
									   info.motion,
									   corner,
									   path.size() - 1,
									   depth,
									   info.stepped_up)
						);
						ZN_TEST_ASSERT(false);
					}
				}
			}
			// Going up is only allowed for steps, and not higher than they can be. The floor is at most 45 degrees
			// steep, and the height is measured along its normal.
			if (info.stepped_up) {
				ZN_TEST_ASSERT(mover.is_step_climbing_enabled());
				const double max_rise = 0.5 * world.max_scale * math::sqrt(2.0) + 0.01;
				ZN_TEST_ASSERT(highest_rise <= max_rise);
				ZN_TEST_ASSERT(info.climbed_height <= max_rise);
			} else if (motion.y <= 0) {
				// Only to keep the margin
				ZN_TEST_ASSERT(highest_rise < 0.01);
			}
		}
	}
	print_line(
			format("{} moves, {} long, {} of them stopped, {} climbed, max depth {}",
				   move_count,
				   long_count,
				   stopped_long_count,
				   climb_count,
				   max_depth)
	);
	ZN_TEST_ASSERT(stopped_long_count > 500);
	ZN_TEST_ASSERT(climb_count > 20);
}

namespace {

bool is_point_free(const SlowWorld &world, const Vector3d point, const double min_distance) {
	for (const SlowBox &box : world.boxes) {
		const Vector3d relative = point - box.middle;
		const Vector3d diagonal = box.corners[7] - box.corners[0];
		bool is_inside = true;
		for (const Vector3d edge : box.edges) {
			is_inside = is_inside &&
					Math::abs(math::dot(edge, relative)) < Math::abs(math::dot(edge, diagonal)) * 0.5 + min_distance;
		}
		if (is_inside) {
			return false;
		}
	}
	return true;
}

// Checks points all over a box, and a bit around it
void get_free_points(
		const SlowWorld &world,
		const Vector3d pos,
		const AABB aabb,
		const int count,
		StdVector<Vector3d> &points
) {
	for (int z = 0; z <= count; ++z) {
		for (int y = 0; y <= count; ++y) {
			for (int x = 0; x <= count; ++x) {
				const Vector3d part = Vector3d(x, y, z) / double(count) - Vector3d(0.5);
				const Vector3d size = to_double(aabb.size) + Vector3d(0.01);
				const Vector3d point = pos + Vector3d(part.x * size.x, part.y * size.y, part.z * size.z);
				if (is_point_free(world, point, 0)) {
					points.push_back(point);
				}
			}
		}
	}
}

bool are_free(const SlowWorld &world, const StdVector<Vector3d> &points, const Vector3d offset) {
	for (const Vector3d point : points) {
		if (!is_point_free(world, point + offset, 0.005)) {
			return false;
		}
	}
	return true;
}

} // namespace

// Boxes that start in something, compared with a slow search of the nearest free place
void test_turned_box_mover_lets_out() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	RandomPCG rng;
	rng.seed(5150);

	static constexpr double STEP = 0.04;

	unsigned int up_count = 0;
	unsigned int side_count = 0;
	unsigned int stuck_count = 0;
	unsigned int free_way_count = 0;
	unsigned int complete_way_count = 0;

	for (unsigned int world_index = 0; world_index < 30; ++world_index) {
		TestWorld world;
		const Vector3 center = get_random_vector(rng, 10);
		make_random_world(rng, **mesher, center, 2, world_index % 2 == 1, world);

		Ref<VoxelBoxMover> mover_ref;
		mover_ref.instantiate();
		VoxelBoxMover &mover = **mover_ref;
		mover.set_step_climbing_enabled(rng.rand(2) == 0);

		for (unsigned int start_index = 0; start_index < 8; ++start_index) {
			const AABB aabb = make_random_aabb(rng);
			const Vector3 pos = get_start_position(rng, world.slow_world, center, 2.5);
			// A box does not go farther than half of its size and 1.5 voxels, and its corners are less than 1.4 away
			const SlowWorld slow_world = world.slow_world.get_near(pos, 1.0 + 1.5 * 2.0 + 1.4 + 0.5);
			if (slow_world.get_distance(pos, aabb) > -0.001) {
				continue;
			}
			const BoxMoveInfo info = mover.move_box_against(pos, Vector3(), aabb, to_span(world.mover_nodes));
			const double moved_distance = info.motion.length();

			// Search along the axes of the world and of what the box is in
			StdVector<Vector3d> directions;
			directions.push_back(Vector3d(0, 1, 0));
			for (const double side : { -1.0, 1.0 }) {
				directions.push_back(Vector3d(side, 0, 0));
				directions.push_back(Vector3d(0, side, 0));
				directions.push_back(Vector3d(0, 0, side));
			}
			StdVector<bool> touched;
			double min_step_height = 1000;
			const SlowBox start_box = make_slow_box(pos, aabb);
			for (const SlowBox &box : slow_world.boxes) {
				touched.push_back(get_slow_separation(start_box, box).distance < 0);
				if (touched.back()) {
					for (const Vector3d edge : box.edges) {
						directions.push_back(edge);
						directions.push_back(-edge);
					}
				}
			}
			for (const TestNode &node : world.nodes) {
				min_step_height = math::min(min_step_height, 0.5 * node.to_world.basis.get_column(0).length());
			}
			const Vector3 size = aabb.size;
			const double max_distance = math::max(size.x, math::max(size.y, size.z)) * 0.5 + 1.5 * world.max_scale;
			double nearest = 1000;
			bool is_up_free = false;
			for (unsigned int i = 0; i < directions.size(); ++i) {
				for (double distance = STEP; distance < math::min(max_distance, nearest); distance += STEP) {
					const SlowBox box = make_slow_box(to_double(pos) + directions[i] * distance, aabb);
					double free_distance = 1000;
					bool through = false;
					for (unsigned int j = 0; j < slow_world.boxes.size(); ++j) {
						if (is_far(box, slow_world.boxes[j])) {
							continue;
						}
						const double d = get_slow_separation(box, slow_world.boxes[j]).distance;
						free_distance = math::min(free_distance, d);
						through = through || (!touched[j] && d < 0.01);
					}
					if (through) {
						break;
					}
					if (free_distance > 0.01) {
						nearest = distance;
						is_up_free = is_up_free || (i == 0 && distance <= min_step_height);
						break;
					}
				}
			}

			const double end_distance = slow_world.get_distance(pos + info.motion, aabb);
			const bool is_up = info.motion.y > 0 && Math::abs(info.motion.x) + Math::abs(info.motion.z) < 0.005;
			bool ok;
			if (info.stuck) {
				ok = info.motion == Vector3() && nearest == 1000;
				++stuck_count;
			} else {
				ok = end_distance >= -ROUNDING && (is_up_free ? is_up : (is_up || moved_distance <= nearest + 0.005));
				up_count += is_up;
				side_count += !is_up;
			}
			if (!ok) {
				print_line(
						format("world {} start {}: pos {} size {} result {} stuck {} distance {} nearest {} up {}",
							   world_index,
							   start_index,
							   pos,
							   aabb.size,
							   info.motion,
							   info.stuck,
							   end_distance,
							   nearest,
							   is_up_free)
				);
				ZN_TEST_ASSERT(false);
			}

			// Moving at the same time
			const Vector3 motion = get_random_vector(rng, 0.5);
			const BoxMoveInfo move_info = mover.move_box_against(pos, motion, aabb, to_span(world.mover_nodes));
			ZN_TEST_ASSERT(move_info.stuck == info.stuck);
			if (!info.stuck) {
				ZN_TEST_ASSERT(slow_world.get_distance(pos + move_info.motion, aabb) >= -ROUNDING);
				continue;
			}

			// It can go where no part of it gets into anything else, and it never gets completely into something if a
			// part of it was free
			Vector3 stuck_pos = pos;
			const SlowWorld stuck_world = world.slow_world.get_near(pos, 1.4 + 10 * 0.1 * 1.8);
			for (unsigned int i = 0; i < 10; ++i) {
				Vector3 stuck_motion = get_random_vector(rng, 0.1);
				if (i % 2 == 0) {
					const unsigned int axis = rng.rand(3);
					const real_t length = stuck_motion[axis];
					stuck_motion = Vector3();
					stuck_motion[axis] = length;
				}
				const BoxMoveInfo stuck_info =
						mover.move_box_against(stuck_pos, stuck_motion, aabb, to_span(world.mover_nodes));
				if (!stuck_info.stuck) {
					break;
				}
				StdVector<Vector3d> free_points;
				get_free_points(stuck_world, to_double(stuck_pos), aabb, 10, free_points);
				// Thin parts can be between the points
				bool is_way_free = i % 2 == 0 && free_points.size() > 250;
				for (unsigned int step = 1; step <= 10 && is_way_free; ++step) {
					is_way_free = are_free(stuck_world, free_points, to_double(stuck_motion) * (step / 10.0));
				}
				free_way_count += is_way_free;
				const double way_difference = is_way_free ? (stuck_info.motion - stuck_motion).length() : 0.0;
				complete_way_count += is_way_free && way_difference < ROUNDING;
				// Something can be between the points
				const double max_way_difference = 0.1 * math::max(size.x, math::max(size.y, size.z));
				StdVector<Vector3d> end_free_points;
				get_free_points(stuck_world, to_double(stuck_pos + stuck_info.motion), aabb, 10, end_free_points);
				if (end_free_points.size() == 0 && free_points.size() > 250) {
					// It can be between the points
					get_free_points(stuck_world, to_double(stuck_pos + stuck_info.motion), aabb, 40, end_free_points);
				}
				if ((free_points.size() > 250 && end_free_points.size() == 0) || way_difference > max_way_difference) {
					print_line(
							format("world {} start {} move {}: pos {} size {} motion {} result {} free {} to {}",
								   world_index,
								   start_index,
								   i,
								   stuck_pos,
								   aabb.size,
								   stuck_motion,
								   stuck_info.motion,
								   free_points.size(),
								   end_free_points.size())
					);
					ZN_TEST_ASSERT(false);
				}
				stuck_pos += stuck_info.motion;
			}
		}
	}
	print_line(
			format("{} up, {} to a side, {} stuck, {} free ways of stuck boxes, {} complete",
				   up_count,
				   side_count,
				   stuck_count,
				   free_way_count,
				   complete_way_count)
	);
	ZN_TEST_ASSERT(up_count > 15);
	ZN_TEST_ASSERT(side_count > 50);
	ZN_TEST_ASSERT(stuck_count > 8);
	ZN_TEST_ASSERT(free_way_count > 0);
}

// Simple cases of boxes that start in something
void test_turned_box_mover_stuck() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	Ref<VoxelBoxMover> mover_ref;
	mover_ref.instantiate();
	VoxelBoxMover &mover = **mover_ref;

	const auto is_close = [](const Vector3 a, const Vector3 b) { //
		return (a - b).length() < 0.003;
	};

	for (const double yaw : { 0.0, 30.0, 45.0 }) {
		const Basis basis(Vector3(0, 1, 0), math::deg_to_rad(yaw));
		const Transform3D to_world(basis, Vector3(5, 6, 7));

		// A floor with its top at 0, and a wall that begins at 4 on X
		const TestNode floor =
				make_node(Box3i(Vector3i(-4, -3, -8), Vector3i(12, 7, 16)), to_world, [](const Vector3i pos) {
					return pos.y < 0 || pos.x >= 4 ? uint32_t(MODEL_CUBE) : 0u;
				});
		const BoxMoverNode node = floor.get_mover_node(**mesher);
		const Span<const BoxMoverNode> nodes(&node, 1);

		// Up, within the step height
		Vector3 pos = to_world.xform(Vector3(0.5, 0.9 - 0.4, 0.5));
		BoxMoveInfo info = mover.move_box_against(pos, Vector3(), aabb, nodes);
		ZN_TEST_ASSERT(check(!info.stuck && info.on_ground && !info.stepped_up, info));
		ZN_TEST_ASSERT(check(is_close(info.motion, Vector3(0, 0.4 + MARGIN, 0)), info));
		// It also moves as asked
		const Vector3 walk = basis.xform(Vector3(0.1, 0, 0.05));
		info = mover.move_box_against(pos, walk, aabb, nodes);
		ZN_TEST_ASSERT(check(is_close(info.motion, walk + Vector3(0, 0.4 + MARGIN, 0)), info));
		ZN_TEST_ASSERT(check(info.blocked_sides == 0, info));

		// Into the wall, to the nearest side
		const double half_width = 0.3 * (Math::abs(basis.get_column(0).x) + Math::abs(basis.get_column(0).z));
		pos = to_world.xform(Vector3(4 - half_width + 0.3, 1.5, 0.5));
		info = mover.move_box_against(pos, Vector3(), aabb, nodes);
		ZN_TEST_ASSERT(check(!info.stuck && !info.on_ground, info));
		ZN_TEST_ASSERT(check(is_close(info.motion, basis.xform(Vector3(-0.3 - MARGIN, 0, 0))), info));

		// Into the corner of two walls, which takes two directions
		const TestNode corner =
				make_node(Box3i(Vector3i(-4, -3, -4), Vector3i(12, 7, 12)), to_world, [](const Vector3i voxel_pos) {
					return voxel_pos.y < 0 || voxel_pos.x >= 4 || voxel_pos.z >= 4 ? uint32_t(MODEL_CUBE) : 0u;
				});
		const BoxMoverNode corner_node = corner.get_mover_node(**mesher);
		pos = to_world.xform(Vector3(4 - half_width + 0.3, 1.5, 4 - half_width + 0.2));
		info = mover.move_box_against(pos, Vector3(), aabb, Span<const BoxMoverNode>(&corner_node, 1));
		ZN_TEST_ASSERT(check(!info.stuck && !info.on_ground, info));
		if (yaw == 0.0) {
			ZN_TEST_ASSERT(check(is_close(info.motion, Vector3(-0.3 - MARGIN, 0, -0.2 - MARGIN)), info));
		} else {
			// One direction can be enough, because an axis of the world leads away from both walls
			ZN_TEST_ASSERT(check(info.motion.y == 0 && info.motion.length() < 0.6, info));
		}

		// Between a floor and a ceiling that are too near, without an end to the sides
		const TestNode gap =
				make_node(Box3i(Vector3i(-8, -5, -8), Vector3i(16, 11, 16)), to_world, [](const Vector3i voxel_pos) {
					return voxel_pos.y != 0 ? uint32_t(MODEL_CUBE) : 0u;
				});
		const BoxMoverNode gap_node = gap.get_mover_node(**mesher);
		const Span<const BoxMoverNode> gap_nodes(&gap_node, 1);

		// A wall stops all of what is free of the box, which is what is between the floor and the ceiling. It can take
		// several tries to find the largest free part.
		const TestNode gap_with_wall =
				make_node(Box3i(Vector3i(-8, -5, -8), Vector3i(16, 11, 16)), to_world, [](const Vector3i p) {
					return p.y != 0 || p.x >= 2 ? uint32_t(MODEL_CUBE) : 0u;
				});
		const BoxMoverNode gap_with_wall_node = gap_with_wall.get_mover_node(**mesher);
		SlowWorld wall;
		wall.add(make_node(Box3i(Vector3i(2, 0, -8), Vector3i(6, 1, 16)), to_world, [](Vector3i) {
			return uint32_t(MODEL_CUBE);
		}));
		for (const real_t width : { 0.6, 2.6 }) {
			for (const real_t distance : { 0.1, 0.35, 0.6, 0.9 }) {
				const double reach = width / 0.6 * half_width;
				pos = to_world.xform(Vector3(2 - reach - distance, 0.5, 0.2));
				const AABB wide_aabb = make_centered_aabb(Vector3(width, 1.8, width));
				info = mover.move_box_against(
						pos,
						basis.xform(Vector3(1.5, 0, 0)),
						wide_aabb,
						Span<const BoxMoverNode>(&gap_with_wall_node, 1)
				);
				const AABB free_aabb = make_centered_aabb(Vector3(width, 0.9, width));
				const double wall_distance = wall.get_distance(pos + info.motion, free_aabb);
				if (!info.stuck || Math::abs(wall_distance - MARGIN) > MARGIN + ROUNDING) {
					print_line(
							format("yaw {} width {} distance {}: motion {} stuck {} distance to wall {}",
								   yaw,
								   width,
								   distance,
								   info.motion,
								   info.stuck,
								   wall_distance)
					);
					ZN_TEST_ASSERT(false);
				}
			}
		}

		for (const real_t x : { -0.1, 0.0, 0.1, 0.3, 0.5 }) {
			pos = to_world.xform(Vector3(x, 0.5, 0.1));
			info = mover.move_box_against(pos, Vector3(), aabb, gap_nodes);
			ZN_TEST_ASSERT(check(info.stuck && info.motion == Vector3() && !info.stepped_up && info.area_loaded, info));
			// It can walk, but neither go up nor down
			for (const Vector3 motion : { Vector3(0.3, 0, 0), Vector3(0, 0, -0.3), Vector3(0.2, 0, 0.2) }) {
				info = mover.move_box_against(pos, motion, aabb, gap_nodes);
				ZN_TEST_ASSERT(check(info.stuck && is_close(info.motion, motion) && info.blocked_sides == 0, info));
			}
			for (const real_t y : { -0.2, 0.2 }) {
				info = mover.move_box_against(pos, Vector3(0, y, 0), aabb, gap_nodes);
				if (!info.stuck || !is_close(info.motion, Vector3()) || info.blocked_sides == 0) {
					print_line(
							format("yaw {} y {}: stuck {} motion {} sides {}",
								   yaw,
								   y,
								   info.stuck,
								   info.motion,
								   int(info.blocked_sides))
					);
					ZN_TEST_ASSERT(false);
				}
			}
		}
	}
}

// A box of which nothing is free can move where it does not get deeper, but not through what it is not in
void test_turned_box_mover_buried() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	RandomPCG rng;
	rng.seed(368);
	Ref<VoxelBoxMover> mover_ref;
	mover_ref.instantiate();
	VoxelBoxMover &mover = **mover_ref;

	unsigned int stopped_count = 0;
	unsigned int completed_count = 0;

	for (const double yaw : { 0.0, 30.0 }) {
		for (const double room_yaw : { 0.0, 20.0 }) {
			const Vector3 center(5, 6, 7);
			// One large voxel, with a room in it that is closed on all sides
			const Basis block_basis = Basis(Vector3(0, 1, 0), math::deg_to_rad(yaw)).scaled(Vector3(14, 14, 14));
			const TestNode block = make_node(
					Box3i(Vector3i(), Vector3i(1, 1, 1)),
					Transform3D(block_basis, center - block_basis.xform(Vector3(0.5, 0.5, 0.5))),
					[](Vector3i) { return uint32_t(MODEL_CUBE); }
			);
			const TestNode room = make_node(
					Box3i(Vector3i(-4, -4, -4), Vector3i(8, 8, 8)),
					Transform3D(Basis(Vector3(0, 1, 0), math::deg_to_rad(room_yaw)), center),
					[](const Vector3i pos) {
						const Vector3i d = math::max(pos, -pos - Vector3i(1, 1, 1));
						return math::max(d.x, math::max(d.y, d.z)) == 3 ? uint32_t(MODEL_CUBE) : 0u;
					}
			);
			const BoxMoverNode nodes[] = { block.get_mover_node(**mesher), room.get_mover_node(**mesher) };
			SlowWorld slow_block;
			slow_block.add(block);
			SlowWorld slow_room;
			slow_room.add(room);

			for (unsigned int start_index = 0; start_index < 5; ++start_index) {
				Vector3 pos = center + get_random_vector(rng, 1);
				for (unsigned int i = 0; i < 20; ++i) {
					// Some are long enough to go through a wall and out of the block at once
					const Vector3 motion = get_random_vector(rng, i % 2 == 0 ? 0.5 : 30.0);
					const double depth = -slow_block.get_distance(pos, aabb);
					const BoxMoveInfo info =
							mover.move_box_against(pos, motion, aabb, Span<const BoxMoverNode>(nodes, 2));
					pos += info.motion;
					const double end_depth = -slow_block.get_distance(pos, aabb);
					const double room_distance = slow_room.get_distance(pos, aabb);
					const Vector3 local_pos = room.to_world.affine_inverse().xform(pos);
					const bool is_in_room =
							math::max(Math::abs(local_pos.x), Math::abs(local_pos.z)) < 3 && Math::abs(local_pos.y) < 3;
					if (!info.stuck || !is_in_room || end_depth > depth + ROUNDING || room_distance < -ROUNDING) {
						print_line(
								format("yaw {} room {} start {} move {}: motion {} result {} stuck {} depth {} to {} "
									   "room distance {} local pos {}",
									   yaw,
									   room_yaw,
									   start_index,
									   i,
									   motion,
									   info.motion,
									   info.stuck,
									   depth,
									   end_depth,
									   room_distance,
									   local_pos)
						);
						ZN_TEST_ASSERT(false);
					}
					stopped_count += room_distance < MARGIN + ROUNDING;
					completed_count += (info.motion - motion).length() < ROUNDING;
				}
			}
		}
	}
	print_line(format("{} moves end at a wall, {} are complete", stopped_count, completed_count));
	ZN_TEST_ASSERT(stopped_count > 100);
	ZN_TEST_ASSERT(completed_count > 10);
}

// What is not loaded is a wall, but not ground
void test_turned_box_mover_unloaded() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));

	for (const double yaw : { 0.0, 30.0, 45.0, 200.0 }) {
		for (const double tilt : { 0.0, 8.0 }) {
			const Basis basis =
					Basis(Vector3(1, 0, 0), math::deg_to_rad(tilt)) * Basis(Vector3(0, 1, 0), math::deg_to_rad(yaw));
			const Transform3D to_world(basis, Vector3(3, 4, 5));

			// Blocks from -1 to 1. Those at 1 on X, and those at -1 on Y, are missing.
			TestNode node;
			node.data = make_shared_instance<VoxelData>();
			node.to_world = to_world;
			const Box3i block_box(Vector3i(-1, -1, -1), Vector3i(3, 3, 3));
			node.data->set_bounds(Box3i(block_box.position * BLOCK_SIZE, block_box.size * BLOCK_SIZE));
			ZN_TEST_ASSERT(node.data->is_streaming_enabled());
			block_box.for_each_cell([&](const Vector3i bpos) {
				if (bpos.x == 1 || bpos.y == -1) {
					return;
				}
				std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
				voxels->create(Vector3iUtil::create(BLOCK_SIZE));
				ZN_TEST_ASSERT(node.data->try_set_block(bpos, VoxelDataBlock(voxels, 0)));
			});
			BoxMoverNode mover_node = node.get_mover_node(**mesher);
			mover_node.has_used_box = false;
			const Span<const BoxMoverNode> nodes(&mover_node, 1);

			SlowWorld unloaded;
			for (const Vector3i begin : { Vector3i(16, -16, -16), Vector3i(-16, -16, -16) }) {
				const Vector3 size = begin.x == 16 ? Vector3(16, 48, 48) : Vector3(48, 16, 48);
				unloaded.boxes.push_back(make_slow_box(
						to_double(to_world.xform(begin)),
						to_double(basis.get_column(0)) * size.x,
						to_double(basis.get_column(1)) * size.y,
						to_double(basis.get_column(2)) * size.z
				));
			}

			Ref<VoxelBoxMover> mover_ref;
			mover_ref.instantiate();
			VoxelBoxMover &mover = **mover_ref;
			mover.set_step_climbing_enabled(true);

			// Far from the missing ones
			Vector3 pos = to_world.xform(Vector3(5, 8, 5));
			BoxMoveInfo info = mover.move_box_against(pos, Vector3(0.1, 0, 0), aabb, nodes);
			ZN_TEST_ASSERT(
					check(info.area_loaded && info.motion == Vector3(0.1, 0, 0) && info.blocked_sides == 0, info)
			);

			// Beside them, in small steps and with one fast move
			for (const double speed : { 0.3, 20.0 }) {
				pos = to_world.xform(Vector3(12, 8, 5));
				const Vector3 direction = basis.xform(Vector3(speed, 0, 0));
				const Vector3 motion(direction.x, 0, direction.z);
				for (unsigned int i = 0; i < 20; ++i) {
					info = mover.move_box_against(pos, motion, aabb, nodes);
					pos += info.motion;
				}
				const double distance = unloaded.get_distance(pos, aabb);
				if (distance < MARGIN - ROUNDING || distance > MARGIN + ROUNDING) {
					print_line(format("yaw {} tilt {} speed {}: distance {}", yaw, tilt, speed, distance));
					ZN_TEST_ASSERT(false);
				}
				ZN_TEST_ASSERT(check(!info.area_loaded && info.blocked_sides != 0 && !info.stuck, info));
				// It can go back
				info = mover.move_box_against(pos, -motion * 0.01, aabb, nodes);
				ZN_TEST_ASSERT(check((info.motion + motion * 0.01).length() < ROUNDING, info));
			}

			// Above them
			pos = to_world.xform(Vector3(5, 2, 5));
			for (unsigned int i = 0; i < 20; ++i) {
				info = mover.move_box_against(pos, Vector3(0, -0.3, 0), aabb, nodes);
				pos += info.motion;
				ZN_TEST_ASSERT(check(!info.on_ground && info.ground_node_index == -1, info));
			}
			const double distance = unloaded.get_distance(pos, aabb);
			ZN_TEST_ASSERT(distance > MARGIN - ROUNDING && distance < MARGIN + ROUNDING);
			ZN_TEST_ASSERT(
					check(!info.area_loaded && (info.blocked_sides & VoxelBoxMoveResult::SIDE_NEGATIVE_Y) != 0, info)
			);

			// In them, where nothing is known
			pos = to_world.xform(Vector3(5, -3, 5));
			for (const Vector3 motion : { Vector3(), Vector3(0, 1, 0), Vector3(0.1, 0.1, 0.1) }) {
				info = mover.move_box_against(pos, motion, aabb, nodes);
				ZN_TEST_ASSERT(
						check(info.motion == Vector3() && !info.area_loaded && !info.stuck && !info.on_ground, info)
				);
			}

			// Outside of the bounds there is nothing
			pos = to_world.xform(Vector3(5, 40, 5));
			info = mover.move_box_against(pos, Vector3(0.1, 0.1, 0.1), aabb, nodes);
			ZN_TEST_ASSERT(check(info.motion == Vector3(0.1, 0.1, 0.1) && info.area_loaded, info));

			// Without streaming, everything is missing until all is loaded
			node.data->set_streaming_enabled(false);
			node.data->set_full_load_completed(false);
			pos = to_world.xform(Vector3(5, 8, 5));
			info = mover.move_box_against(pos, Vector3(0.1, 0, 0), aabb, nodes);
			ZN_TEST_ASSERT(check(info.motion == Vector3() && !info.area_loaded, info));
			node.data->set_full_load_completed(true);
			info = mover.move_box_against(pos, Vector3(0.1, 0, 0), aabb, nodes);
			ZN_TEST_ASSERT(check(info.motion == Vector3(0.1, 0, 0) && info.area_loaded, info));
		}
	}
}

void test_turned_box_mover_scales() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher();
	const AABB aabb = make_centered_aabb(Vector3(0.6, 1.8, 0.6));
	Ref<VoxelBoxMover> mover_ref;
	mover_ref.instantiate();
	VoxelBoxMover &mover = **mover_ref;
	mover.set_step_climbing_enabled(true);

	// A node with another scale on one axis prints an error and is left out. The others still count.
	const TestNode floor = make_platform(Basis(Vector3(0, 1, 0), 0.5), Vector3());
	for (const Vector3 scale : { Vector3(1, 2, 1), Vector3(1, 1, 1.01), Vector3(0, 0, 0) }) {
		const TestNode uneven = make_platform(Basis::from_scale(scale), Vector3(0, 1.5, 0));
		const BoxMoverNode nodes[] = { uneven.get_mover_node(**mesher), floor.get_mover_node(**mesher) };
		const BoxMoveInfo info =
				mover.move_box_against(Vector3(0, 3, 0), Vector3(0, -5, 0), aabb, Span<const BoxMoverNode>(nodes, 2));
		ZN_TEST_ASSERT(check(Math::abs(info.motion.y + 2.1 - MARGIN) < 0.0001, info));
		ZN_TEST_ASSERT(check(info.on_ground && info.ground_node_index == 1, info));
	}

	// The step height is in voxels of the node that is stepped on. A floor with a scale of 1, and steps that are one
	// half block of another node.
	for (const double yaw : { 0.0, 30.0 }) {
		for (const double scale : { 0.5, 1.0, 2.0 }) {
			for (const uint32_t model : { uint32_t(MODEL_BOTTOM_HALF), uint32_t(MODEL_CUBE) }) {
				const Basis basis(Vector3(0, 1, 0), math::deg_to_rad(yaw));
				const TestNode ground = make_platform(basis, Vector3());
				const TestNode step = make_node(
						Box3i(Vector3i(0, 0, -8), Vector3i(4, 1, 16)),
						Transform3D(
								basis * Basis::from_scale(Vector3(scale, scale, scale)), basis.xform(Vector3(1, 0, 0))
						),
						[model](Vector3i) { return model; }
				);
				const BoxMoverNode nodes[] = { ground.get_mover_node(**mesher), step.get_mover_node(**mesher) };
				Vector3 pos(0, 0.9 + MARGIN, 0);
				bool stepped_up = false;
				BoxMoveInfo info;
				for (unsigned int i = 0; i < 15; ++i) {
					info = mover.move_box_against(
							pos,
							basis.xform(Vector3(0.1, 0, 0)) - Vector3(0, 0.05, 0),
							aabb,
							Span<const BoxMoverNode>(nodes, 2)
					);
					pos += info.motion;
					stepped_up = stepped_up || info.stepped_up;
				}
				const bool can_climb = model == MODEL_BOTTOM_HALF;
				const double expected_y = 0.9 + MARGIN + (can_climb ? 0.5 * scale : 0.0);
				// Alone, a node that is not turned has the margin of `move_box`, which is in voxels
				const double max_difference = Math::abs(scale - 1.0) * MARGIN + ROUNDING;
				if (stepped_up != can_climb || Math::abs(pos.y - expected_y) > max_difference) {
					print_line(format("yaw {} scale {} model {}: {} {}", yaw, scale, model, stepped_up, pos));
					ZN_TEST_ASSERT(false);
				}
				ZN_TEST_ASSERT(check(info.ground_node_index == (can_climb ? 1 : 0), info));
			}
		}
	}
}

} // namespace zylann::voxel::tests
