#include "raycast.h"
#include "../meshers/blocky/voxel_mesher_blocky.h"
#include "../meshers/cubes/voxel_mesher_cubes.h"
#include "../storage/voxel_buffer.h"
#include "../storage/voxel_data.h"
#include "../terrain/voxel_node.h"
#include "../util/godot/classes/ref_counted.h"
#include "../util/profiling.h"
#include "../util/voxel_raycast.h"
#include "../util/voxel_raycast_box.h"
#include "funcs.h"
#include "voxel_raycast_result.h"
#include <limits>

namespace zylann::voxel {

// Binary search can be more accurate than linear regression because the SDF can be inaccurate in the first place.
// An alternative would be to polygonize a tiny area around the middle-phase hit position.
// `d1` is how far from `pos0` along `dir` the binary search will take place.
// The segment may be adjusted internally if it does not contain a zero-crossing of the
template <typename Volume_F>
float approximate_distance_to_isosurface_binary_search(
		const Volume_F &f,
		const Vector3 pos0,
		const Vector3 dir,
		float d1,
		const int iterations
) {
	float d0 = 0.f;
	float sdf0 = get_sdf_interpolated(f, pos0);
	// The position given as argument may be a rough approximation coming from the middle-phase,
	// so it can be slightly below the surface. We can adjust it a little so it is above.
	for (int i = 0; i < 4 && sdf0 < 0.f; ++i) {
		d0 -= 0.5f;
		sdf0 = get_sdf_interpolated(f, pos0 + dir * d0);
	}

	float sdf1 = get_sdf_interpolated(f, pos0 + dir * d1);
	for (int i = 0; i < 4 && sdf1 > 0.f; ++i) {
		d1 += 0.5f;
		sdf1 = get_sdf_interpolated(f, pos0 + dir * d1);
	}

	if ((sdf0 > 0) != (sdf1 > 0)) {
		// Binary search
		for (int i = 0; i < iterations; ++i) {
			const float dm = 0.5f * (d0 + d1);
			const float sdf_mid = get_sdf_interpolated(f, pos0 + dir * dm);

			if ((sdf_mid > 0) != (sdf0 > 0)) {
				sdf1 = sdf_mid;
				d1 = dm;
			} else {
				sdf0 = sdf_mid;
				d0 = dm;
			}
		}
	}

	// Pick distance closest to the surface
	if (Math::abs(sdf0) < Math::abs(sdf1)) {
		return d0;
	} else {
		return d1;
	}
}

template <typename TSd>
inline Vector3f get_raw_sdf_gradient(const Span<const TSd> sd_data, const unsigned int i0, const Vector3i jump) {
	const float sd_nx = sd_data[i0 - jump.x];
	const float sd_px = sd_data[i0 + jump.x];
	const float sd_ny = sd_data[i0 - jump.y];
	const float sd_py = sd_data[i0 + jump.y];
	const float sd_nz = sd_data[i0 - jump.z];
	const float sd_pz = sd_data[i0 + jump.z];

	const Vector3f gradient(sd_px - sd_nx, sd_py - sd_ny, sd_pz - sd_nz);
	return gradient;
}

template <typename TSd>
Vector3f get_interpolated_raw_sdf_gradient_4x4x4_p111_t(const VoxelBuffer &vb, const Vector3f pf) {
	const Vector3i block_size(4, 4, 4);
	ZN_ASSERT(vb.get_size() == block_size);

	Span<const TSd> sd_data;
	const VoxelBuffer::ChannelId channel = VoxelBuffer::CHANNEL_SDF;
	ZN_ASSERT(vb.get_channel_data_read_only(channel, sd_data));

	const Vector3i jump(block_size.y, 1, block_size.y * block_size.x);
	const Vector3i p000(1, 1, 1);
	const unsigned int i0 = p000.x * jump.x + p000.y * jump.y + p000.z * jump.z;

	const Vector3f g000 = get_raw_sdf_gradient<TSd>(sd_data, i0, jump);
	const Vector3f g100 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.x, jump);
	const Vector3f g010 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.y, jump);
	const Vector3f g110 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.x + jump.y, jump);
	const Vector3f g001 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.z, jump);
	const Vector3f g101 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.x + jump.z, jump);
	const Vector3f g011 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.y + jump.z, jump);
	const Vector3f g111 = get_raw_sdf_gradient<TSd>(sd_data, i0 + jump.x + jump.y + jump.z, jump);

	return math::interpolate_trilinear<Vector3f>(g000, g100, g101, g001, g010, g110, g111, g011, pf);
}

