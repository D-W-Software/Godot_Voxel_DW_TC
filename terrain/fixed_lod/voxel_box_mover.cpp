#include "voxel_box_mover.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/box_bounds_3i.h"
#include "../../util/math/conv.h"
#include "../../util/math/vector3d.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "../../util/thread/rw_lock.h"
#include "../variable_lod/voxel_lod_terrain.h"
#include "../volume/voxel_volume.h"
#include "turned_box_move.h"
#include "voxel_terrain.h"
#include <cmath>
#include <limits>
#include <utility>

namespace zylann::voxel {

// What moves need to know about a terrain. It is the same for all boxes, so it is only looked up once per call.
struct BoxMoverTerrain {
	const VoxelData &voxels;
	const Transform3D to_world;
	const Transform3D to_local;
	// Null if the mesher is another one
	const VoxelMesherBlocky *mesher_blocky;
	const bool has_cubes;

	BoxMoverTerrain(const VoxelData &p_voxels, const Transform3D &p_to_world, const VoxelMesher &p_mesher) :
			voxels(p_voxels),
			to_world(p_to_world),
			to_local(p_to_world.affine_inverse()),
			mesher_blocky(Object::cast_to<VoxelMesherBlocky>(&p_mesher)),
			has_cubes(mesher_blocky == nullptr && Object::cast_to<VoxelMesherCubes>(&p_mesher) != nullptr) {}
};

namespace {

// Memory used by a call, reused by the next calls of the same thread so they don't allocate.
struct Buffers {
	StdVector<uint32_t> voxels;
	StdVector<AABB> potential_boxes;
	// Voxel of each potential box. Only filled if asked for.
	StdVector<Vector3i> potential_box_voxels;
	StdVector<AABB> colliding_boxes;
	// Only used by `move_box_against`
	StdVector<unsigned int> near_nodes;
	StdVector<TurnedBoxFrame> frames;
	StdVector<TurnedBoxObstacle> obstacles;
};

Buffers &get_tls_buffers() {
	static thread_local Buffers tls_buffers;
	return tls_buffers;
}

// Takes the buffers of the current thread and gives them back at the end. Reading voxels can run a generator, and if it
// is a script that uses a box mover too, that nested call must not touch the buffers in use. It gets empty ones.
class ScopedBuffers {
public:
	ScopedBuffers() : buffers(std::move(get_tls_buffers())) {
		buffers.potential_boxes.clear();
		buffers.potential_box_voxels.clear();
		buffers.colliding_boxes.clear();
		buffers.near_nodes.clear();
		buffers.frames.clear();
		buffers.obstacles.clear();
	}

	~ScopedBuffers() {
		free_if_large(buffers.potential_boxes);
		free_if_large(buffers.potential_box_voxels);
		free_if_large(buffers.colliding_boxes);
		free_if_large(buffers.obstacles);
		get_tls_buffers() = std::move(buffers);
	}

	ScopedBuffers(const ScopedBuffers &) = delete;
	ScopedBuffers &operator=(const ScopedBuffers &) = delete;

	Buffers buffers;

private:
	// Only extreme moves need that many. Their memory is not kept.
	static constexpr size_t MAX_KEPT_BOXES = 65536;

	template <typename T>
	static void free_if_large(StdVector<T> &items) {
		if (items.capacity() > MAX_KEPT_BOXES) {
			items = StdVector<T>();
		}
	}
};

AABB expand_with_vector(AABB box, Vector3 v) {
	if (v.x > 0) {
		box.size.x += v.x;
	} else if (v.x < 0) {
		box.position.x += v.x;
		box.size.x -= v.x;
	}

	if (v.y > 0) {
		box.size.y += v.y;
	} else if (v.y < 0) {
		box.position.y += v.y;
		box.size.y -= v.y;
	}

	if (v.z > 0) {
		box.size.z += v.z;
	} else if (v.z < 0) {
		box.position.z += v.z;
		box.size.z -= v.z;
	}

	return box;
}

template <typename TVector>
inline Vector3d to_vector3d(const TVector v) {
	return Vector3d(v.x, v.y, v.z);
}

AABB grow(const AABB &box, const Vector3 v) {
	return AABB(box.position - v, box.size + v * 2);
}

// Smallest distance to keep between a box and what is in its way, in voxels.
constexpr real_t MIN_MARGIN = 0.001;

// Allows for rounding when a step is exactly as high as the maximum
constexpr real_t STEP_HEIGHT_TOLERANCE = 0.00001;

// Going over a step must get at least this much farther than sliding, so rounding alone doesn't decide.
// The smallest useful climb gets 1.5 margins closer along an axis that has 5% of the motion, which is 0.000075.
constexpr real_t MIN_CLIMB_PROGRESS = 0.00001;

// Higher steps are not climbed, so an infinite height does not search the whole world
constexpr real_t MAX_STEP_HEIGHT = 1024;

// Far from the origin, positions can't be as close to each other as the smallest margin. When the caller adds the
// motion to the position, it is rounded to the nearest one, by up to half the distance between two of them. The margin
// follows that distance, so rounding can't put a box into its obstacle. Half a margin is still a bit more than the
// rounding. With 32-bit positions this matters from 16384 units away.
Vector3 get_margin(const Vector3 pos_world, const Basis &to_local) {
	// Further away than this (2 million units) there is not much precision left, and margins would become huge
	static constexpr real_t MAX_MARGIN = 0.25;

	// The distance between two positions is at most `p * epsilon`. Usually that is enough to know that the margin is
	// the smallest one, without calculating the exact distance, which is slow.
	const Vector3 max_step = pos_world.abs() * (real_t(1.02) * std::numeric_limits<real_t>::epsilon());
	bool is_small = true;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		// Not true with NaN
		is_small = is_small && to_local.rows[axis].abs().dot(max_step) <= MIN_MARGIN;
	}
	if (is_small) {
		return Vector3(MIN_MARGIN, MIN_MARGIN, MIN_MARGIN);
	}

	Vector3 step;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const real_t p = Math::abs(pos_world[axis]);
		step[axis] = 1.02 * (std::nextafter(p, std::numeric_limits<real_t>::max()) - p);
	}

	Vector3 margin;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const Vector3 row = to_local.rows[axis];
		const real_t local_step = Math::abs(row.x) * step.x + Math::abs(row.y) * step.y + Math::abs(row.z) * step.z;
		margin[axis] = math::clamp(local_step, MIN_MARGIN, MAX_MARGIN);
	}
	return margin;
}

// Free space on both sides of a box along an axis
struct Gaps {
	// Towards negative coordinates
	real_t before = std::numeric_limits<real_t>::max();
	// Towards positive coordinates
	real_t after = std::numeric_limits<real_t>::max();
};

inline bool overlaps_on_axis(const AABB &a, const AABB &b, const unsigned int axis) {
	return a.position[axis] < b.position[axis] + b.size[axis] && b.position[axis] < a.position[axis] + a.size[axis];
}

// Obstacles that already overlap the box are ignored, so it can get out of them.
Gaps get_gaps(const AABB &box, Span<const AABB> obstacles, const unsigned int axis) {
	const unsigned int axis_j = (axis + 1) % 3;
	const unsigned int axis_k = (axis + 2) % 3;
	const real_t box_begin = box.position[axis];
	const real_t box_end = box_begin + box.size[axis];

	Gaps gaps;
	for (const AABB &obstacle : obstacles) {
		if (!overlaps_on_axis(box, obstacle, axis_j) || !overlaps_on_axis(box, obstacle, axis_k)) {
			continue;
		}
		const real_t obstacle_begin = obstacle.position[axis];
		const real_t obstacle_end = obstacle_begin + obstacle.size[axis];
		if (obstacle_end <= box_begin) {
			gaps.before = math::min(gaps.before, box_begin - obstacle_end);
		} else if (obstacle_begin >= box_end) {
			gaps.after = math::min(gaps.after, obstacle_begin - box_end);
		}
	}
	return gaps;
}

// Gets how far to go away from an obstacle closer than the margin. If there is no room for the margin on both sides,
// goes to the middle.
inline real_t get_separation(const real_t near_gap, const real_t far_gap, const real_t margin) {
	return math::clamp<real_t>((far_gap - near_gap) * 0.5, 0, margin - near_gap);
}

// Gets how much a box can move along an axis, up to a margin before the first obstacle. If the box is already closer,
// the result goes away from it.
real_t slide_on_axis(
		const AABB &box,
		const real_t motion,
		Span<const AABB> obstacles,
		const unsigned int axis,
		const real_t margin,
		bool &out_blocked
) {
	out_blocked = false;
	if (motion == 0) {
		return motion;
	}
	const Gaps gaps = get_gaps(box, obstacles, axis);
	const real_t front_gap = motion > 0 ? gaps.after : gaps.before;
	real_t distance = front_gap - margin;
	if (!(distance < Math::abs(motion))) {
		return motion;
	}
	out_blocked = true;
	if (distance < 0) {
		distance = -get_separation(front_gap, motion > 0 ? gaps.before : gaps.after, margin);
	}
	return motion > 0 ? distance : -distance;
}

bool intersects(Span<const AABB> aabbs, const AABB &box) {
	for (unsigned int i = 0; i < aabbs.size(); ++i) {
		if (aabbs[i].intersects(box)) {
			return true;
		}
	}
	return false;
}

