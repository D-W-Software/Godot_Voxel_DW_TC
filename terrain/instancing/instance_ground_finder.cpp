#include "instance_ground_finder.h"
#include "../../constants/cube_tables.h"
#include "../../meshers/blocky/blocky_model_bounds.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/io/log.h"
#include "../../util/math/box3i_areas.h"
#include "../../util/math/conv.h"
#include "../../util/profiling.h"

namespace zylann::voxel {

namespace {

const int CHUNK_SIZE_PO2 = 4;
// Limits memory usage when the edited area is very large
const unsigned int MAX_CHUNKS = 2048;

// Positions are rounded when they are saved, relatively to the size of their block
const float SURFACE_MARGIN = 0.01f;
// Directions are rounded more, which matters when instances are far from the surface
const float OFFSET_MARGIN_RATIO = 0.02f;
const float POSITION_PRECISION = 2.5e-7f;

// The normalized up direction must differ at least by this from the direction of a side to be above or below
const real_t MIN_VERTICAL_DOT = 0.1f;

// Limits how many chunks are searched for models that are too large, around each chunk with instances
const uint64_t MAX_CHUNKS_NEAR_TOO_LARGE_MODEL = 512;
// Limits memory usage when the edited area is very large
const unsigned int MAX_CHUNK_RESULTS = 1 << 16;

bool has_oversized_bounds(const Vector3f bounds_min, const Vector3f bounds_max) {
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		if (bounds_min[axis] < -SURFACE_MARGIN || bounds_max[axis] > 1.f + SURFACE_MARGIN) {
			return true;
		}
	}
	return false;
}

float get_distance_to_segment_squared(const Vector3f p, const Vector3f a, const Vector3f b) {
	const Vector3f ab = b - a;
	const Vector3f ap = p - a;
	return math::length_squared(ap - ab * math::clamp(math::dot(ap, ab) / math::length_squared(ab), 0.f, 1.f));
}

bool is_near_triangle(
		const Vector3f p,
		const Vector3f a,
		const Vector3f b,
		const Vector3f c,
		const float max_distance
) {
	const Vector3f normal = math::cross(b - a, c - a);
	const float normal_length_squared = math::length_squared(normal);
	if (normal_length_squared == 0.f) {
		// Not visible
		return false;
	}
	const float max_distance_squared = max_distance * max_distance;
	if (math::dot(math::cross(b - a, p - a), normal) >= 0.f && math::dot(math::cross(c - b, p - b), normal) >= 0.f &&
		math::dot(math::cross(a - c, p - c), normal) >= 0.f) {
		return math::squared(math::dot(p - a, normal)) <= max_distance_squared * normal_length_squared;
	}
	return get_distance_to_segment_squared(p, a, b) <= max_distance_squared ||
			get_distance_to_segment_squared(p, b, c) <= max_distance_squared ||
			get_distance_to_segment_squared(p, c, a) <= max_distance_squared;
}

} // namespace

InstanceGroundFinder::InstanceGroundFinder(const VoxelData &data, const Ref<VoxelMesher> &mesher) : _data(data) {
	if (mesher.is_null() || (mesher->get_used_channels_mask() & (1 << VoxelBuffer::CHANNEL_SDF)) != 0) {
		_mode = MODE_SDF;
		return;
	}

	Ref<VoxelMesherBlocky> mesher_blocky = mesher;
	if (mesher_blocky.is_valid()) {
		_library = mesher_blocky->get_library();
		if (_library.is_null()) {
			return;
		}
		_channel = VoxelBuffer::CHANNEL_TYPE;

		RWLockRead rlock(_library->get_baked_data_rw_lock());
		const blocky::BakedLibrary &baked_data = _library->get_baked_data();
		if (baked_data.models.size() == 0) {
			// Not baked
			return;
		}
		_models_bounds_min = baked_data.models_bounds_min;
		_models_bounds_max = baked_data.models_bounds_max;
		_has_oversized_models = has_oversized_bounds(_models_bounds_min, _models_bounds_max);
		_has_too_large_models = baked_data.has_too_large_models;
		_too_large_models_bounds_min = baked_data.too_large_models_bounds_min;
		_too_large_models_bounds_max = baked_data.too_large_models_bounds_max;
		_mode = MODE_BLOCKY;
		return;
	}

	Ref<VoxelMesherCubes> mesher_cubes = mesher;
	if (mesher_cubes.is_valid()) {
		_mode = MODE_CUBES;
		_channel = VoxelBuffer::CHANNEL_COLOR;
	}
}