// Gets the gradient from within a cube defined from voxel (1,1,1) to (2,2,2) in a buffer of 4x4x4 voxels,
// without accounting for internal scaling. This may be used for computing normals.
Vector3f get_interpolated_raw_sdf_gradient_4x4x4_p111(const VoxelBuffer &vb, const Vector3f pf) {
	const VoxelBuffer::ChannelId channel = VoxelBuffer::CHANNEL_SDF;

	switch (vb.get_channel_compression(channel)) {
		case VoxelBuffer::COMPRESSION_UNIFORM:
			// No gradients!
			return Vector3f();

		case VoxelBuffer::COMPRESSION_NONE: {
			switch (vb.get_channel_depth(channel)) {
				case VoxelBuffer::DEPTH_8_BIT:
					return get_interpolated_raw_sdf_gradient_4x4x4_p111_t<int8_t>(vb, pf);

				case VoxelBuffer::DEPTH_16_BIT:
					return get_interpolated_raw_sdf_gradient_4x4x4_p111_t<int16_t>(vb, pf);

				case VoxelBuffer::DEPTH_32_BIT:
					return get_interpolated_raw_sdf_gradient_4x4x4_p111_t<float>(vb, pf);

				default:
					ZN_PRINT_ERROR("Unhandled depth");
					return Vector3f();
			}
		} break;

		default:
			ZN_PRINT_ERROR("Unhandled compression");
			return Vector3f();
	}
}

Vector3f get_interpolated_raw_sdf_gradient(const VoxelData &vd, const Vector3 position) {
	ZN_PROFILE_SCOPE();

	const Vector3i p00 = to_vec3i(math::floor(position));
	const Vector3f pf = to_vec3f(position - to_vec3(p00));

	const VoxelBuffer::ChannelId channel = VoxelBuffer::CHANNEL_SDF;
	VoxelBuffer vb(VoxelBuffer::ALLOCATOR_POOL);
	vb.create(Vector3i(4, 4, 4));
	vd.copy(p00 - Vector3i(1, 1, 1), vb, (1 << channel), false);
	return get_interpolated_raw_sdf_gradient_4x4x4_p111(vb, pf);
}