// Axes are moved one after the other, so a box can end closer than the margin to something it passed along another
// axis. Gets a motion that keeps the margin there too. Axes that don't move stay as they are: rounding does not change
// them.
Vector3 keep_margin(const AABB &box, Vector3 motion, Span<const AABB> obstacles, const Vector3 margin) {
	for (const unsigned int axis : { Vector3::AXIS_Y, Vector3::AXIS_X, Vector3::AXIS_Z }) {
		if (motion[axis] == 0) {
			continue;
		}
		const Gaps gaps = get_gaps(AABB(box.position + motion, box.size), obstacles, axis);
		const real_t near_gap = math::min(gaps.before, gaps.after);
		if (near_gap >= margin[axis]) {
			continue;
		}
		real_t shift = get_separation(near_gap, math::max(gaps.before, gaps.after), margin[axis]);
		if (gaps.after < gaps.before) {
			shift = -shift;
		}
		if ((shift < 0) != (motion[axis] < 0)) {
			// Going back, but not further than where the box comes from
			shift = math::clamp(shift, -Math::abs(motion[axis]), Math::abs(motion[axis]));
		}
		motion[axis] += shift;
	}
	return motion;
}

struct SlideResult {
	Vector3 motion;
	// Tells if there is something in the way along each axis
	bool blocked[Vector3iUtil::AXIS_COUNT] = { false, false, false };
};

// Gets the transformed vector for moving a box and slide.
// This algorithm is free from tunnelling for axis-aligned movement,
// except in some high-speed diagonal cases or huge size differences:
// For example, if a box is fast enough to have a diagonal motion jumping from A to B,
// it will pass through C if that other box is the only other one:
//
//  o---o
//  | A |
//  o---o
//          o---o
//          | C |
//          o---o
//                  o---o
//                  | B |
//                  o---o
//
// TODO one way to fix this would be to try a "hot side" projection instead
//
SlideResult slide(
		AABB box,
		const Vector3 motion,
		Span<const AABB> environment_boxes,
		const Vector3 margin,
		StdVector<AABB> &colliding_boxes
) {
	// The bounding box is expanded to include it's estimated version at next update.
	// This also makes the algorithm tunnelling-free.
	// Obstacles up to two margins away can matter: one to keep in front, and one behind when going back.
	const AABB expanded_box = grow(expand_with_vector(box, motion), margin * 2);

	colliding_boxes.clear();
	for (size_t i = 0; i < environment_boxes.size(); ++i) {
		const AABB &other = environment_boxes[i];
		if (expanded_box.intersects(other)) {
			colliding_boxes.push_back(other);
		}
	}

	SlideResult result;
	result.motion = motion;

	if (colliding_boxes.size() == 0) {
		return result;
	}

	const Span<const AABB> obstacles = to_span(colliding_boxes);
	const AABB initial_box = box;

	for (const unsigned int axis : { Vector3::AXIS_Y, Vector3::AXIS_X, Vector3::AXIS_Z }) {
		result.motion[axis] = slide_on_axis(box, motion[axis], obstacles, axis, margin[axis], result.blocked[axis]);
		box.position[axis] += result.motion[axis];
	}

	// Usually nothing is closer than the margin. Slightly less, because of things exactly at the margin, like the
	// ground.
	if (intersects(obstacles, grow(box, margin * 0.999))) {
		result.motion = keep_margin(initial_box, result.motion, obstacles, margin);
	}
	return result;
}

inline Vector2 get_xz(Vector3 v) {
	return Vector2(v.x, v.z);
}

// If a step is in the way of a box, gets a motion that goes over it. Returns false if there is none that gets farther
// than sliding.
// Nothing is remembered between calls. Rules are about directions and distances, never about how much the box moves in
// one call, so results don't depend on speed or on how often this is called.
bool try_climb_step(
		const AABB &box,
		const Vector3 motion,
		const SlideResult &slided,
		Span<const AABB> obstacles,
		const Vector3 margin,
		const real_t max_step_height,
		const bool falling_enabled,
		StdVector<AABB> &colliding_boxes,
		Vector3 &out_motion,
		real_t &out_climbed_height
) {
	if (!slided.blocked[Vector3::AXIS_X] && !slided.blocked[Vector3::AXIS_Z]) {
		return false;
	}

	const real_t horizontal_length = get_xz(motion).length();
	// In a tilted terrain, rounding gives vertical motions a tiny horizontal part. A box that only stands or falls next
	// to a step must not climb it. The other limit is for motions too small to calculate a direction from.
	if (horizontal_length <= math::max<real_t>(Math::abs(motion.y) * 0.000001, 1.0e-15)) {
		return false;
	}

	// An axis with less than this part of the motion does not count, so brushing along a wall doesn't climb it
	const real_t min_axis_motion = 0.05 * horizontal_length;
	const bool climb_x = slided.blocked[Vector3::AXIS_X] && Math::abs(motion.x) >= min_axis_motion;
	const bool climb_z = slided.blocked[Vector3::AXIS_Z] && Math::abs(motion.z) >= min_axis_motion;
	if (!climb_x && !climb_z) {
		return false;
	}

	const Gaps vertical_gaps = get_gaps(box, obstacles, Vector3::AXIS_Y);

	// In a rotated terrain, horizontal motions can have a tiny vertical part because of rounding
	const bool vertical = Math::abs(motion.y) > 0.000001 * horizontal_length;
	bool falling = false;
	if (vertical) {
		if (motion.y > 0) {
			return false;
		}
		if (vertical_gaps.before > margin.y * 2) {
			if (!falling_enabled) {
				return false;
			}
			falling = true;
		}
	}

	const real_t start_y = box.position.y;
	// Height at which the box is blocked
	const real_t base_y = falling ? start_y + slided.motion.y : start_y;
	const real_t base_end_y = base_y + box.size.y;

	real_t max_top = base_y + max_step_height + STEP_HEIGHT_TOLERANCE;
	if (falling) {
		// Never go higher than where the fall began
		max_top = math::min(max_top, start_y);
	}

	const Vector2 direction = get_xz(motion) / horizontal_length;
	real_t best_progress = get_xz(slided.motion).dot(direction);
	bool found = false;

	// Where the box is when moving along each axis
	AABB box_on_axis[Vector3iUtil::AXIS_COUNT] = { box, box, box };
	box_on_axis[Vector3::AXIS_X].position.y = base_y;
	box_on_axis[Vector3::AXIS_Z].position.y = base_y;
	box_on_axis[Vector3::AXIS_Z].position.x += slided.motion.x;

	// Try the tops of boxes in the way, from low to high
	real_t previous_top = base_y;
	while (true) {
		real_t top = std::numeric_limits<real_t>::max();
		// The motion can be too short to reach the edge of the step. In that case it has to be longer along one axis.
		real_t extension = 0;
		unsigned int extension_axis = Vector3::AXIS_X;

		for (const AABB &obstacle : obstacles) {
			const real_t obstacle_top = obstacle.position.y + obstacle.size.y;
			if (obstacle_top <= previous_top || obstacle_top > max_top || obstacle_top > top ||
				obstacle.position.y >= base_end_y) {
				continue;
			}
			for (const unsigned int axis : { Vector3::AXIS_X, Vector3::AXIS_Z }) {
				if (!(axis == Vector3::AXIS_X ? climb_x : climb_z)) {
					continue;
				}
				const AABB &moved_box = box_on_axis[axis];
				if (!overlaps_on_axis(moved_box, obstacle, Vector3::AXIS_X + Vector3::AXIS_Z - axis)) {
					continue;
				}
				const real_t gap = motion[axis] > 0
						? obstacle.position[axis] - (moved_box.position[axis] + moved_box.size[axis])
						: moved_box.position[axis] - (obstacle.position[axis] + obstacle.size[axis]);
				const real_t distance = Math::abs(motion[axis]);
				if (gap < 0 || gap - margin[axis] >= distance) {
					continue;
				}
				const real_t axis_extension = math::max<real_t>(gap + margin[axis] * 0.5 - distance, 0);
				if (obstacle_top < top || axis_extension < extension) {
					top = obstacle_top;
					extension = axis_extension;
					extension_axis = axis;
				}
			}
		}

		if (top > max_top) {
			break;
		}
		previous_top = top;

		// Lift the box, or let it fall less far. A margin has to remain above it, which is included in its size.
		AABB lifted_box = box;
		lifted_box.position.y = top + margin.y;
		lifted_box.size.y += margin.y;
		if (falling) {
			lifted_box.position.y = math::min(lifted_box.position.y, start_y);
		}
		const real_t lift = lifted_box.position.y - start_y;
		if (lift > 0 && lift + margin.y > vertical_gaps.after) {
			// No room above. Higher steps don't fit either.
			break;
		}

		Vector3 lifted_motion(motion.x, 0, motion.z);
		lifted_motion[extension_axis] += motion[extension_axis] > 0 ? extension : -extension;
		lifted_motion = slide(lifted_box, lifted_motion, obstacles, margin, colliding_boxes).motion;

		if (get_xz(lifted_motion).dot(direction) <= best_progress + MIN_CLIMB_PROGRESS) {
			continue;
		}

		// Lower it onto the ground, or to the height it had
		lifted_box.position += lifted_motion;
		lifted_box.size.y = box.size.y;
		bool grounded;
		const real_t lowering = slide_on_axis(
				lifted_box, base_y - lifted_box.position.y, obstacles, Vector3::AXIS_Y, margin.y, grounded
		);
		lifted_motion.y = lift + lowering;
		if (falling) {
			lifted_motion.y = math::min<real_t>(lifted_motion.y, 0);
		}

		// It can come down right beside something it went over
		const AABB lowered_box(box.position + Vector3(0, lifted_motion.y, 0), box.size);
		const Vector3 horizontal_motion =
				keep_margin(lowered_box, Vector3(lifted_motion.x, 0, lifted_motion.z), obstacles, margin);
		const real_t progress = get_xz(horizontal_motion).dot(direction);
		if (progress <= best_progress + MIN_CLIMB_PROGRESS) {
			continue;
		}

		best_progress = progress;
		out_motion = Vector3(horizontal_motion.x, lifted_motion.y, horizontal_motion.z);
		out_climbed_height = math::max<real_t>(start_y + lifted_motion.y - base_y, 0);
		found = true;
	}

	return found;
}