Box3i InstanceGroundFinder::get_affected_box(const Box3i edited_box, const unsigned int lod_index) const {
	if (_mode != MODE_BLOCKY && _mode != MODE_CUBES) {
		return edited_box;
	}
	// The surface can be on the border of its voxel, so there is always one more voxel on each side
	const Vector3f margin(SURFACE_MARGIN, SURFACE_MARGIN, SURFACE_MARGIN);
	const float lod_voxel_size = 1 << lod_index;
	// Scaled before rounding, because the surface can be in the middle of a voxel of the mesh
	return Box3i::from_min_max(
			edited_box.position + math::floor_to_int((_models_bounds_min - margin) * lod_voxel_size),
			edited_box.position + edited_box.size + math::floor_to_int((_models_bounds_max + margin) * lod_voxel_size)
	);
}

bool InstanceGroundFinder::is_floating(
		const Vector3 position,
		const Vector3 up,
		const Vector3i origin,
		const unsigned int lod_index,
		const Box3i edited_box
) {
	if (_mode != MODE_BLOCKY && _mode != MODE_CUBES) {
		return false;
	}

	const unsigned int lod_voxel_size = 1 << lod_index;

	// Places where the surface can be
	struct Candidate {
		Vector3 position;
		Vector3 up;
	};
	FixedArray<Candidate, 6> candidates;
	unsigned int candidate_count = 0;
	{
		FixedArray<float, 3> distances;
		fill(distances, 0.f);
		unsigned int distance_count = 1;
		if (_placement.is_offset_known) {
			distances[0] = _placement.offset;
		} else {
			distances[1] = 0.5f * lod_voxel_size;
			distances[2] = 0.95f * lod_voxel_size;
			distance_count = 3;
		}

		const Vector3 normalized_up = up.normalized();
		const unsigned int direction_count = _placement.can_be_flipped ? 2 : 1;
		for (unsigned int direction_index = 0; direction_index < direction_count; ++direction_index) {
			const Vector3 direction = direction_index == 0 ? normalized_up : -normalized_up;
			for (unsigned int i = 0; i < distance_count; ++i) {
				candidates[candidate_count] = { position - distances[i] * direction, direction };
				++candidate_count;
			}
		}
	}

	const Box3i affected_box = get_affected_box(edited_box, lod_index);
	bool is_affected = false;
	for (unsigned int i = 0; i < candidate_count; ++i) {
		is_affected = is_affected || affected_box.contains(origin + math::floor_to_int(candidates[i].position));
	}
	if (!is_affected) {
		return false;
	}

	const float max_coordinate =
			math::max(Math::abs(position.x), math::max(Math::abs(position.y), Math::abs(position.z)));
	const float margin = SURFACE_MARGIN * lod_voxel_size + OFFSET_MARGIN_RATIO * Math::abs(_placement.offset) +
			POSITION_PRECISION * max_coordinate;

	for (unsigned int i = 0; i < candidate_count; ++i) {
		const Candidate &candidate = candidates[i];
		if (is_touching_ground(candidate.position, candidate.up, origin, lod_voxel_size, margin)) {
			return false;
		}
		// Voxels of the mesh are larger than those of the terrain, so they can differ. Having ground in one is enough.
		if (lod_index > 0 && is_touching_ground(candidate.position, candidate.up, origin, 1, margin)) {
			return false;
		}
		if (is_touching_oversized_model(candidate.position, origin, lod_voxel_size, margin)) {
			return false;
		}
	}

	if (_has_too_large_models) {
		for (unsigned int i = 0; i < candidate_count; ++i) {
			if (is_near_too_large_model(origin + math::floor_to_int(candidates[i].position), lod_index)) {
				ZN_PRINT_WARNING_ONCE(
						"The library has models that are too large to tell precisely which instances are on them. "
						"Instances near such models are kept when the terrain is edited, even without ground. "
						"See the documentation of VoxelInstancer."
				);
				return false;
			}
		}
	}

	return true;
}