Ref<VoxelRaycastResult> raycast_sdf(
		const VoxelData &voxel_data,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint8_t binary_search_iterations,
		const bool normal_enabled
) {
	// TODO Implement reverse raycast? (going from inside ground to air, could be useful for undigging)

	// TODO Optimization: voxel raycast uses `get_voxel` which is the slowest, but could be made faster.
	// Instead, do a broad-phase on blocks. If a block's voxels need to be parsed, get all positions the ray could go
	// through in that block, then query them all at once (better for bulk processing without going again through
	// locking and data structures, and allows SIMD). Then check results in order.
	// If no hit is found, carry on with next blocks.

	struct RaycastPredicate {
		const VoxelData &data;

		bool operator()(const VoxelRaycastState &rs) {
			// This is not particularly optimized, but runs fast enough for player raycasts
			VoxelSingleValue defval;
			defval.f = constants::SDF_FAR_OUTSIDE;
			const VoxelSingleValue v = data.get_voxel(rs.hit_position, VoxelBuffer::CHANNEL_SDF, defval);
			return v.f < 0;
		}
	};

	Ref<VoxelRaycastResult> res;

	// We use grid-raycast as a middle-phase to roughly detect where the hit will be
	RaycastPredicate predicate = { voxel_data };
	Vector3i hit_pos;
	Vector3i prev_pos;
	float hit_distance;
	float hit_distance_prev;
	// Voxels polygonized using marching cubes influence a region centered on their lower corner,
	// and extend up to 0.5 units in all directions.
	//
	//   o--------o--------o
	//   | A      |     B  |  Here voxel B is full, voxels A, C and D are empty.
	//   |       xxx       |  Matter will show up at the lower corner of B due to interpolation.
	//   |     xxxxxxx     |
	//   o---xxxxxoxxxxx---o
	//   |     xxxxxxx     |
	//   |       xxx       |
	//   | C      |     D  |
	//   o--------o--------o
	//
	// `voxel_raycast` operates on a discrete grid of cubic voxels, so to account for the smooth interpolation,
	// we may offset the ray so that cubes act as if they were centered on the filtered result.
	const Vector3 offset(0.5, 0.5, 0.5);
	if (voxel_raycast_until_exit(
				ray_origin + offset,
				ray_dir,
				predicate,
				max_distance,
				VoxelRaycastBoxExit(voxel_data.get_bounds(), ray_dir),
				hit_pos,
				prev_pos,
				hit_distance,
				hit_distance_prev
		)) {
		// Approximate surface

		float d = hit_distance;

		if (binary_search_iterations > 0) {
			// This is not particularly optimized, but runs fast enough for player raycasts
			struct VolumeSampler {
				const VoxelData &data;

				inline float operator()(const Vector3i &pos) const {
					VoxelSingleValue defval;
					defval.f = constants::SDF_FAR_OUTSIDE;
					const VoxelSingleValue value = data.get_voxel(pos, VoxelBuffer::CHANNEL_SDF, defval);
					return value.f;
				}
			};

			VolumeSampler sampler{ voxel_data };
			d = hit_distance_prev +
					approximate_distance_to_isosurface_binary_search(
							sampler,
							ray_origin + ray_dir * hit_distance_prev,
							ray_dir,
							hit_distance - hit_distance_prev,
							binary_search_iterations
					);
		}

		res.instantiate();
		res->position = hit_pos;
		res->previous_position = prev_pos;
		res->distance_along_ray = d;
		const Vector3 hit_pos_f = ray_origin + ray_dir * d;

		if (normal_enabled) {
			const Vector3f gradient = get_interpolated_raw_sdf_gradient(voxel_data, hit_pos_f);
			res->normal = to_vec3(math::normalized(gradient));
		}
	}

	return res;
}