// Part of the margin that is ignored when comparing positions, because of rounding
constexpr real_t ROUNDING_TOLERANCE = 0.01;

// Gets the sides on which a motion was shortened, as flags of `VoxelBoxMoveResult::Side`
uint8_t get_blocked_sides(const Vector3 asked_motion, const Vector3 motion) {
	// In a rotated terrain, rounding gives motions a tiny part along the other axes. It says nothing about where the
	// box was meant to go.
	const real_t min_motion = 0.000001 * asked_motion.length();
	unsigned int sides = 0;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const real_t asked = asked_motion[axis];
		if (asked < -min_motion && motion[axis] > asked) {
			sides |= 1u << (2 * axis);
		} else if (asked > min_motion && motion[axis] < asked) {
			sides |= 2u << (2 * axis);
		}
	}
	return static_cast<uint8_t>(sides);
}

// Tells if the box moved up on its own, so what is below doesn't carry it even if it is still close.
// Does not include going back up to the margin when the motion goes down.
bool is_rising(const Vector3 asked_motion, const Vector3 motion, const Vector3 margin) {
	// The first limit is for rotated terrains, where rounding can give horizontal motions a tiny vertical part
	if (!(asked_motion.y > 0.000001 * get_xz(asked_motion).length())) {
		return false;
	}
	// Under a ceiling that is right above, the box does not really move
	return motion.y >= asked_motion.y || motion.y > margin.y * ROUNDING_TOLERANCE;
}

struct Ground {
	unsigned int box_index;
	Vector3 position;
};

// Finds the collision box that carries a box: up to two margins below it, and nearest to the middle of its bottom.
// If several are at the same distance, takes the one of the voxel with the smallest Z, then X, then Y.
bool find_ground(
		const AABB &box,
		Span<const AABB> obstacles,
		Span<const Vector3i> obstacle_voxels,
		const Vector3 margin,
		Ground &out_ground
) {
	const Vector3 middle(box.position.x + box.size.x * 0.5, box.position.y, box.position.z + box.size.z * 0.5);
	const real_t min_gap = -margin.y * ROUNDING_TOLERANCE;
	const real_t max_gap = margin.y * (2 + ROUNDING_TOLERANCE);

	const auto is_carrying = [&box, min_gap, max_gap](const AABB &obstacle) {
		const real_t gap = box.position.y - (obstacle.position.y + obstacle.size.y);
		return gap >= min_gap && gap <= max_gap && overlaps_on_axis(box, obstacle, Vector3::AXIS_X) &&
				overlaps_on_axis(box, obstacle, Vector3::AXIS_Z);
	};
	const auto get_nearest_position = [&middle](const AABB &obstacle) {
		return Vector3(
				math::clamp(middle.x, obstacle.position.x, obstacle.position.x + obstacle.size.x),
				obstacle.position.y + obstacle.size.y,
				math::clamp(middle.z, obstacle.position.z, obstacle.position.z + obstacle.size.z)
		);
	};

	real_t min_distance = std::numeric_limits<real_t>::max();
	for (const AABB &obstacle : obstacles) {
		if (is_carrying(obstacle)) {
			min_distance = math::min(min_distance, get_xz(get_nearest_position(obstacle) - middle).length());
		}
	}
	if (min_distance == std::numeric_limits<real_t>::max()) {
		return false;
	}

	// Rounding must not decide between boxes at the same distance
	const real_t max_distance = min_distance + math::max(margin.x, margin.z) * ROUNDING_TOLERANCE;
	bool found = false;
	for (unsigned int i = 0; i < obstacles.size(); ++i) {
		const AABB &obstacle = obstacles[i];
		if (!is_carrying(obstacle)) {
			continue;
		}
		const Vector3 position = get_nearest_position(obstacle);
		if (get_xz(position - middle).length() > max_distance) {
			continue;
		}
		if (found) {
			const Vector3i a = obstacle_voxels[i];
			const Vector3i b = obstacle_voxels[out_ground.box_index];
			const bool is_first = a.z != b.z ? a.z < b.z : (a.x != b.x ? a.x < b.x : a.y < b.y);
			if (!is_first) {
				continue;
			}
		}
		out_ground.box_index = i;
		out_ground.position = position;
		found = true;
	}
	return found;
}

// Gets the end of the range of voxels starting at `pos` that can be read under one lock along an axis
int get_read_end(const int pos, const int end, const int block_size) {
	// The end does not always fit in 32 bits
	const int64_t max_end =
			(static_cast<int64_t>(math::floordiv(pos, block_size)) + VoxelData::MAX_READ_BOX_SIZE_IN_BLOCKS) *
			block_size;
	return static_cast<int>(math::min(max_end, static_cast<int64_t>(end)));
}

int get_limited_end(const int pos, const int end, const uint64_t max_size) {
	return static_cast<int>(
			math::min(static_cast<int64_t>(pos) + static_cast<int64_t>(max_size), static_cast<int64_t>(end))
	);
}

// Reads all voxels of the box, then calls `action(pos, value)` for each of them, in ZYX order: results of `get_motion`
// can depend on the order of boxes, because of the margin.
// `buffer` must have room for them. Returns false if some voxels within the bounds are not loaded.
template <typename F>
bool for_each_voxel_in_batch(
		const VoxelData &voxels,
		const BoxBounds3i box,
		const unsigned int channel,
		Span<uint32_t> buffer,
		const RWLock *action_lock,
		F action
) {
	const int block_size = voxels.get_block_size();
	const Vector3i size = box.get_size();

	// Usually there is only one part
	size_t part_begin = 0;
	bool all_loaded = true;
	for (int y0 = box.min_pos.y; y0 < box.max_pos.y;) {
		const int y1 = get_read_end(y0, box.max_pos.y, block_size);
		for (int x0 = box.min_pos.x; x0 < box.max_pos.x;) {
			const int x1 = get_read_end(x0, box.max_pos.x, block_size);
			const Box3i part(x0, y0, box.min_pos.z, x1 - x0, y1 - y0, size.z);
			const size_t part_volume = Vector3iUtil::get_volume_u64(part.size);
			if (!voxels.get_voxels_in_box(part, channel, 0, buffer.sub(part_begin, part_volume))) {
				// Without streaming, this also happens outside of the bounds, where there is nothing to load
				all_loaded = all_loaded && part.clipped(voxels.get_bounds()).is_empty();
			}
			part_begin += part_volume;
			x0 = x1;
		}
		y0 = y1;
	}

	// Locks of voxels are released before this one is taken
	if (action_lock != nullptr) {
		action_lock->read_lock();
	}

	Vector3i pos;
	for (pos.z = box.min_pos.z; pos.z < box.max_pos.z; ++pos.z) {
		for (int y0 = box.min_pos.y; y0 < box.max_pos.y;) {
			const int y1 = get_read_end(y0, box.max_pos.y, block_size);
			const size_t row_begin = static_cast<size_t>(size.z) * size.x * (y0 - box.min_pos.y);

			for (pos.y = y0; pos.y < y1; ++pos.y) {
				for (int x0 = box.min_pos.x; x0 < box.max_pos.x;) {
					const int x1 = get_read_end(x0, box.max_pos.x, block_size);
					size_t i = row_begin + static_cast<size_t>(size.z) * (y1 - y0) * (x0 - box.min_pos.x) +
							Vector3iUtil::get_zxy_index(0, pos.y - y0, pos.z - box.min_pos.z, x1 - x0, y1 - y0);

					for (pos.x = x0; pos.x < x1; ++pos.x) {
						action(pos, buffer[i]);
						i += y1 - y0;
					}
					x0 = x1;
				}
			}
			y0 = y1;
		}
	}

	if (action_lock != nullptr) {
		action_lock->read_unlock();
	}
	return all_loaded;
}