bool InstanceGroundFinder::is_touching_ground(
		const Vector3 surface_position,
		const Vector3 up,
		const Vector3i origin,
		const unsigned int voxel_size,
		const float margin
) {
	const Vector3 scaled_position = surface_position / static_cast<real_t>(voxel_size);
	const Vector3i base_voxel = math::floor_to_int(scaled_position);
	const real_t scaled_margin = math::min(margin / voxel_size, 0.49f);

	// Range of voxels touching the position. If there are two along an axis, the position is on the side between them
	Vector3i min_voxel = base_voxel;
	Vector3i max_voxel = base_voxel;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const real_t f = scaled_position[axis] - base_voxel[axis];
		if (f < scaled_margin) {
			--min_voxel[axis];
		} else if (f > 1.f - scaled_margin) {
			++max_voxel[axis];
		}
	}

	Vector3i voxel;
	for (voxel.z = min_voxel.z; voxel.z <= max_voxel.z; ++voxel.z) {
		for (voxel.x = min_voxel.x; voxel.x <= max_voxel.x; ++voxel.x) {
			for (voxel.y = min_voxel.y; voxel.y <= max_voxel.y; ++voxel.y) {
				uint32_t value;
				// LODs use the voxel at the lowest corner
				if (!try_get_voxel(origin + voxel * static_cast<int>(voxel_size), value)) {
					return true;
				}
				const VoxelInfo &info = get_voxel_info(value);
				if (info.is_empty) {
					continue;
				}

				Vector3 direction_to_voxel;
				uint8_t touched_sides_mask = 0;
				for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
					if (min_voxel[axis] == max_voxel[axis]) {
						continue;
					}
					static constexpr uint8_t s_negative_sides[3] = { Cube::SIDE_NEGATIVE_X,
																	 Cube::SIDE_NEGATIVE_Y,
																	 Cube::SIDE_NEGATIVE_Z };
					static constexpr uint8_t s_positive_sides[3] = { Cube::SIDE_POSITIVE_X,
																	 Cube::SIDE_POSITIVE_Y,
																	 Cube::SIDE_POSITIVE_Z };
					if (voxel[axis] == min_voxel[axis]) {
						direction_to_voxel[axis] = -1;
						touched_sides_mask |= 1 << s_positive_sides[axis];
					} else {
						direction_to_voxel[axis] = 1;
						touched_sides_mask |= 1 << s_negative_sides[axis];
					}
				}

				const real_t vertical_dot = direction_to_voxel.dot(up);
				if (touched_sides_mask == 0 || vertical_dot < -MIN_VERTICAL_DOT) {
					// In the voxel, or on it
					return true;
				}
				if (info.is_fluid && vertical_dot < MIN_VERTICAL_DOT) {
					// On the surface of a fluid, between two voxels of it
					uint32_t opposite_value;
					const Vector3i opposite_voxel = min_voxel + max_voxel - voxel;
					if (!try_get_voxel(origin + opposite_voxel * static_cast<int>(voxel_size), opposite_value) ||
						get_voxel_info(opposite_value).is_fluid) {
						return true;
					}
				}
				// The voxel is beside or above the instance. That is ground too, because instances do not have to point
				// away from their surface. But an instance is not attached to the water or the plant around it.
				if (info.is_fluid) {
					continue;
				}
				if ((touched_sides_mask & ~info.empty_sides_mask) != 0) {
					return true;
				}
				// Nothing is on that side, but the instance can be in the voxel, on a face very near to it
				if (_mode == MODE_BLOCKY &&
					is_touching_inner_triangles(value, to_vec3f(scaled_position - Vector3(voxel)), scaled_margin)) {
					return true;
				}
			}
		}
	}

	return false;
}