Ref<VoxelRaycastResult> raycast_blocky(
		const VoxelData &voxel_data,
		const VoxelMesherBlocky &mesher,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint32_t p_collision_mask
) {
	struct RaycastPredicateBlocky {
		const VoxelData &data;
		const blocky::BakedLibrary &baked_data;
		const uint32_t collision_mask;
		const Vector3 p_from;
		const Vector3 p_to;
		Vector3 &hit_position;
		Vector3 &hit_normal;

		bool operator()(const VoxelRaycastState &rs) {
			VoxelSingleValue defval;
			defval.i = 0;
			const int v = data.get_voxel(rs.hit_position, VoxelBuffer::CHANNEL_TYPE, defval).i;

			if (baked_data.has_model(v) == false) {
				return false;
			}

			const blocky::BakedModel &model = baked_data.models[v];
			if ((model.box_collision_mask & collision_mask) == 0) {
				return false;
			}

			// Boxes are in no particular order, so all of them must be checked to find the nearest hit
			bool hit = false;
			real_t nearest_distance_sq = 0;

			for (const AABB &aabb : model.box_collision_aabbs) {
				Vector3 box_hit_position;
				Vector3 box_hit_normal;
				if (!AABB(aabb.position + rs.hit_position, aabb.size)
							 .intersects_segment(p_from, p_to, &box_hit_position, &box_hit_normal)) {
					continue;
				}
				const real_t distance_sq = p_from.distance_squared_to(box_hit_position);
				if (!hit || distance_sq < nearest_distance_sq) {
					hit = true;
					nearest_distance_sq = distance_sq;
					hit_position = box_hit_position;
					hit_normal = box_hit_normal;
				}
			}

			return hit;
		}
	};

	Ref<VoxelRaycastResult> res;

	Ref<VoxelBlockyLibraryBase> library_ref = mesher.get_library();
	if (library_ref.is_null()) {
		return res;
	}

	Vector3 hit_pos;
	Vector3 hit_normal;

	RaycastPredicateBlocky predicate{
		voxel_data, //
		library_ref->get_baked_data(), //
		p_collision_mask, //
		ray_origin, //
		ray_origin + ray_dir * max_distance, //
		hit_pos, //
		hit_normal //
	};

	float hit_distance;
	float hit_distance_prev;
	Vector3i hit_voxel_pos;
	Vector3i prev_voxel_pos;

	// Voxels outside of the bounds have the value 0. That is usually air, but its model can have collision boxes too.
	const blocky::BakedLibrary &baked_data = predicate.baked_data;
	const bool can_hit_outside = baked_data.has_model(0) &&
			(baked_data.models[0].box_collision_mask & p_collision_mask) != 0 &&
			baked_data.models[0].box_collision_aabbs.size() > 0;
	const VoxelRaycastBoxExit box_exit =
			can_hit_outside ? VoxelRaycastBoxExit() : VoxelRaycastBoxExit(voxel_data.get_bounds(), ray_dir);

	if (zylann::voxel_raycast_until_exit(
				ray_origin,
				ray_dir,
				predicate,
				max_distance,
				box_exit,
				hit_voxel_pos,
				prev_voxel_pos,
				hit_distance,
				hit_distance_prev
		)) {
		// const Vector3 cube_hit_pos = ray_origin + ray_dir * hit_distance;

		res.instantiate();
		res->position = hit_voxel_pos;
		res->previous_position = prev_voxel_pos;
		// TODO Might have to break compat some day so `position` becomes the actual hit position,
		// instead of having to use that distance
		res->distance_along_ray = hit_pos.distance_to(ray_origin);
		res->normal = hit_normal;
	}

	return res;
}

Ref<VoxelRaycastResult> raycast_nonzero(
		const VoxelData &voxel_data,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint8_t p_channel
) {
	struct RaycastPredicateColor {
		const VoxelData &data;
		const uint8_t channel;

		bool operator()(const VoxelRaycastState &rs) const {
			VoxelSingleValue defval;
			defval.i = 0;
			const uint64_t v = data.get_voxel(rs.hit_position, channel, defval).i;
			return v != 0;
		}
	};

	Ref<VoxelRaycastResult> res;

	RaycastPredicateColor predicate{ voxel_data, p_channel };

	float hit_distance;
	float hit_distance_prev;
	Vector3i hit_pos;
	Vector3i prev_pos;

	if (zylann::voxel_raycast_until_exit(
				ray_origin,
				ray_dir,
				predicate,
				max_distance,
				VoxelRaycastBoxExit(voxel_data.get_bounds(), ray_dir),
				hit_pos,
				prev_pos,
				hit_distance,
				hit_distance_prev
		)) {
		res.instantiate();
		res->position = hit_pos;
		res->previous_position = prev_pos;
		res->distance_along_ray = hit_distance;
		// From the hit voxel towards the voxel the ray came from, so it points away from the surface
		res->normal = to_vec3(prev_pos - hit_pos);
	}

	return res;
}

Ref<VoxelRaycastResult> raycast_generic(
		const VoxelData &voxel_data,
		const Ref<VoxelMesher> mesher,
		const Vector3 ray_origin,
		const Vector3 ray_dir,
		const float max_distance,
		const uint32_t p_collision_mask,
		const uint8_t binary_search_iterations,
		const bool normal_enabled
) {
	using namespace zylann::godot;

	Ref<VoxelRaycastResult> res;

	Ref<VoxelMesherBlocky> mesher_blocky;
	Ref<VoxelMesherCubes> mesher_cubes;

	if (try_get_as(mesher, mesher_blocky)) {
		res = raycast_blocky(voxel_data, **mesher_blocky, ray_origin, ray_dir, max_distance, p_collision_mask);

	} else if (try_get_as(mesher, mesher_cubes)) {
		res = raycast_nonzero(voxel_data, ray_origin, ray_dir, max_distance, VoxelBuffer::CHANNEL_COLOR);

	} else {
		res = raycast_sdf(voxel_data, ray_origin, ray_dir, max_distance, binary_search_iterations, normal_enabled);
	}

	return res;
}