// Same as above for a box of any size, reading as much as possible at once. Boxes that fit in `MAX_BATCH_VOLUME` and
// don't touch more blocks than can be read at once are read under a single lock.
template <typename F>
bool for_each_voxel(
		const VoxelData &voxels,
		const BoxBounds3i box,
		const unsigned int channel,
		StdVector<uint32_t> &buffer,
		const RWLock *action_lock,
		F action
) {
	if (box.is_empty()) {
		return true;
	}

	static constexpr uint64_t MAX_BATCH_VOLUME = 64 * 64 * 64;

	// Sizes don't always fit in 32 bits
	const uint64_t size_x = static_cast<int64_t>(box.max_pos.x) - static_cast<int64_t>(box.min_pos.x);
	const uint64_t size_y = static_cast<int64_t>(box.max_pos.y) - static_cast<int64_t>(box.min_pos.y);
	const uint64_t area = size_x * size_y;

	// To keep the order, a batch can only have several layers if they are whole, and only several rows if they are
	// whole
	const uint64_t max_batch_size_z = math::max<uint64_t>(MAX_BATCH_VOLUME / area, 1);
	const uint64_t max_batch_size_y =
			area <= MAX_BATCH_VOLUME ? size_y : math::max<uint64_t>(MAX_BATCH_VOLUME / size_x, 1);
	const uint64_t max_batch_size_x = math::min(size_x, MAX_BATCH_VOLUME);

	const int block_size = voxels.get_block_size();

	bool all_loaded = true;
	BoxBounds3i batch;
	for (int z = box.min_pos.z; z < box.max_pos.z; z = batch.max_pos.z) {
		batch.min_pos.z = z;
		batch.max_pos.z = get_limited_end(z, get_read_end(z, box.max_pos.z, block_size), max_batch_size_z);

		for (int y = box.min_pos.y; y < box.max_pos.y; y = batch.max_pos.y) {
			batch.min_pos.y = y;
			batch.max_pos.y = get_limited_end(y, box.max_pos.y, max_batch_size_y);

			for (int x = box.min_pos.x; x < box.max_pos.x; x = batch.max_pos.x) {
				batch.min_pos.x = x;
				batch.max_pos.x = get_limited_end(x, box.max_pos.x, max_batch_size_x);

				const size_t volume = Vector3iUtil::get_volume_u64(batch.get_size());
				if (buffer.size() < volume) {
					buffer.resize(volume);
				}
				const bool batch_loaded = for_each_voxel_in_batch(
						voxels, batch, channel, to_span(buffer).sub(0, volume), action_lock, action
				);
				all_loaded = all_loaded && batch_loaded;
			}
		}
	}
	return all_loaded;
}

BoxBounds3i clip_to_bounds(BoxBounds3i box, const VoxelData &voxels) {
	const BoxBounds3i bounds(voxels.get_bounds());
	box.min_pos = math::max(box.min_pos, bounds.min_pos);
	box.max_pos = math::min(box.max_pos, bounds.max_pos);
	return box;
}

bool collect_boxes_blocky(
		const VoxelData &voxels,
		const VoxelMesherBlocky &mesher,
		BoxBounds3i box,
		const Vector3i origin,
		const uint32_t collision_mask,
		const bool with_box_voxels,
		Buffers &buffers
) {
	Ref<VoxelBlockyLibraryBase> library_ref = mesher.get_library();
	ERR_FAIL_COND_V_MSG(library_ref.is_null(), false, "VoxelMesherBlocky has no library assigned");

	const blocky::BakedLibrary &baked_data = library_ref->get_baked_data();
	const RWLock &baked_data_lock = library_ref->get_baked_data_rw_lock();

	// Voxels outside of the bounds have the value 0. That is usually air, but its model can have collision boxes too.
	const BoxBounds3i clipped_box = clip_to_bounds(box, voxels);
	if (clipped_box.min_pos != box.min_pos || clipped_box.max_pos != box.max_pos) {
		RWLockRead rlock(baked_data_lock);
		const bool can_collide_outside = baked_data.has_model(0) &&
				(baked_data.models[0].box_collision_mask & collision_mask) != 0 &&
				baked_data.models[0].box_collision_aabbs.size() > 0;
		if (!can_collide_outside) {
			box = clipped_box;
		}
	}

	StdVector<AABB> &potential_boxes = buffers.potential_boxes;
	StdVector<Vector3i> *box_voxels = with_box_voxels ? &buffers.potential_box_voxels : nullptr;

	// Most voxels are air, so remember that it has no boxes instead of looking at its model each time
	uint32_t id_without_boxes = std::numeric_limits<uint32_t>::max();

	const auto add_boxes = [&baked_data, &potential_boxes, box_voxels, &id_without_boxes, origin, collision_mask](
								   const Vector3i pos, const uint32_t type_id
						   ) {
		if (!baked_data.has_model(type_id)) {
			return;
		}
		const blocky::BakedModel &model = baked_data.models[type_id];

		if ((model.box_collision_mask & collision_mask) == 0 || model.box_collision_aabbs.size() == 0) {
			id_without_boxes = type_id;
			return;
		}

		for (const AABB &aabb : model.box_collision_aabbs) {
			AABB world_box = aabb;
			world_box.position += pos - origin;
			potential_boxes.push_back(world_box);
			if (box_voxels != nullptr) {
				box_voxels->push_back(pos);
			}
		}
	};

	// This runs for each voxel, so it captures as little as possible. It is faster than doing everything in one lambda.
	return for_each_voxel(
			voxels,
			box,
			VoxelBuffer::CHANNEL_TYPE,
			buffers.voxels,
			&baked_data_lock,
			[&add_boxes, &id_without_boxes](const Vector3i pos, const uint32_t type_id) {
				if (type_id != id_without_boxes) {
					add_boxes(pos, type_id);
				}
			}
	);
}

bool collect_boxes_cubes(
		const VoxelData &voxels,
		const BoxBounds3i box,
		const Vector3i origin,
		const bool with_box_voxels,
		Buffers &buffers
) {
	StdVector<AABB> &potential_boxes = buffers.potential_boxes;
	StdVector<Vector3i> *box_voxels = with_box_voxels ? &buffers.potential_box_voxels : nullptr;

	return for_each_voxel(
			voxels,
			// Voxels outside of the bounds have the value 0, which is air
			clip_to_bounds(box, voxels),
			VoxelBuffer::CHANNEL_COLOR,
			buffers.voxels,
			nullptr,
			[&potential_boxes, box_voxels, origin](const Vector3i pos, const uint32_t color_data) {
				if (color_data != 0) {
					potential_boxes.push_back(AABB(pos - origin, Vector3(1, 1, 1)));
					if (box_voxels != nullptr) {
						box_voxels->push_back(pos);
					}
				}
			}
	);
}

// Faster than `Math::floor`, for values that fit in 32 bits
inline int floor_to_int32(const double x) {
	const int i = static_cast<int>(x);
	return i > x ? i - 1 : i;
}

inline int ceil_to_int32(const double x) {
	const int i = static_cast<int>(x);
	return i < x && i != std::numeric_limits<int>::max() ? i + 1 : i;
}

// Works with any numbers, unlike boxes of integers. Returns false if one of them is not finite.
bool is_outside_of_bounds(const Vector3d min_pos, const Vector3d max_pos, const VoxelData &voxels) {
	const BoxBounds3i bounds(voxels.get_bounds());
	bool outside = false;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		if (!Math::is_finite(min_pos[axis]) || !Math::is_finite(max_pos[axis])) {
			return false;
		}
		outside = outside || min_pos[axis] >= bounds.max_pos[axis] || max_pos[axis] <= bounds.min_pos[axis];
	}
	return outside;
}

// `query_box` and the resulting boxes are relative to `origin`. Voxels of the boxes are not.
// Returns true if all voxels of the area are loaded, and false if they are not, or if they can't be searched. Outside
// of the bounds, there is nothing to load.
bool collect_boxes(
		const BoxMoverTerrain &terrain,
		const AABB query_box,
		const Vector3i origin,
		const uint32_t collision_nask,
		const bool with_box_voxels,
		Buffers &buffers
) {
	ZN_PROFILE_SCOPE();

	const VoxelData &voxels = terrain.voxels;

	// With 64 bits, adding the origin does not round to other voxels
	const Vector3d minf = to_vector3d(query_box.position) + to_vector3d(origin);
	const Vector3d maxf = minf + to_vector3d(query_box.size);
	BoxBounds3i box;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		if (!math::fits_in_int32(minf[axis]) || !math::fits_in_int32(maxf[axis])) {
			// Too far away or infinite. Searching every voxel up to the limits of integers would take forever.
			return is_outside_of_bounds(minf, maxf, voxels);
		}
		box.min_pos[axis] = floor_to_int32(minf[axis]);
		box.max_pos[axis] = ceil_to_int32(maxf[axis]);
	}

	if (terrain.mesher_blocky != nullptr) {
		return collect_boxes_blocky(
				voxels, *terrain.mesher_blocky, box, origin, collision_nask, with_box_voxels, buffers
		);
	}
	if (terrain.has_cubes) {
		return collect_boxes_cubes(voxels, box, origin, with_box_voxels, buffers);
	}
	return false;
}

// Transforms a position to the space of the terrain, and splits it into a voxel and a position relative to it.
Vector3 to_local_relative(
		const Vector3 pos_world,
		const Vector3 terrain_origin,
		const Basis &to_local,
		Vector3i &out_origin
) {
	// 64 bits, because the result has to be as precise as the position
	const Vector3d d = to_vector3d(pos_world) - to_vector3d(terrain_origin);
	Vector3 relative;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const double p = math::dot(to_vector3d(to_local.rows[axis]), d);
		// Nothing is found when too far away, infinite or NaN. Voxels are always closer than the maximum, so
		// differences to the origin fit in integers.
		if (Math::abs(p) < constants::MAX_VOLUME_EXTENT) {
			out_origin[axis] = floor_to_int32(p);
		} else {
			out_origin[axis] = 0;
		}
		relative[axis] = p - out_origin[axis];
	}
	return relative;
}

// Opposite of `to_local_relative`
Vector3 to_world_position(const Vector3 relative, const Vector3i origin, const Transform3D &to_world) {
	const Vector3d local = to_vector3d(origin) + to_vector3d(relative);
	Vector3 pos_world;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		pos_world[axis] =
				static_cast<double>(to_world.origin[axis]) + math::dot(to_vector3d(to_world.basis.rows[axis]), local);
	}
	return pos_world;
}

} // namespace

Vector3 VoxelBoxMover::get_motion(
		const Vector3 pos_world,
		const Vector3 motion_world,
		const AABB aabb_world,
		const VoxelData &terrain_data,
		const Transform3D &terrain_transform,
		const VoxelMesher &mesher
) {
	const BoxMoverTerrain terrain(terrain_data, terrain_transform, mesher);
	const BoxMoveInfo info = calculate_move(pos_world, motion_world, aabb_world, terrain, false);
	_has_stepped_up = info.stepped_up;
	return info.motion;
}