bool InstanceGroundFinder::is_touching_oversized_model(
		const Vector3 surface_position,
		const Vector3i origin,
		const unsigned int voxel_size,
		const float margin
) {
	if (!_has_oversized_models) {
		return false;
	}

	const Vector3 scaled_position = surface_position / static_cast<real_t>(voxel_size);
	const float scaled_margin = margin / voxel_size;

	// Range of voxels with a model that can reach the position
	const Vector3 scaled_margins(scaled_margin, scaled_margin, scaled_margin);
	const Vector3i min_voxel = math::ceil_to_int(scaled_position - to_vec3(_models_bounds_max) - scaled_margins);
	const Vector3i max_voxel = math::floor_to_int(scaled_position - to_vec3(_models_bounds_min) + scaled_margins);

	Vector3i voxel;
	for (voxel.z = min_voxel.z; voxel.z <= max_voxel.z; ++voxel.z) {
		for (voxel.x = min_voxel.x; voxel.x <= max_voxel.x; ++voxel.x) {
			for (voxel.y = min_voxel.y; voxel.y <= max_voxel.y; ++voxel.y) {
				uint32_t value;
				if (!try_get_voxel(origin + voxel * static_cast<int>(voxel_size), value)) {
					return true;
				}
				const VoxelInfo &info = get_voxel_info(value);
				if (!info.is_oversized) {
					continue;
				}
				const Vector3f p = to_vec3f(scaled_position - Vector3(voxel));
				bool is_inside = true;
				for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
					is_inside = is_inside && p[axis] >= info.bounds_min[axis] - scaled_margin &&
							p[axis] <= info.bounds_max[axis] + scaled_margin;
				}
				if (is_inside) {
					return true;
				}
			}
		}
	}

	return false;
}

bool InstanceGroundFinder::is_near_too_large_model(const Vector3i position, const unsigned int lod_index) {
	if (lod_index != _chunks_near_too_large_models_lod_index) {
		_chunks_near_too_large_models.clear();
		_chunks_near_too_large_models_lod_index = lod_index;
	}
	const Vector3i chunk_position = position >> CHUNK_SIZE_PO2;
	const auto it = _chunks_near_too_large_models.find(chunk_position);
	if (it != _chunks_near_too_large_models.end()) {
		return it->second;
	}

	ZN_PROFILE_SCOPE();

	// Voxels with a model that can reach the chunk. Computed in floats and limited, because models can have any size.
	const float max_distance = 1 << 28;
	Vector3i distance_before;
	Vector3i distance_after;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		const float lod_voxel_size = 1 << lod_index;
		distance_before[axis] = static_cast<int>(Math::ceil(
				math::min((_too_large_models_bounds_max[axis] + SURFACE_MARGIN) * lod_voxel_size, max_distance)
		));
		distance_after[axis] = static_cast<int>(Math::ceil(
				math::min((SURFACE_MARGIN - _too_large_models_bounds_min[axis]) * lod_voxel_size, max_distance)
		));
	}
	const Vector3i one(1, 1, 1);
	const Vector3i chunk_origin = chunk_position << CHUNK_SIZE_PO2;
	const Box3i voxel_box = Box3i::from_min_max(
			chunk_origin - distance_before - one,
			chunk_origin + Vector3iUtil::create(1 << CHUNK_SIZE_PO2) + distance_after + one
	);
	// There are no models outside of the terrain
	const Box3i clipped_box = voxel_box.clipped(_data.get_bounds());

	bool is_near = false;
	if (!clipped_box.is_empty()) {
		const Box3i chunk_box = clipped_box.downscaled(1 << CHUNK_SIZE_PO2);
		is_near = has_more_cells_than(chunk_box, MAX_CHUNKS_NEAR_TOO_LARGE_MODEL) ||
				!chunk_box.all_cells_match([this](const Vector3i pos) { return !has_too_large_model_in_chunk(pos); });
	}

	if (_chunks_near_too_large_models.size() >= MAX_CHUNK_RESULTS) {
		_chunks_near_too_large_models.clear();
	}
	_chunks_near_too_large_models.insert({ chunk_position, is_near });
	return is_near;
}

bool InstanceGroundFinder::has_too_large_model_in_chunk(const Vector3i chunk_position) {
	const auto it = _chunks_with_too_large_models.find(chunk_position);
	if (it != _chunks_with_too_large_models.end()) {
		return it->second;
	}

	// If it is not loaded, there can be one
	bool has_model = true;
	const VoxelBuffer *chunk = try_get_chunk(chunk_position);

	if (chunk != nullptr) {
		uint32_t last_value = chunk->get_voxel(Vector3i(), _channel);
		has_model = get_voxel_info(last_value).is_too_large;

		if (!has_model && !chunk->is_uniform(_channel)) {
			const Box3i box(Vector3i(), chunk->get_size());
			has_model = !box.all_cells_match([this, chunk, &last_value](const Vector3i pos) {
				const uint32_t value = chunk->get_voxel(pos, _channel);
				if (value == last_value) {
					return true;
				}
				last_value = value;
				return !get_voxel_info(value).is_too_large;
			});
		}
	}

	if (_chunks_with_too_large_models.size() >= MAX_CHUNK_RESULTS) {
		_chunks_with_too_large_models.clear();
	}
	_chunks_with_too_large_models.insert({ chunk_position, has_model });
	return has_model;
}