Ref<VoxelRaycastResult> raycast_generic_world(
		const VoxelData &voxel_data,
		const Ref<VoxelMesher> mesher,
		const Transform3D &to_world,
		const Vector3 ray_origin_world,
		const Vector3 ray_dir_world,
		const float max_distance_world,
		const uint32_t p_collision_mask,
		const uint8_t binary_search_iterations,
		const bool normal_enabled
) {
	ZN_PROFILE_SCOPE();

	// TODO Implement broad-phase on blocks to minimize locking and increase performance

	// TODO Optimization: voxel raycast uses `get_voxel` which is the slowest, but could be made faster.
	// See `VoxelToolLodTerrain` for information about how to implement improvements.

	// TODO Switch to "from/to" parameters instead of "from/dir/distance"

	// `voxel_raycast` does not go further. Larger distances could overflow in calculations below, or become NaN.
	const float distance_limit = VOXEL_RAYCAST_DISTANCE_LIMIT;
	float distance_world = max_distance_world;
	if (distance_world > distance_limit) {
		distance_world = distance_limit;
	} else if (distance_world < -distance_limit) {
		distance_world = -distance_limit;
	}

	const Vector3 ray_end_world = ray_origin_world + ray_dir_world * distance_world;

	const Transform3D to_local = to_world.affine_inverse();

	const Vector3 pos0_local = to_local.xform(ray_origin_world);
	const Vector3 pos1_local = to_local.xform(ray_end_world);

	const float max_distance_local_sq = pos0_local.distance_squared_to(pos1_local);
	if (max_distance_local_sq < 0.000001f) {
		return Ref<VoxelRaycastResult>();
	}
	const float max_distance_local = Math::sqrt(max_distance_local_sq);
	const Vector3 dir_local = (pos1_local - pos0_local) / max_distance_local;

	Ref<VoxelRaycastResult> res = raycast_generic(
			voxel_data,
			mesher,
			pos0_local,
			dir_local,
			max_distance_local,
			p_collision_mask,
			binary_search_iterations,
			normal_enabled
	);

	if (res.is_valid()) {
		const float to_world_scale = ray_origin_world.distance_to(ray_end_world) / max_distance_local;

		res->distance_along_ray = res->distance_along_ray * to_world_scale;

		if (normal_enabled) {
			// Normals transform with the inverse transpose of the basis, so they stay perpendicular to the surface when
			// the scale is not uniform. `xform_inv` multiplies by the transpose.
			res->normal = to_local.basis.xform_inv(res->normal).normalized();
		} else {
			res->normal = Vector3();
		}
	}

	return res;
}

bool VoxelBoxRay::set(const Vector3 p_origin, const Vector3 p_direction, const float p_max_distance) {
	// Same limit as in `raycast_generic_world`
	const double limit = VOXEL_RAYCAST_DISTANCE_LIMIT;
	const double distance = math::clamp(static_cast<double>(p_max_distance), -limit, limit);
	origin = Vector3d(p_origin.x, p_origin.y, p_origin.z);
	const Vector3d motion = Vector3d(p_direction.x, p_direction.y, p_direction.z) * distance;
	max_distance = math::length(motion);
	if (!(max_distance > 0.0)) {
		return false;
	}
	direction = motion / max_distance;
	return true;
}