BoxMoveInfo VoxelBoxMover::move_box(
		const Vector3 pos_world,
		const Vector3 motion_world,
		const AABB aabb_world,
		const VoxelData &terrain_data,
		const Transform3D &terrain_transform,
		const VoxelMesher &mesher
) {
	const BoxMoverTerrain terrain(terrain_data, terrain_transform, mesher);
	const BoxMoveInfo info = calculate_move(pos_world, motion_world, aabb_world, terrain, true);
	_has_stepped_up = info.stepped_up;
	return info;
}

void VoxelBoxMover::move_boxes(
		const PackedVector3Array positions_world,
		const PackedVector3Array motions_world,
		const PackedVector3Array boxes_world,
		const VoxelData &terrain_data,
		const Transform3D &terrain_transform,
		const VoxelMesher &mesher,
		VoxelBoxMoveBatch &batch
) {
	ZN_PROFILE_SCOPE();

	_has_stepped_up = false;

	// Take the arrays out of the batch until they are complete. If a generator runs a script during a move, that script
	// can use the batch, and must not get arrays that still change. If there is an error, the batch stays empty.
	VoxelBoxMoveBatch::Arrays arrays;
	std::swap(arrays, batch.arrays);

	const Span<const Vector3> positions = to_span(positions_world);
	const Span<const Vector3> motions = to_span(motions_world);
	const Span<const Vector3> boxes = to_span(boxes_world);
	const size_t box_count = positions.size();

	if (motions.size() != box_count) {
		ZN_PRINT_ERROR(format("Can't move boxes: there are {} positions, but {} motions", box_count, motions.size()));
		return;
	}
	if (boxes.size() != 2 && boxes.size() != 2 * box_count) {
		ZN_PRINT_ERROR(
				format("Can't move boxes: expected 2 vectors for all boxes or 2 for each of the {} boxes, found {}",
					   box_count,
					   boxes.size())
		);
		return;
	}
	// 0 if all boxes are the same
	const size_t box_stride = boxes.size() == 2 ? 0 : 2;

	arrays.resize(box_count);

	// Getting these copies the arrays if a script still holds them
	Vector3 *out_motions = arrays.motions.ptrw();
	int32_t *out_flags = arrays.flags.ptrw();
	float *out_climbed_heights = arrays.climbed_heights.ptrw();
	int32_t *out_ground_voxels = arrays.ground_voxels.ptrw();
	Vector3 *out_ground_positions = arrays.ground_positions.ptrw();

	const BoxMoverTerrain terrain(terrain_data, terrain_transform, mesher);
	bool any_stepped_up = false;

	for (size_t i = 0; i < box_count; ++i) {
		const AABB box(boxes[i * box_stride], boxes[i * box_stride + 1]);

		// Each box locks the voxels it needs on its own. A lock for all of them would cover everything in between.
		const BoxMoveInfo info = calculate_move(positions[i], motions[i], box, terrain, true);

		int32_t flags = info.blocked_sides;
		if (info.on_ground) {
			flags |= VoxelBoxMoveBatch::FLAG_ON_GROUND;
		}
		if ((info.blocked_sides & VoxelBoxMoveResult::SIDE_POSITIVE_Y) != 0) {
			flags |= VoxelBoxMoveBatch::FLAG_ON_CEILING;
		}
		if (info.stepped_up) {
			flags |= VoxelBoxMoveBatch::FLAG_CLIMBED;
			any_stepped_up = true;
		}
		if (info.area_loaded) {
			flags |= VoxelBoxMoveBatch::FLAG_AREA_LOADED;
		}

		out_motions[i] = info.motion;
		out_flags[i] = flags;
		out_climbed_heights[i] = static_cast<float>(info.climbed_height);
		for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
			out_ground_voxels[i * 3 + axis] = info.ground_voxel[axis];
		}
		out_ground_positions[i] = info.ground_position;
	}

	std::swap(arrays, batch.arrays);
	_has_stepped_up = any_stepped_up;
}

BoxMoveInfo VoxelBoxMover::calculate_move(
		const Vector3 pos_world,
		const Vector3 motion_world,
		const AABB aabb_world,
		const BoxMoverTerrain &terrain,
		const bool with_details
) const {
	ZN_PROFILE_SCOPE();

	// Transform to local in case the volume is transformed
	const Transform3D &to_world = terrain.to_world;
	const Transform3D &to_local = terrain.to_local;

	const Vector3 input_motion = to_local.basis.xform(motion_world);
	const AABB aabb = Transform3D(to_local.basis, Vector3()).xform(aabb_world);

	// Positions are relative to the voxel the box is at. This way, calculations are as precise far away as they are
	// near the origin.
	Vector3i origin;
	const Vector3 pos = to_local_relative(pos_world, to_world.origin, to_local.basis, origin);
	const Vector3 margin = get_margin(pos_world, to_local.basis);

	const AABB box(aabb.position + pos, aabb.size);

	const real_t max_step_height = math::min<real_t>(_max_step_height, MAX_STEP_HEIGHT);
	const bool can_climb = _step_climbing_enabled && _max_step_height > 0;

	// Also gather boxes that are not touched, but closer than the margin
	AABB expanded_box = expand_with_vector(box, input_motion);
	if (can_climb) {
		// We'll have to gather a bit higher for ceilings in case we have to climb up steps, and a bit farther because
		// climbing can lengthen the motion
		expanded_box = grow(expanded_box, margin * 4);
		expanded_box.size.y += max_step_height;
	} else {
		expanded_box = grow(expanded_box, margin * 2);
		// The box can end up to a margin lower than its motion says, to go away from something above. What is two
		// margins below it there can be ground. Sliding ignores what is so far away.
		expanded_box.position.y -= margin.y * 2;
		expanded_box.size.y += margin.y * 2;
	}

	ScopedBuffers scoped_buffers;
	Buffers &buffers = scoped_buffers.buffers;
	const StdVector<AABB> &potential_boxes = buffers.potential_boxes;

	// Collect potential collisions with the terrain (broad phase)
	// TODO If motion is really big, we may want something more optimal or reject it
	BoxMoveInfo info;
	info.area_loaded = collect_boxes(terrain, expanded_box, origin, _collision_mask, with_details, buffers);

	const SlideResult slided = slide(box, input_motion, to_span(potential_boxes), margin, buffers.colliding_boxes);
	Vector3 final_motion = slided.motion;
	real_t climbed_height = 0;

	info.stepped_up = can_climb &&
			try_climb_step(box,
						   input_motion,
						   slided,
						   to_span(potential_boxes),
						   margin,
						   max_step_height,
						   _falling_step_climbing_enabled,
						   buffers.colliding_boxes,
						   final_motion,
						   climbed_height);

	// Switch back to world
	info.motion = to_world.basis.xform(final_motion);

	if (!with_details) {
		return info;
	}

	info.climbed_height = climbed_height * to_world.basis.get_column(Vector3::AXIS_Y).length();
	info.blocked_sides = get_blocked_sides(input_motion, final_motion);

	Ground ground;
	if (!is_rising(input_motion, final_motion, margin) &&
		find_ground(
				AABB(box.position + final_motion, box.size),
				to_span(potential_boxes),
				to_span(buffers.potential_box_voxels),
				margin,
				ground
		)) {
		info.on_ground = true;
		info.ground_voxel = buffers.potential_box_voxels[ground.box_index];
		info.ground_position = to_world_position(ground.position, origin, to_world);
	}
	return info;
}

