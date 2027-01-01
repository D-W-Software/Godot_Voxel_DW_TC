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
	return box;
}

SlowBox make_slow_box(const Vector3 pos, const AABB aabb) {
	return make_slow_box(
			to_double(pos) + to_double(aabb.position),
			Vector3d(aabb.size.x, 0, 0),
			Vector3d(0, aabb.size.y, 0),
			Vector3d(0, 0, aabb.size.z)
	);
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

	double get_distance(const Vector3 pos, const AABB aabb) const {
		const SlowBox a = make_slow_box(pos, aabb);
		double distance = std::numeric_limits<double>::max();
		for (const SlowBox &b : boxes) {
			distance = math::min(distance, get_slow_separation(a, b).distance);
		}
		return distance;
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
				const bool far = stopped && !slow_world.is_blocked(end, aabb, motion, margin + ROUNDING);
				if (inside || far || info.stuck || !info.area_loaded) {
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
								   far,
								   info.stuck,
								   info.stepped_up)
					);
				}
				ZN_TEST_ASSERT(!inside);
				ZN_TEST_ASSERT(!far);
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

	for (unsigned int room_index = 0; room_index < 200; ++room_index) {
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

		for (unsigned int i = 0; i < 200; ++i) {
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

	for (unsigned int world_index = 0; world_index < 400; ++world_index) {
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
				ZN_TEST_ASSERT(same.motion == expected.motion);
				ZN_TEST_ASSERT(same.on_ground == expected.on_ground);
				ZN_TEST_ASSERT(same.ground_voxel == expected.ground_voxel);
				ZN_TEST_ASSERT(same.ground_position == expected.ground_position);
				ZN_TEST_ASSERT(same.blocked_sides == expected.blocked_sides);
				ZN_TEST_ASSERT(same.stepped_up == expected.stepped_up);
				ZN_TEST_ASSERT(same.climbed_height == expected.climbed_height);
				ZN_TEST_ASSERT(same.area_loaded == expected.area_loaded);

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
	ZN_TEST_ASSERT(climb_count > 300);
	ZN_TEST_ASSERT(ground_count > 5000);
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
				// 60 seconds after it landed
				for (unsigned int i = 0; i < 3720; ++i) {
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
					if (i >= 120 && (!info.on_ground || pos != rest_pos)) {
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
						if (!info.on_ground || info.stepped_up) {
							print_line(
									format("rate {} angle {} yaw {} direction {} frame {}: motion {} ground {}",
										   frame_rate,
										   angle,
										   yaw,
										   direction,
										   i,
										   info.motion,
										   info.on_ground)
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

} // namespace zylann::voxel::tests