bool VoxelBoxLocalRay::set(const VoxelBoxRay &ray, const Transform3D &to_world) {
	FixedArray<Vector3d, 3> axes;
	double lengths_product = 1.0;
	for (unsigned int axis = 0; axis < axes.size(); ++axis) {
		const Vector3 column = to_world.basis.get_column(axis);
		axes[axis] = Vector3d(column.x, column.y, column.z);
		lengths_product *= math::length(axes[axis]);
	}
	world_normals[0] = math::cross(axes[1], axes[2]);
	world_normals[1] = math::cross(axes[2], axes[0]);
	world_normals[2] = math::cross(axes[0], axes[1]);
	const double determinant = math::dot(axes[0], world_normals[0]);
	// A flat node that was turned after being scaled is not exactly flat anymore, due to rounding.
	// Written so it also fails with NaN.
	if (!(Math::abs(determinant) > 0.000001 * lengths_product) || !to_world.is_finite()) {
		return false;
	}
	const Vector3d position = ray.origin - Vector3d(to_world.origin.x, to_world.origin.y, to_world.origin.z);
	for (unsigned int axis = 0; axis < axes.size(); ++axis) {
		world_normals[axis] /= determinant;
		origin[axis] = math::dot(world_normals[axis], position);
		direction[axis] = math::dot(world_normals[axis], ray.direction);
		if (Math::abs(direction[axis]) < 1e-100) {
			// Would become infinite when dividing by it
			direction[axis] = 0.0;
		}
	}
	return true;
}

namespace {

struct BoxRayCrossing {
	double enter = -std::numeric_limits<double>::infinity();
	double exit = std::numeric_limits<double>::infinity();
	// Axis of the side through which the ray enters
	unsigned int axis = 0;
};

// Returns false if the line of the ray doesn't touch the box. Distances may be negative.
bool get_box_ray_crossing(
		const VoxelBoxLocalRay &ray,
		const Vector3d box_min,
		const Vector3d box_max,
		BoxRayCrossing &out_crossing
) {
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const double position = ray.origin[axis];
		const double direction = ray.direction[axis];
		if (direction == 0.0) {
			if (position < box_min[axis] || position > box_max[axis]) {
				return false;
			}
			continue;
		}
		const double near_side = direction > 0.0 ? box_min[axis] : box_max[axis];
		const double far_side = direction > 0.0 ? box_max[axis] : box_min[axis];
		// The same formula as for crossing voxels, so rays can't slip between two cubes
		const double enter = (near_side - position) / direction;
		const double exit = (far_side - position) / direction;
		if (enter > out_crossing.enter) {
			out_crossing.enter = enter;
			out_crossing.axis = axis;
		}
		out_crossing.exit = math::min(out_crossing.exit, exit);
	}
	return out_crossing.enter <= out_crossing.exit;
}

Vector3d get_box_min(const Box3i &box) {
	return Vector3d(box.position.x, box.position.y, box.position.z);
}

Vector3d get_box_max(const Box3i &box) {
	return get_box_min(box) + Vector3d(box.size.x, box.size.y, box.size.z);
}

// Goes through voxels from one distance along the ray to another. Like `voxel_raycast`, it starts with the second voxel,
// and crosses Z before Y before X if they are equally far. Distances don't add up, so they are also right after many
// voxels.
template <typename FPredicate> // f(position, previous_position) -> bool
bool raycast_boxes_voxels(
		const VoxelBoxLocalRay &ray,
		const double begin_distance,
		const double end_distance,
		const VoxelRaycastBoxExit &box_exit,
		FPredicate predicate
) {
	Vector3i position;
	Vector3i step;
	// Coordinate of the next side on each axis, and the distance along the ray where it is crossed
	Vector3d sides;
	Vector3d distances(std::numeric_limits<double>::infinity());

	for (unsigned int axis = 0; axis < 3; ++axis) {
		const double begin = ray.origin[axis] + ray.direction[axis] * begin_distance;
		if (ray.direction[axis] < 0.0) {
			// On a side, the ray is in the voxel it goes to
			sides[axis] = Math::ceil(begin) - 1.0;
			position[axis] = static_cast<int>(sides[axis]);
			step[axis] = -1;
		} else {
			sides[axis] = Math::floor(begin) + 1.0;
			position[axis] = static_cast<int>(sides[axis]) - 1;
			step[axis] = ray.direction[axis] > 0.0 ? 1 : 0;
		}
		if (step[axis] != 0) {
			distances[axis] = (sides[axis] - ray.origin[axis]) / ray.direction[axis];
		}
	}

	while (true) {
		unsigned int axis;
		if (distances.x < distances.y) {
			axis = distances.x < distances.z ? 0 : 2;
		} else {
			axis = distances.y < distances.z ? 1 : 2;
		}
		if (distances[axis] > end_distance) {
			return false;
		}
		const Vector3i previous_position = position;
		position[axis] += step[axis];
		sides[axis] += step[axis];
		distances[axis] = (sides[axis] - ray.origin[axis]) / ray.direction[axis];
		if (box_exit.has_exited(position)) {
			return false;
		}
		if (predicate(position, previous_position)) {
			return true;
		}
	}
}