namespace {

// A node that is near a box, with everything relative to the middle of the box
struct NearNode {
	TurnedBoxFrame frame;
	double scale;
	// If true, its axes are those of the world
	bool is_aligned;
};

// Returns false if the scale is not the same on all axes
bool get_box_axes(const Basis &basis, BoxAxes &out_axes, double &out_scale) {
	static constexpr double TOLERANCE = 0.001;

	const Vector3d x = to_vector3d(basis.get_column(Vector3::AXIS_X));
	const Vector3d y = to_vector3d(basis.get_column(Vector3::AXIS_Y));
	const Vector3d z = to_vector3d(basis.get_column(Vector3::AXIS_Z));
	const double length_x = math::length(x);
	const double length_y = math::length(y);
	const double length_z = math::length(z);
	const double scale = (length_x + length_y + length_z) / 3.0;
	// Not true with NaN
	if (!(scale > 0 && scale <= std::numeric_limits<double>::max() &&
		  Math::abs(length_x - scale) <= TOLERANCE * scale && Math::abs(length_y - scale) <= TOLERANCE * scale &&
		  Math::abs(length_z - scale) <= TOLERANCE * scale && Math::abs(math::dot(x, y)) <= TOLERANCE * scale * scale &&
		  Math::abs(math::dot(y, z)) <= TOLERANCE * scale * scale &&
		  Math::abs(math::dot(z, x)) <= TOLERANCE * scale * scale)) {
		return false;
	}

	// Transforms have 32 bits and can have rounding from many small rotations. Axes have to be exact.
	out_scale = scale;
	out_axes.x = x / length_x;
	const Vector3d axis_z = math::cross(out_axes.x, y);
	out_axes.z = axis_z / math::length(axis_z);
	out_axes.y = math::cross(out_axes.z, out_axes.x);
	if (math::dot(out_axes.z, z) < 0) {
		out_axes.z = -out_axes.z;
	}
	return true;
}

bool is_unturned(const Basis &basis) {
	const real_t scale = basis.rows[0][0];
	return scale > 0 && basis == Basis(Vector3(scale, 0, 0), Vector3(0, scale, 0), Vector3(0, 0, scale));
}

// A box of the world, relative to the middle of the moving box
struct Region {
	Vector3d center;
	Vector3d half_size;
};

Region get_region(const Vector3d min_pos, const Vector3d max_pos) {
	return { (min_pos + max_pos) * 0.5, (max_pos - min_pos) * 0.5 };
}

Vector3d transform(const Basis &basis, const Vector3d v) {
	return Vector3d(
			math::dot(to_vector3d(basis.rows[0]), v),
			math::dot(to_vector3d(basis.rows[1]), v),
			math::dot(to_vector3d(basis.rows[2]), v)
	);
}

// Quickly tells if a region could touch the voxels of a node
bool is_near(const BoxMoverNode &node, const Vector3d box_center, const Region &region) {
	if (!node.has_used_box) {
		return true;
	}
	if (node.used_box.is_empty()) {
		return false;
	}
	// Sphere around the used box
	const Vector3d half_size = to_vector3d(node.used_box.size) * 0.5;
	const Vector3d local_center = to_vector3d(node.used_box.position) + half_size;
	const Vector3d center = transform(node.to_world.basis, local_center) +
			(to_vector3d(node.to_world.origin) - box_center) - region.center;
	const double scale_squared = math::length_squared(to_vector3d(node.to_world.basis.get_column(Vector3::AXIS_X)));
	const Vector3d distance = math::max(math::abs(center) - region.half_size, Vector3d());
	// A bit more, because axes can have slightly different lengths
	return math::length_squared(distance) <= 1.01 * scale_squared * math::length_squared(half_size);
}

struct LocalBox {
	Vector3d min_pos;
	Vector3d max_pos;
};

// Gets the box of the space of a node that contains a region. Returns false if it does not touch the used box.
bool get_local_box(
		const BoxMoverNode &node,
		const BoxAxes &axes,
		const double scale,
		const Vector3d box_center,
		const Region &region,
		LocalBox &out_box
) {
	const Vector3d center = box_center - to_vector3d(node.to_world.origin) + region.center;
	const Vector3d directions[Vector3d::AXIS_COUNT] = { axes.x, axes.y, axes.z };
	for (unsigned int axis = 0; axis < Vector3d::AXIS_COUNT; ++axis) {
		const double middle = math::dot(directions[axis], center) / scale;
		// A bit more, because the axes are not exactly those of the transform
		const double half_size =
				math::dot(math::abs(directions[axis]), region.half_size) / scale + 0.0001 + Math::abs(middle) * 1.0e-6;
		out_box.min_pos[axis] = middle - half_size;
		out_box.max_pos[axis] = middle + half_size;
		if (node.has_used_box) {
			const double used_min = node.used_box.position[axis];
			const double used_max = used_min + node.used_box.size[axis];
			out_box.min_pos[axis] = math::max(out_box.min_pos[axis], used_min);
			out_box.max_pos[axis] = math::min(out_box.max_pos[axis], used_max);
			if (!(out_box.min_pos[axis] < out_box.max_pos[axis])) {
				return false;
			}
		}
	}
	return true;
}

// A box on a slope only touches it with an edge or a corner. Gets how far the slope is below the middle of its bottom.
double get_slope_depth(const BoxAxes &axes, const Vector3d box_size, const double min_ground_normal_y) {
	double depth = 0;
	for (const Vector3d side : { axes.x, axes.y, axes.z }) {
		const Vector3d normal = math::abs(side);
		if (normal.y >= min_ground_normal_y) {
			depth = math::max(depth, 0.5 * (normal.x * box_size.x + normal.z * box_size.z) / normal.y);
		}
	}
	return depth;
}

void add_obstacle(
		const BoxMoverNode &node,
		const TurnedBoxFrame &frame,
		const unsigned int frame_index,
		const double scale,
		const Vector3d box_center,
		const Region &region,
		const Vector3d local_position,
		const Vector3d local_size,
		const Vector3i voxel,
		const bool can_be_ground,
		StdVector<TurnedBoxObstacle> &obstacles
) {
	const Vector3d center = transform(node.to_world.basis, local_position + local_size * 0.5) +
			(to_vector3d(node.to_world.origin) - box_center);
	const Vector3d size = local_size * scale;

	// The box of the node that contains the region is larger if the node is turned
	const Vector3d half_extents = (math::abs(frame.box_axes.x) * size.x + math::abs(frame.box_axes.y) * size.y +
								   math::abs(frame.box_axes.z) * size.z) *
			0.5;
	const Vector3d distance = math::abs(center - region.center) - region.half_size - half_extents;
	if (distance.x > 0 || distance.y > 0 || distance.z > 0) {
		return;
	}

	TurnedBoxObstacle obstacle;
	obstacle.shape = get_grown_obstacle(frame.axes, center, size);
	obstacle.size = size;
	obstacle.voxel = voxel;
	obstacle.frame_index = frame_index;
	obstacle.can_be_ground = can_be_ground;
	obstacles.push_back(obstacle);
}

// Ground that is not loaded is a wall. Returns false if it is too much to search.
template <typename F>
bool for_each_unloaded_box(const VoxelData &voxels, const LocalBox &local_box, F action) {
	static constexpr int64_t MAX_BLOCKS = 4096;

	BoxBounds3i box;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		if (!math::fits_in_int32(local_box.min_pos[axis]) || !math::fits_in_int32(local_box.max_pos[axis])) {
			return false;
		}
		box.min_pos[axis] = floor_to_int32(local_box.min_pos[axis]);
		box.max_pos[axis] = ceil_to_int32(local_box.max_pos[axis]);
	}
	box = clip_to_bounds(box, voxels);
	if (box.is_empty()) {
		return true;
	}
	const Box3i voxel_box = Box3i::from_min_max(box.min_pos, box.max_pos);
	if (!voxels.is_streaming_enabled()) {
		// Everything is loaded at once
		if (!voxels.is_full_load_completed()) {
			action(voxel_box);
		}
		return true;
	}
	const int block_size = voxels.get_block_size();
	const Box3i block_box = voxel_box.downscaled(block_size);
	if (Vector3iUtil::get_volume_u64(block_box.size) > MAX_BLOCKS) {
		return false;
	}
	block_box.for_each_cell([&voxels, &action, block_size](const Vector3i bpos) {
		if (!voxels.has_block(bpos, 0)) {
			action(Box3i(bpos * block_size, Vector3iUtil::create(block_size)).clipped(voxels.get_bounds()));
		}
	});
	return true;
}

// Larger sizes of rounding of positions than this are not expected, see `get_margin`
double get_rest_tolerance(const Vector3 pos_world, const Vector3 motion_world, const double margin) {
	const Vector3 p = math::max(pos_world.abs(), (pos_world + motion_world).abs());
	const double max_p = math::max(p.x, math::max(p.y, p.z));
	// Positions are rounded by up to half of their precision along each axis
	const double rounding = 0.87 * max_p * std::numeric_limits<real_t>::epsilon();
	return math::clamp(rounding, 0.02 * margin, 0.9 * margin);
}

} // namespace

