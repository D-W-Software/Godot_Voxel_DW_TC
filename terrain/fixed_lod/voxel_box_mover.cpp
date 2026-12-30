#include "voxel_box_mover.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/box_bounds_3i.h"
#include "../../util/math/conv.h"
#include "../../util/profiling.h"
#include "../../util/thread/rw_lock.h"
// #include "../../util/string/format.h"
#include "../variable_lod/voxel_lod_terrain.h"
#include "voxel_terrain.h"

namespace zylann::voxel {

namespace {

// Memory used by a call, reused by the next calls of the same thread so they don't allocate.
struct Buffers {
	StdVector<uint32_t> voxels;
	StdVector<AABB> potential_boxes;
	StdVector<AABB> colliding_boxes;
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
		buffers.colliding_boxes.clear();
	}

	~ScopedBuffers() {
		free_if_large(buffers.potential_boxes);
		free_if_large(buffers.colliding_boxes);
		get_tls_buffers() = std::move(buffers);
	}

	ScopedBuffers(const ScopedBuffers &) = delete;
	ScopedBuffers &operator=(const ScopedBuffers &) = delete;

	Buffers buffers;

private:
	// Only extreme moves need that many. Their memory is not kept.
	static constexpr size_t MAX_KEPT_BOXES = 65536;