// Finds the nearest collision box of one voxel
bool raycast_boxes_model(
		const VoxelBoxLocalRay &ray,
		Span<const AABB> boxes,
		const Vector3i position,
		const double max_distance,
		VoxelBoxRayHit &out_hit
) {
	const Vector3d voxel_min(position.x, position.y, position.z);
	BoxRayCrossing nearest;
	bool hit = false;
	for (const AABB &box : boxes) {
		const Vector3d box_min = voxel_min + Vector3d(box.position.x, box.position.y, box.position.z);
		const Vector3d box_max = box_min + Vector3d(box.size.x, box.size.y, box.size.z);
		BoxRayCrossing crossing;
		if (get_box_ray_crossing(ray, box_min, box_max, crossing) && crossing.exit >= 0.0 &&
			crossing.enter <= max_distance && (!hit || crossing.enter < nearest.enter)) {
			nearest = crossing;
			hit = true;
		}
	}
	if (!hit) {
		return false;
	}
	if (nearest.enter < 0.0) {
		out_hit.distance = 0.0;
		out_hit.normal = Vector3();
	} else {
		out_hit.distance = nearest.enter;
		// Against the ray
		const Vector3d normal = ray.world_normals[nearest.axis];
		const double length = math::length(normal) * (ray.direction[nearest.axis] > 0.0 ? -1.0 : 1.0);
		out_hit.normal = Vector3(normal.x / length, normal.y / length, normal.z / length);
	}
	return true;
}

struct BoxesPredicate {
	const VoxelData &voxel_data;
	const VoxelBoxShapes &shapes;
	const VoxelBoxLocalRay &ray;
	const double max_distance;
	const uint32_t collision_mask;
	const bool zero_is_air;
	VoxelBoxRayHit &hit;

	bool operator()(const Vector3i position, const Vector3i previous_position) const {
		VoxelSingleValue defval;
		defval.i = 0;
		const uint64_t value = voxel_data.get_voxel(position, shapes.channel, defval).i;
		if (value == 0 && zero_is_air) {
			return false;
		}
		const AABB cube(Vector3(), Vector3(1, 1, 1));
		Span<const AABB> boxes(&cube, 1);
		if (shapes.library.is_valid()) {
			const blocky::BakedLibrary &baked_data = shapes.library->get_baked_data();
			if (!baked_data.has_model(value)) {
				return false;
			}
			const blocky::BakedModel &model = baked_data.models[value];
			if ((model.box_collision_mask & collision_mask) == 0) {
				return false;
			}
			boxes = to_span_const(model.box_collision_aabbs);
		}
		if (!raycast_boxes_model(ray, boxes, position, max_distance, hit)) {
			return false;
		}
		hit.position = position;
		hit.previous_position = previous_position;
		return true;
	}
};

} // namespace

bool VoxelBoxLocalRay::enters_box(const Box3i &box, const double max_distance, double &out_distance) const {
	BoxRayCrossing crossing;
	if (!get_box_ray_crossing(*this, get_box_min(box), get_box_max(box), crossing) || crossing.exit < 0.0 ||
		crossing.enter > max_distance) {
		return false;
	}
	out_distance = math::max(crossing.enter, 0.0);
	return true;
}