BoxMoveInfo VoxelBoxMover::move_box_against(
		const Vector3 pos_world,
		const Vector3 motion_world,
		const AABB aabb_world,
		Span<const BoxMoverNode> nodes
) {
	ZN_PROFILE_SCOPE();

	_has_stepped_up = false;
#ifdef VOXEL_TESTS
	_testing_path.clear();
#endif

	BoxMoveInfo info;
	if (!pos_world.is_finite() || !motion_world.is_finite() || !aabb_world.is_finite()) {
		return info;
	}

	const Vector3d box_size = to_vector3d(aabb_world.size);
	const Vector3d box_center = to_vector3d(pos_world) + to_vector3d(aabb_world.position) + box_size * 0.5;
	const Vector3d motion = to_vector3d(motion_world);
	const Vector3 margins = get_margin(pos_world, Basis());
	const double margin = math::max(margins.x, math::max(margins.y, margins.z));
	const double max_step_height = math::clamp<double>(_max_step_height, 0, MAX_STEP_HEIGHT);

	ScopedBuffers scoped_buffers;
	Buffers &buffers = scoped_buffers.buffers;

	TurnedBoxMoveSettings settings;
	settings.motion = motion;
	settings.box_size = box_size;
	settings.margin = margin;
	settings.tolerance = get_rest_tolerance(pos_world, motion_world, margin);
	// Rounding must not decide if the angle of the ground is exactly the limit
	settings.min_ground_normal_y = math::cos(static_cast<double>(_max_ground_angle)) - 0.00001;
	settings.can_climb = _step_climbing_enabled && max_step_height > 0;
	settings.can_climb_when_falling = _falling_step_climbing_enabled;
#ifdef VOXEL_TESTS
	settings.testing_path = &_testing_path;
#endif

	double max_scale = 0;
	for (const BoxMoverNode &node : nodes) {
		max_scale = math::max<double>(max_scale, node.to_world.basis.get_column(Vector3::AXIS_X).length());
	}

	// Everything the box could touch. It can turn aside when it slides, go up and down with the ground, and climb.
	const double horizontal_length = math::sqrt(motion.x * motion.x + motion.z * motion.z);
	const double aside = math::max(horizontal_length, Math::abs(motion.y)) * 0.5;
	const double step_height = max_step_height * max_scale;
	const double slope = std::tan(static_cast<double>(_max_ground_angle)) * 1.01;
	const double up = horizontal_length * slope + (settings.can_climb ? step_height * 1.5 : 0.0);
	const double down = math::min(horizontal_length * slope, step_height);
	const Vector3d base_grow = box_size * 0.5 + Vector3d(margin * 4);
	const double forward = settings.can_climb ? step_height * 0.5 : 0.0;
	Vector3d region_min = math::min(motion, Vector3d()) - base_grow;
	Vector3d region_max = math::max(motion, Vector3d()) + base_grow;
	region_min -= Vector3d(aside + forward, down, aside + forward);
	region_max += Vector3d(aside + forward, up, aside + forward);
	Region region = get_region(region_min, region_max);

	StdVector<unsigned int> &near_nodes = buffers.near_nodes;
	StdVector<TurnedBoxFrame> &frames = buffers.frames;
	StdVector<TurnedBoxObstacle> &obstacles = buffers.obstacles;

	info.area_loaded = true;

	// The second time is only needed for boxes that overlap something, to search the way out
	for (unsigned int pass = 0; pass < 2; ++pass) {
		near_nodes.clear();
		frames.clear();
		obstacles.clear();
		bool searched = true;

		for (unsigned int node_index = 0; node_index < nodes.size(); ++node_index) {
			const BoxMoverNode &node = nodes[node_index];
			if (!is_near(node, box_center, region)) {
				continue;
			}
			TurnedBoxFrame frame;
			double scale;
			if (!get_box_axes(node.to_world.basis, frame.box_axes, scale)) {
				ZN_PRINT_ERROR("Can't move a box against a node that does not have the same scale on all axes");
				continue;
			}
			// The voxel below the middle of the box can be the ground, so it has to be searched too
			Region node_region = region;
			const double slope_depth = get_slope_depth(frame.box_axes, box_size, settings.min_ground_normal_y);
			node_region.center.y -= slope_depth * 0.5;
			node_region.half_size.y += slope_depth * 0.5;
			LocalBox local_box;
			if (!get_local_box(node, frame.box_axes, scale, box_center, node_region, local_box)) {
				continue;
			}
			frame.axes = get_separating_axes(BoxAxes(), box_size, frame.box_axes);
			frame.max_step_height = max_step_height * scale;
			const unsigned int frame_index = frames.size();
			near_nodes.push_back(node_index);
			frames.push_back(frame);

			// The origin makes the boxes precise, because they have 32 bits
			Vector3i origin;
			for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
				if (Math::abs(local_box.min_pos[axis]) < constants::MAX_VOLUME_EXTENT) {
					origin[axis] = floor_to_int32(local_box.min_pos[axis]);
				}
			}
			const Vector3d relative_min = local_box.min_pos - to_vector3d(origin);
			const Vector3d local_size = local_box.max_pos - local_box.min_pos;
			const AABB query_box(
					Vector3(relative_min.x, relative_min.y, relative_min.z),
					Vector3(local_size.x, local_size.y, local_size.z)
			);

			buffers.potential_boxes.clear();
			buffers.potential_box_voxels.clear();
			const BoxMoverTerrain terrain(*node.voxels, node.to_world, *node.mesher);
			const bool loaded = collect_boxes(terrain, query_box, origin, _collision_mask, true, buffers);

			for (unsigned int i = 0; i < buffers.potential_boxes.size(); ++i) {
				const AABB &box = buffers.potential_boxes[i];
				add_obstacle(
						node,
						frame,
						frame_index,
						scale,
						box_center,
						node_region,
						to_vector3d(box.position) + to_vector3d(origin),
						to_vector3d(box.size),
						buffers.potential_box_voxels[i],
						true,
						obstacles
				);
			}

			if (!loaded) {
				info.area_loaded = false;
				const size_t first_unloaded = obstacles.size();
				searched = searched && (terrain.mesher_blocky != nullptr || terrain.has_cubes) &&
						for_each_unloaded_box(*node.voxels, local_box, [&](const Box3i box) {
							   add_obstacle(
									   node,
									   frame,
									   frame_index,
									   scale,
									   box_center,
									   node_region,
									   to_vector3d(box.position),
									   to_vector3d(box.size),
									   box.position,
									   false,
									   obstacles
							   );
						   });
				// A box can't be let out of something that is not known
				searched = searched &&
						!is_overlapping(to_span(frames), to_span(obstacles).sub(first_unloaded), settings.tolerance);
			}
		}

		if (!searched) {
			return info;
		}
		if (pass == 1 || !is_overlapping(to_span(frames), to_span(obstacles), settings.tolerance)) {
			break;
		}
		const double max_box_size = math::max(box_size.x, math::max(box_size.y, box_size.z));
		settings.max_exit_distance = max_box_size * 0.5 + max_scale * 1.5;
		region.half_size += Vector3d(math::max(settings.max_exit_distance, step_height));
		info.area_loaded = true;
	}

	if (obstacles.size() == 0) {
		info.motion = motion_world;
		return info;
	}

	bool use_exact = near_nodes.size() > 1 || !info.area_loaded || !is_unturned(nodes[near_nodes[0]].to_world.basis) ||
			is_overlapping(to_span(frames), to_span(obstacles), settings.tolerance);
#ifdef VOXEL_TESTS
	use_exact = use_exact || _testing_always_exact;
#endif
	if (!use_exact) {
		// Only one node, and it is not turned. The result must be the one of `move_box`.
		const unsigned int node_index = near_nodes[0];
		const BoxMoverNode &node = nodes[node_index];
		const BoxMoverTerrain terrain(*node.voxels, node.to_world, *node.mesher);
		info = calculate_move(pos_world, motion_world, aabb_world, terrain, true);
		if (info.on_ground) {
			info.ground_node_index = node_index;
			info.ground_normal = Vector3(0, 1, 0);
		}
		_has_stepped_up = info.stepped_up;
		return info;
	}

	const TurnedBoxMoveResult result = move_turned_box(to_span(frames), to_span(obstacles), settings);

	info.motion = Vector3(result.motion.x, result.motion.y, result.motion.z);
	info.climbed_height = result.climbed_height;
	info.blocked_sides = result.blocked_sides;
	info.stepped_up = result.stepped_up;
	info.stuck = result.stuck;
	if (result.ground_obstacle != TurnedBoxMoveResult::NO_GROUND) {
		const TurnedBoxObstacle &ground = obstacles[result.ground_obstacle];
		const Vector3d position = box_center + result.ground_position;
		info.on_ground = true;
		info.ground_node_index = near_nodes[ground.frame_index];
		info.ground_voxel = ground.voxel;
		info.ground_position = Vector3(position.x, position.y, position.z);
		info.ground_normal = Vector3(result.ground_normal.x, result.ground_normal.y, result.ground_normal.z);
	}
	_has_stepped_up = info.stepped_up;
	return info;
}

void VoxelBoxMover::set_max_ground_angle(float angle) {
	// Steeper ground than this would let boxes climb walls in one call
	_max_ground_angle = math::clamp<real_t>(angle, 0, math::PI<real_t> * real_t(85.0 / 180.0));
}

float VoxelBoxMover::get_max_ground_angle() const {
	return _max_ground_angle;
}

#ifdef VOXEL_TESTS

size_t VoxelBoxMover::testing_get_buffers_capacity() {
	const Buffers &buffers = get_tls_buffers();
	return buffers.voxels.capacity() + buffers.potential_boxes.capacity() + buffers.potential_box_voxels.capacity() +
			buffers.colliding_boxes.capacity();
}

#endif

void VoxelBoxMover::set_collision_mask(uint32_t mask) {
	_collision_mask = mask;
}

void VoxelBoxMover::set_step_climbing_enabled(bool enable) {
	_step_climbing_enabled = enable;
}

bool VoxelBoxMover::is_step_climbing_enabled() const {
	return _step_climbing_enabled;
}

void VoxelBoxMover::set_falling_step_climbing_enabled(bool enable) {
	_falling_step_climbing_enabled = enable;
}

bool VoxelBoxMover::is_falling_step_climbing_enabled() const {
	return _falling_step_climbing_enabled;
}

bool VoxelBoxMover::has_stepped_up() const {
	return _has_stepped_up;
}

void VoxelBoxMover::set_max_step_height(float height) {
	_max_step_height = height;
}

float VoxelBoxMover::get_max_step_height() const {
	return _max_step_height;
}

bool VoxelBoxMover::intersects(
		const AABB aabb_world,
		const VoxelData &terrain_data,
		const Transform3D &terrain_transform,
		const VoxelMesher &mesher
) const {
	// Transform to local in case the volume is transformed
	const BoxMoverTerrain terrain(terrain_data, terrain_transform, mesher);
	const AABB aabb = terrain.to_local.xform(aabb_world);

	ScopedBuffers scoped_buffers;
	Buffers &buffers = scoped_buffers.buffers;
	StdVector<AABB> &potential_boxes = buffers.potential_boxes;

	// Collect potential collisions with the terrain (broad phase)
	collect_boxes(terrain, aabb, Vector3i(), _collision_mask, false, buffers);

	return zylann::voxel::intersects(to_span(potential_boxes), aabb);
}