bool InstanceGroundFinder::is_touching_inner_triangles(
		const uint32_t value,
		const Vector3f position,
		const float margin
) const {
	RWLockRead rlock(_library->get_baked_data_rw_lock());
	const blocky::BakedLibrary &baked_data = _library->get_baked_data();
	if (!baked_data.has_model(value)) {
		return false;
	}
	const blocky::BakedModel::Model &model = baked_data.models[value].model;

	for (unsigned int surface_index = 0; surface_index < model.surface_count; ++surface_index) {
		const blocky::BakedModel::Surface &surface = model.surfaces[surface_index];
		for (unsigned int i = 0; i + 2 < surface.indices.size(); i += 3) {
			if (is_near_triangle(
						position,
						surface.positions[surface.indices[i]],
						surface.positions[surface.indices[i + 1]],
						surface.positions[surface.indices[i + 2]],
						margin
				)) {
				return true;
			}
		}
	}
	return false;
}

const VoxelBuffer *InstanceGroundFinder::try_get_chunk(const Vector3i chunk_position) {
	if (!_has_last_chunk || chunk_position != _last_chunk_position) {
		auto it = _chunks.find(chunk_position);
		if (it == _chunks.end()) {
			ZN_PROFILE_SCOPE_NAMED("Read chunk");
			if (_chunks.size() >= MAX_CHUNKS) {
				_chunks.clear();
			}
			const Vector3i chunk_size = Vector3iUtil::create(1 << CHUNK_SIZE_PO2);
			const Vector3i chunk_origin = chunk_position << CHUNK_SIZE_PO2;
			UniquePtr<VoxelBuffer> chunk;
			if (_data.is_area_loaded(Box3i(chunk_origin, chunk_size))) {
				chunk = make_unique_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
				chunk->create(chunk_size);
				_data.copy(chunk_origin, *chunk, 1 << _channel, false);
			}
			it = _chunks.insert({ chunk_position, std::move(chunk) }).first;
		}
		_last_chunk = it->second.get();
		_last_chunk_position = chunk_position;
		_has_last_chunk = true;
	}

	return _last_chunk;
}

bool InstanceGroundFinder::try_get_voxel(const Vector3i position, uint32_t &out_value) {
	const Vector3i chunk_position = position >> CHUNK_SIZE_PO2;
	const VoxelBuffer *chunk = try_get_chunk(chunk_position);
	if (chunk == nullptr) {
		return false;
	}
	out_value = chunk->get_voxel(position - (chunk_position << CHUNK_SIZE_PO2), _channel);
	return true;
}

const InstanceGroundFinder::VoxelInfo &InstanceGroundFinder::get_voxel_info(const uint32_t value) {
	const auto it = _voxel_infos.find(value);
	if (it != _voxel_infos.end()) {
		return it->second;
	}

	VoxelInfo info;

	if (_mode == MODE_CUBES) {
		if (value != 0) {
			static const VoxelInfo s_cube_info = []() {
				VoxelInfo cube_info;
				cube_info.is_empty = false;
				return cube_info;
			}();
			return s_cube_info;
		}

	} else {
		RWLockRead rlock(_library->get_baked_data_rw_lock());
		const blocky::BakedLibrary &baked_data = _library->get_baked_data();

		if (baked_data.has_model(value) && !baked_data.models[value].empty) {
			const blocky::BakedModel &baked_model = baked_data.models[value];
			info.is_empty = false;
			info.is_fluid = baked_model.fluid_index != blocky::NULL_FLUID_INDEX;
			info.empty_sides_mask = baked_model.model.empty_sides_mask;

			if ((_has_oversized_models || _has_too_large_models) &&
				blocky::try_get_model_bounds(baked_model, info.bounds_min, info.bounds_max)) {
				info.is_oversized = has_oversized_bounds(info.bounds_min, info.bounds_max);
				for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
					info.is_too_large = info.is_too_large || info.bounds_min[axis] < _models_bounds_min[axis] ||
							info.bounds_max[axis] > _models_bounds_max[axis];
				}
			}
		}
	}

	return _voxel_infos.insert({ value, info }).first->second;
}

} // namespace zylann::voxel