	static void free_if_large(StdVector<AABB> &boxes) {
		if (boxes.capacity() > MAX_KEPT_BOXES) {
			boxes = StdVector<AABB>();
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

real_t calculate_i_offset(const AABB &box, AABB other, real_t motion, int i, int j, int k, const real_t margin) {
	const Vector3 other_end = other.position + other.size;
	const Vector3 box_end = box.position + box.size;

	if (other_end[k] <= box.position[k] || other.position[k] >= box_end[k]) {
		return motion;
	}

	if (other_end[j] <= box.position[j] || other.position[j] >= box_end[j]) {
		return motion;
	}

	if (motion > 0.0 && other_end[i] <= box.position[i]) {
		const real_t off = box.position[i] - other_end[i] - margin;
		if (off < motion) {
			motion = off;
		}
	}

	if (motion < 0.0 && other.position[i] >= box_end[i]) {
		const real_t off = box_end[i] - other.position[i] + margin;
		if (off > motion) {
			motion = off;
		}
	}

	return motion;
}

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
Vector3 get_motion(
		AABB box,
		Vector3 motion,
		Span<const AABB> environment_boxes,
		const real_t margin,
		StdVector<AABB> &colliding_boxes
) {
	// The bounding box is expanded to include it's estimated version at next update.
	// This also makes the algorithm tunnelling-free
	const AABB expanded_box = expand_with_vector(box, motion);

	colliding_boxes.clear();
	for (size_t i = 0; i < environment_boxes.size(); ++i) {
		const AABB &other = environment_boxes[i];
		if (expanded_box.intersects(other)) {
			colliding_boxes.push_back(other);
		}
	}

	if (colliding_boxes.size() == 0) {
		return motion;
	}

	// print("Colliding: ", colliding_boxes.size())

	Vector3 new_motion = motion;

	for (unsigned int i = 0; i < colliding_boxes.size(); ++i) {
		new_motion.y = calculate_i_offset(colliding_boxes[i], box, new_motion.y, 1, 0, 2, margin);
	}
	box.position.y += new_motion.y;

	for (unsigned int i = 0; i < colliding_boxes.size(); ++i) {
		new_motion.x = calculate_i_offset(colliding_boxes[i], box, new_motion.x, 0, 1, 2, margin);
	}
	box.position.x += new_motion.x;

	for (unsigned int i = 0; i < colliding_boxes.size(); ++i) {
		new_motion.z = calculate_i_offset(colliding_boxes[i], box, new_motion.z, 2, 1, 0, margin);
	}
	box.position.z += new_motion.z;

	return new_motion;
}

inline Vector2 get_xz(Vector3 v) {
	return Vector2(v.x, v.z);
}

// Finds the first obstacle to a rectangle moving down through axis-aligned boxes
real_t rect_cast_down(
		Span<const AABB> boxes,
		const Rect2 rect,
		const real_t from_y,
		const real_t min_y,
		const real_t margin
) {
	real_t hit_y = min_y;
	for (const AABB box : boxes) {
		if (box.position.y > from_y) {
			// Box is above starting position
			continue;
		}
		const real_t box_top = box.position.y + box.size.y;
		if (box_top > from_y) {
			// Ignore overlap
			continue;
		}
		if (box_top + margin < min_y) {
			// Too far
			continue;
		}
		if (!rect.intersects(Rect2(get_xz(box.position), get_xz(box.size)))) {
			continue;
		}
		hit_y = math::max(hit_y, box_top + margin);
	}
	return hit_y;
}

// Finds the first obstacle to a rectangle moving up through axis-aligned boxes
real_t rect_cast_up(
		Span<const AABB> boxes,
		const Rect2 rect,
		const real_t from_y,
		const real_t max_y,
		const real_t margin
) {
	real_t hit_y = max_y;
	for (const AABB box : boxes) {
		if (box.position.y + box.size.y < from_y) {
			// Box is below starting position
			continue;
		}
		if (box.position.y < from_y) {
			// Ignore overlap
			continue;
		}
		if (box.position.y - margin > max_y) {
			// Too far
			continue;
		}
		if (!rect.intersects(Rect2(get_xz(box.position), get_xz(box.size)))) {
			continue;
		}
		hit_y = math::min(hit_y, box.position.y - margin);
	}
	return hit_y;
}

bool intersects(Span<const AABB> aabbs, const AABB &box) {
	for (unsigned int i = 0; i < aabbs.size(); ++i) {
		if (aabbs[i].intersects(box)) {
			return true;
		}
	}
	return false;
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
// `buffer` must have room for them.
template <typename F>
void for_each_voxel_in_batch(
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
	for (int y0 = box.min_pos.y; y0 < box.max_pos.y;) {
		const int y1 = get_read_end(y0, box.max_pos.y, block_size);
		for (int x0 = box.min_pos.x; x0 < box.max_pos.x;) {
			const int x1 = get_read_end(x0, box.max_pos.x, block_size);
			const Box3i part(x0, y0, box.min_pos.z, x1 - x0, y1 - y0, size.z);
			const size_t part_volume = Vector3iUtil::get_volume_u64(part.size);
			voxels.get_voxels_in_box(part, channel, 0, buffer.sub(part_begin, part_volume));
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
}

// Same as above for a box of any size, reading as much as possible at once. Boxes that fit in `MAX_BATCH_VOLUME` and
// don't touch more blocks than can be read at once are read under a single lock.
template <typename F>
void for_each_voxel(
		const VoxelData &voxels,
		const BoxBounds3i box,
		const unsigned int channel,
		StdVector<uint32_t> &buffer,
		const RWLock *action_lock,
		F action
) {
	if (box.is_empty()) {
		return;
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
				for_each_voxel_in_batch(voxels, batch, channel, to_span(buffer).sub(0, volume), action_lock, action);
			}
		}
	}
}

BoxBounds3i clip_to_bounds(BoxBounds3i box, const VoxelData &voxels) {
	const BoxBounds3i bounds(voxels.get_bounds());
	box.min_pos = math::max(box.min_pos, bounds.min_pos);
	box.max_pos = math::min(box.max_pos, bounds.max_pos);
	return box;
}

void collect_boxes_blocky(
		const VoxelData &voxels,
		const VoxelMesherBlocky &mesher,
		BoxBounds3i box,
		const uint32_t collision_mask,
		Buffers &buffers
) {
	Ref<VoxelBlockyLibraryBase> library_ref = mesher.get_library();
	ERR_FAIL_COND_MSG(library_ref.is_null(), "VoxelMesherBlocky has no library assigned");

	const blocky::BakedLibrary &baked_data = library_ref->get_baked_data();
	const RWLock &baked_data_lock = library_ref->get_baked_data_rw_lock();

	// Voxels outside of the bounds have the value 0. That is usually air, but its model can have collision boxes too.
	bool can_collide_outside;
	{
		RWLockRead rlock(baked_data_lock);
		can_collide_outside = baked_data.has_model(0) &&
				(baked_data.models[0].box_collision_mask & collision_mask) != 0 &&
				baked_data.models[0].box_collision_aabbs.size() > 0;
	}
	if (!can_collide_outside) {
		box = clip_to_bounds(box, voxels);
	}

	StdVector<AABB> &potential_boxes = buffers.potential_boxes;

	for_each_voxel(
			voxels,
			box,
			VoxelBuffer::CHANNEL_TYPE,
			buffers.voxels,
			&baked_data_lock,
			[&baked_data, &potential_boxes, collision_mask](const Vector3i pos, const uint32_t type_id) {
				if (!baked_data.has_model(type_id)) {
					return;
				}
				const blocky::BakedModel &model = baked_data.models[type_id];

				if ((model.box_collision_mask & collision_mask) == 0) {
					return;
				}

				for (const AABB &aabb : model.box_collision_aabbs) {
					AABB world_box = aabb;
					world_box.position += pos;
					potential_boxes.push_back(world_box);
				}
			}
	);
}

void collect_boxes_cubes(const VoxelData &voxels, const BoxBounds3i box, Buffers &buffers) {
	StdVector<AABB> &potential_boxes = buffers.potential_boxes;

	for_each_voxel(
			voxels,
			// Voxels outside of the bounds have the value 0, which is air
			clip_to_bounds(box, voxels),
			VoxelBuffer::CHANNEL_COLOR,
			buffers.voxels,
			nullptr,
			[&potential_boxes](const Vector3i pos, const uint32_t color_data) {
				if (color_data != 0) {
					potential_boxes.push_back(AABB(pos, Vector3(1, 1, 1)));
				}
			}
	);
}

void collect_boxes(
		const VoxelData &voxels,
		const VoxelMesher &mesher,
		const AABB query_box,
		const uint32_t collision_nask,
		Buffers &buffers
) {
	ZN_PROFILE_SCOPE();

	const Vector3 minf = query_box.position;
	const Vector3 maxf = query_box.position + query_box.size;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		if (!math::fits_in_int32(minf[axis]) || !math::fits_in_int32(maxf[axis])) {
			// Too far away or infinite. Searching every voxel up to the limits of integers would take forever.
			return;
		}
	}

	const BoxBounds3i box(math::floor_to_int(minf), math::ceil_to_int(maxf));

	const VoxelMesherBlocky *mesher_blocky = Object::cast_to<VoxelMesherBlocky>(&mesher);
	if (mesher_blocky != nullptr) {
		collect_boxes_blocky(voxels, *mesher_blocky, box, collision_nask, buffers);
		return;
	}

	const VoxelMesherCubes *mesher_cubes = Object::cast_to<VoxelMesherCubes>(&mesher);
	if (mesher_cubes != nullptr) {
		collect_boxes_cubes(voxels, box, buffers);
		return;
	}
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
	ZN_PROFILE_SCOPE();

	// Transform to local in case the volume is transformed
	const Transform3D to_world = terrain_transform;
	const Transform3D to_local = to_world.affine_inverse();

	const Vector3 pos = to_local.xform(pos_world);
	const Vector3 input_motion = to_local.basis.xform(motion_world);
	const AABB aabb = Transform3D(to_local.basis, Vector3()).xform(aabb_world);

	const AABB box(aabb.position + pos, aabb.size);

	AABB expanded_box = expand_with_vector(box, input_motion);
	if (_step_climbing_enabled) {
		// We'll have to gather a bit higher for ceilings in case we have to climb up steps
		expanded_box.size.y += _max_step_height;
	}

	ScopedBuffers scoped_buffers;
	Buffers &buffers = scoped_buffers.buffers;
	StdVector<AABB> &potential_boxes = buffers.potential_boxes;

	// Collect potential collisions with the terrain (broad phase)
	// TODO If motion is really big, we may want something more optimal or reject it
	collect_boxes(terrain_data, mesher, expanded_box, _collision_mask, buffers);

	const real_t margin = 0.001;
	const Vector3 slided_motion1 =
			zylann::voxel::get_motion(box, input_motion, to_span(potential_boxes), margin, buffers.colliding_boxes);
	Vector3 final_motion = slided_motion1;

	_has_stepped_up = false;

	const real_t motion_diff_epsilon = 0.005;

	if (_step_climbing_enabled &&
		// Movement is horizontal?
		Math::abs(slided_motion1.y) < 0.001 && get_xz(input_motion).length_squared() > 0.0001 &&
		// Horizontal direction of input motion isn't the same as resulting slided motion?
		get_xz(input_motion).distance_squared_to(get_xz(slided_motion1)) > motion_diff_epsilon * motion_diff_epsilon) {
		//
		AABB mobox = box;

		// Raise the box as high as max step height and ceilings allow
		{
			const real_t me_top = box.position.y + box.size.y;
			const real_t hit_h = rect_cast_up(
					to_span(potential_boxes),
					Rect2(get_xz(box.position), get_xz(box.size)),
					me_top,
					me_top + _max_step_height,
					margin
			);
			const real_t step_h = hit_h - me_top;
			mobox.position.y += step_h;
		}

		// Account for gravity that got cancelled by the first attempt,
		// which would bias our step height. We're supposed to be on ground anyways
		const Vector3 momotion(input_motion.x, slided_motion1.y, input_motion.z);

		// Do a second attempt at moving
		Vector3 slided_motion2 =
				zylann::voxel::get_motion(mobox, momotion, to_span(potential_boxes), margin, buffers.colliding_boxes);

		const real_t epsilon = 0.0001;
		{
			// Move the box back down as far as we raised it or until we touch ground
			const real_t step_h = mobox.position.y - box.position.y;
			const Vector3 slided_pos = mobox.position + slided_motion2;
			const real_t hit_y = rect_cast_down(
					to_span(potential_boxes),
					Rect2(get_xz(slided_pos), get_xz(box.size)),
					slided_pos.y + epsilon,
					slided_pos.y - step_h,
					margin
			);
			const real_t effective_step_h = math::max<real_t>(hit_y + epsilon - box.position.y, 0);
			slided_motion2.y += effective_step_h;
		}

		if (slided_motion2.length_squared() > slided_motion1.length_squared() + epsilon) {
			// print_line(
			// 		format("Preferring step climb {} over {} (going from {} to {})",
			// 			   slided_motion2,
			// 			   slided_motion1,
			// 			   p_pos,
			// 			   p_pos + slided_motion2)
			// );
			final_motion = slided_motion2;
			_has_stepped_up = true;
		}
	}

	// Switch back to world
	const Vector3 world_slided_motion = to_world.basis.xform(final_motion);

	return world_slided_motion;
}

#ifdef VOXEL_TESTS

size_t VoxelBoxMover::testing_get_buffers_capacity() {
	const Buffers &buffers = get_tls_buffers();
	return buffers.voxels.capacity() + buffers.potential_boxes.capacity() + buffers.colliding_boxes.capacity();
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
	const Transform3D to_world = terrain_transform;
	const Transform3D to_local = to_world.affine_inverse();
	const AABB aabb = to_local.xform(aabb_world);

	ScopedBuffers scoped_buffers;
	Buffers &buffers = scoped_buffers.buffers;
	StdVector<AABB> &potential_boxes = buffers.potential_boxes;

	// Collect potential collisions with the terrain (broad phase)
	collect_boxes(terrain_data, mesher, aabb, _collision_mask, buffers);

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
	ClassDB::bind_method(D_METHOD("intersects", "aabb", "terrain"), &VoxelBoxMover::_b_intersects);

	ClassDB::bind_method(D_METHOD("set_collision_mask", "mask"), &VoxelBoxMover::set_collision_mask);
	ClassDB::bind_method(D_METHOD("get_collision_mask"), &VoxelBoxMover::get_collision_mask);

	ClassDB::bind_method(D_METHOD("set_step_climbing_enabled", "enabled"), &VoxelBoxMover::set_step_climbing_enabled);
	ClassDB::bind_method(D_METHOD("is_step_climbing_enabled"), &VoxelBoxMover::is_step_climbing_enabled);

	ClassDB::bind_method(D_METHOD("set_max_step_height", "height"), &VoxelBoxMover::set_max_step_height);
	ClassDB::bind_method(D_METHOD("get_max_step_height"), &VoxelBoxMover::get_max_step_height);

	ClassDB::bind_method(D_METHOD("has_stepped_up"), &VoxelBoxMover::has_stepped_up);
}

} // namespace zylann::voxel