#if defined(ZN_GODOT)
Vector3 VoxelBoxMover::_b_get_motion(Vector3 pos, Vector3 motion, AABB aabb, Node *terrain_node) {
#elif defined(ZN_GODOT_EXTENSION)
Vector3 VoxelBoxMover::_b_get_motion(Vector3 pos, Vector3 motion, AABB aabb, Object *terrain_node) {
#endif
	ERR_FAIL_COND_V(terrain_node == nullptr, Vector3());
	VoxelNode *terrain = Object::cast_to<VoxelNode>(terrain_node);
	ERR_FAIL_COND_V(terrain == nullptr, Vector3());

	// The mesher is required to know how collisions should be processed
	Ref<VoxelMesher> mesher = terrain->get_mesher();
	ERR_FAIL_COND_V(mesher.is_null(), Vector3());

	return get_motion(pos, motion, aabb, terrain->get_storage(), terrain->get_global_transform(), **mesher);
}

#if defined(ZN_GODOT)
Vector3 VoxelBoxMover::_b_move_box(
		Vector3 pos,
		Vector3 motion,
		AABB aabb,
		Node *terrain_node,
		Ref<VoxelBoxMoveResult> result
) {
#elif defined(ZN_GODOT_EXTENSION)
Vector3 VoxelBoxMover::_b_move_box(
		Vector3 pos,
		Vector3 motion,
		AABB aabb,
		Object *terrain_node,
		Ref<VoxelBoxMoveResult> result
) {
#endif
	// If the box can't be moved, nothing of the last call must be left
	_has_stepped_up = false;
	ERR_FAIL_COND_V(result.is_null(), Vector3());
	result->info = BoxMoveInfo();
	result->ground_node_id = ObjectID();

	ERR_FAIL_COND_V(terrain_node == nullptr, Vector3());
	VoxelNode *terrain = Object::cast_to<VoxelNode>(terrain_node);
	ERR_FAIL_COND_V(terrain == nullptr, Vector3());

	// The mesher is required to know how collisions should be processed
	Ref<VoxelMesher> mesher = terrain->get_mesher();
	ERR_FAIL_COND_V(mesher.is_null(), Vector3());

	const Transform3D to_world = terrain->get_global_transform();
	result->info = move_box(pos, motion, aabb, terrain->get_storage(), to_world, **mesher);
	if (result->info.on_ground) {
		result->ground_node_id = terrain->get_instance_id();
		result->info.ground_normal = to_world.basis.get_column(Vector3::AXIS_Y).normalized();
	}
	return result->info.motion;
}

Vector3 VoxelBoxMover::_b_move_box_against(
		Vector3 p_pos,
		Vector3 p_motion,
		AABB p_aabb,
		Array p_nodes,
		Ref<VoxelBoxMoveResult> p_result
) {
	// If the box can't be moved, nothing of the last call must be left
	_has_stepped_up = false;
	ERR_FAIL_COND_V_MSG(p_result.is_null(), Vector3(), "Can't move a box without an object for the result");
	p_result->info = BoxMoveInfo();
	p_result->ground_node_id = ObjectID();

	// Not reused between calls, because generators can run scripts that move boxes too. Few nodes need no allocation.
	static constexpr unsigned int MAX_FEW_NODES = 16;
	FixedArray<BoxMoverNode, MAX_FEW_NODES> few_nodes;
	FixedArray<ObjectID, MAX_FEW_NODES> few_ids;
	// A script could replace the mesher of a node
	FixedArray<Ref<VoxelMesher>, MAX_FEW_NODES> few_meshers;
	StdVector<BoxMoverNode> many_nodes;
	StdVector<ObjectID> many_ids;
	StdVector<Ref<VoxelMesher>> many_meshers;
	const unsigned int max_count = p_nodes.size();
	if (max_count > MAX_FEW_NODES) {
		many_nodes.resize(max_count);
		many_ids.resize(max_count);
		many_meshers.resize(max_count);
	}
	Span<BoxMoverNode> nodes = max_count > MAX_FEW_NODES ? to_span(many_nodes) : to_span(few_nodes);
	Span<ObjectID> ids = max_count > MAX_FEW_NODES ? to_span(many_ids) : to_span(few_ids);
	Span<Ref<VoxelMesher>> meshers = max_count > MAX_FEW_NODES ? to_span(many_meshers) : to_span(few_meshers);
	unsigned int count = 0;

	for (unsigned int i = 0; i < max_count; ++i) {
		// Null if it was freed
		Object *object = p_nodes[i].get_validated_object();
		// Casts are the slowest part for volumes that are out of reach, and most nodes are volumes
		const VoxelVolume *volume = Object::cast_to<VoxelVolume>(object);
		const VoxelNode *voxel_node = volume != nullptr ? volume : Object::cast_to<VoxelNode>(object);
		if (voxel_node == nullptr) {
			ZN_PRINT_ERROR(format("Can't move a box against node {}: it was freed, or is not a voxel node", i));
			continue;
		}
		const Ref<VoxelMesher> mesher = voxel_node->get_mesher();
		if (mesher.is_null()) {
			ZN_PRINT_ERROR(format("Can't move a box against node {}: it has no mesher", i));
			continue;
		}
		BoxMoverNode &node = nodes[count];
		node.voxels = &voxel_node->get_storage();
		node.mesher = *mesher;
		node.to_world = voxel_node->get_global_transform();
		if (volume != nullptr) {
			node.used_box = volume->get_used_box();
			node.has_used_box = true;
		}
		ids[count] = voxel_node->get_instance_id();
		meshers[count] = mesher;
		++count;
	}

	p_result->info = move_box_against(p_pos, p_motion, p_aabb, nodes.sub(0, count));
	if (p_result->info.on_ground) {
		p_result->ground_node_id = ids[p_result->info.ground_node_index];
	}
	return p_result->info.motion;
}

void VoxelBoxMover::_b_move_boxes(
		PackedVector3Array p_positions,
		PackedVector3Array p_motions,
		PackedVector3Array p_boxes,
		Object *p_terrain_node,
		Ref<VoxelBoxMoveBatch> p_batch
) {
	// If the boxes can't be moved, nothing of the last call must be left
	_has_stepped_up = false;
	ERR_FAIL_COND_MSG(p_batch.is_null(), "Can't move boxes without a batch for the results");

	const VoxelNode *terrain = Object::cast_to<VoxelNode>(p_terrain_node);
	// The mesher is required to know how collisions should be processed
	Ref<VoxelMesher> mesher;
	if (terrain != nullptr) {
		mesher = terrain->get_mesher();
	}
	if (mesher.is_null()) {
		p_batch->clear();
	}
	ERR_FAIL_COND_MSG(terrain == nullptr, "Can't move boxes without a voxel terrain");
	ERR_FAIL_COND_MSG(mesher.is_null(), "Can't move boxes in a terrain without a mesher");

	move_boxes(
			p_positions,
			p_motions,
			p_boxes,
			terrain->get_storage(),
			terrain->get_global_transform(),
			**mesher,
			**p_batch
	);
}

bool VoxelBoxMover::_b_intersects(AABB p_aabb, Object *p_terrain_node) const {
	ERR_FAIL_COND_V(p_terrain_node == nullptr, false);
	VoxelNode *terrain = Object::cast_to<VoxelNode>(p_terrain_node);
	ERR_FAIL_COND_V(terrain == nullptr, false);

	// The mesher is required to know how collisions should be processed
	Ref<VoxelMesher> mesher = terrain->get_mesher();
	ERR_FAIL_COND_V(mesher.is_null(), false);

	return intersects(p_aabb, terrain->get_storage(), terrain->get_global_transform(), **mesher);
}

void VoxelBoxMover::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_motion", "pos", "motion", "aabb", "terrain"), &VoxelBoxMover::_b_get_motion);
	ClassDB::bind_method(
			D_METHOD("move_box", "pos", "motion", "aabb", "terrain", "result"), &VoxelBoxMover::_b_move_box
	);
	ClassDB::bind_method(
			D_METHOD("move_boxes", "positions", "motions", "boxes", "terrain", "batch"), &VoxelBoxMover::_b_move_boxes
	);
	ClassDB::bind_method(
			D_METHOD("move_box_against", "pos", "motion", "aabb", "nodes", "result"),
			&VoxelBoxMover::_b_move_box_against
	);
	ClassDB::bind_method(D_METHOD("intersects", "aabb", "terrain"), &VoxelBoxMover::_b_intersects);

	ClassDB::bind_method(D_METHOD("set_collision_mask", "mask"), &VoxelBoxMover::set_collision_mask);
	ClassDB::bind_method(D_METHOD("get_collision_mask"), &VoxelBoxMover::get_collision_mask);

	ClassDB::bind_method(D_METHOD("set_step_climbing_enabled", "enabled"), &VoxelBoxMover::set_step_climbing_enabled);
	ClassDB::bind_method(D_METHOD("is_step_climbing_enabled"), &VoxelBoxMover::is_step_climbing_enabled);

	ClassDB::bind_method(
			D_METHOD("set_falling_step_climbing_enabled", "enabled"), &VoxelBoxMover::set_falling_step_climbing_enabled
	);
	ClassDB::bind_method(
			D_METHOD("is_falling_step_climbing_enabled"), &VoxelBoxMover::is_falling_step_climbing_enabled
	);

	ClassDB::bind_method(D_METHOD("set_max_step_height", "height"), &VoxelBoxMover::set_max_step_height);
	ClassDB::bind_method(D_METHOD("get_max_step_height"), &VoxelBoxMover::get_max_step_height);

	ClassDB::bind_method(D_METHOD("set_max_ground_angle", "radians"), &VoxelBoxMover::set_max_ground_angle);
	ClassDB::bind_method(D_METHOD("get_max_ground_angle"), &VoxelBoxMover::get_max_ground_angle);

	ClassDB::bind_method(D_METHOD("has_stepped_up"), &VoxelBoxMover::has_stepped_up);
}

} // namespace zylann::voxel