bool VoxelBoxShapes::set(const Ref<VoxelMesher> &mesher, bool &out_can_hit) {
	using namespace zylann::godot;
	Ref<VoxelMesherBlocky> mesher_blocky;
	Ref<VoxelMesherCubes> mesher_cubes;
	if (try_get_as(mesher, mesher_blocky)) {
		library = mesher_blocky->get_library();
		channel = VoxelBuffer::CHANNEL_TYPE;
		out_can_hit = library.is_valid();
		return true;
	}
	if (try_get_as(mesher, mesher_cubes)) {
		library.unref();
		channel = VoxelBuffer::CHANNEL_COLOR;
		out_can_hit = true;
		return true;
	}
	return false;
}

Ref<VoxelRaycastResult> make_raycast_result(const VoxelBoxRayHit &hit) {
	Ref<VoxelRaycastResult> result;
	result.instantiate();
	result->position = hit.position;
	result->previous_position = hit.previous_position;
	result->distance_along_ray = hit.distance;
	result->normal = hit.normal;
	return result;
}

bool raycast_boxes_terrain(
		const VoxelData &voxel_data,
		const VoxelBoxShapes &shapes,
		const VoxelBoxLocalRay &ray,
		const double max_distance,
		const double cut_distance,
		const uint32_t collision_mask,
		VoxelBoxRayHit &out_hit
) {
	ZN_PROFILE_SCOPE();
	const double voxels_per_distance = math::length(ray.direction);
	double begin_distance = 0.0;
	double end_distance = math::min(
			max_distance,
			math::min(
					// Collision boxes that are larger than their voxel can be hit before the ray is in the voxel
					cut_distance + 2.0 / voxels_per_distance,
					// Larger terrains would take too long. Same limit as in `voxel_raycast`.
					VOXEL_RAYCAST_DISTANCE_LIMIT / voxels_per_distance
			)
	);

	// Same as in `raycast_blocky`
	bool can_hit_outside = false;
	if (shapes.library.is_valid()) {
		const blocky::BakedLibrary &baked_data = shapes.library->get_baked_data();
		can_hit_outside = baked_data.has_model(0) &&
				(baked_data.models[0].box_collision_mask & collision_mask) != 0 &&
				baked_data.models[0].box_collision_aabbs.size() > 0;
	}
	VoxelRaycastBoxExit box_exit;
	if (can_hit_outside) {
		// Positions are integers, and must remain far from their limits
		const double max_coordinate = 1 << 30;
		for (unsigned int axis = 0; axis < 3; ++axis) {
			if (Math::abs(ray.origin[axis]) > max_coordinate) {
				return false;
			}
		}
	} else {
		const Box3i bounds = voxel_data.get_bounds();
		if (!ray.enters_box(bounds.padded(1), end_distance, begin_distance)) {
			return false;
		}
		box_exit = VoxelRaycastBoxExit(bounds, ray.direction);
	}
	return raycast_boxes_voxels(
			ray,
			begin_distance,
			end_distance,
			box_exit,
			BoxesPredicate{ voxel_data, shapes, ray, max_distance, collision_mask, false, out_hit }
	);
}

bool raycast_boxes_volume(
		const VoxelData &voxel_data,
		const Box3i &used_box,
		const VoxelBoxShapes &shapes,
		const VoxelBoxLocalRay &ray,
		const double max_distance,
		const uint32_t collision_mask,
		VoxelBoxRayHit &out_hit
) {
	ZN_PROFILE_SCOPE();
	double begin_distance;
	// Starts in the air around the voxels, or at the origin of the ray if that is closer. So the first voxel is never one
	// that could be hit, and the previous voxel is right also outside of the box.
	if (used_box.is_empty() || !ray.enters_box(used_box.padded(1), max_distance, begin_distance)) {
		return false;
	}
	return raycast_boxes_voxels(
			ray,
			begin_distance,
			max_distance,
			VoxelRaycastBoxExit(used_box, ray.direction),
			BoxesPredicate{ voxel_data, shapes, ray, max_distance, collision_mask, true, out_hit }
	);
}

} // namespace zylann::voxel
