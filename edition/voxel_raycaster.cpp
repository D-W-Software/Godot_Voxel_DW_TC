#include "voxel_raycaster.h"
#include "../meshers/blocky/voxel_blocky_library_base.h"
#include "../storage/voxel_data.h"
#include "../terrain/volume/voxel_volume.h"
#include "../util/containers/std_vector.h"
#include "../util/godot/core/class_db.h"
#include "../util/profiling.h"
#include "../util/string/format.h"
#include "raycast.h"
#include <algorithm>
#include <limits>

namespace zylann::voxel {

namespace {

// Node that the ray may hit
struct RaycastCandidate {
	VoxelNode *node;
	// Null for terrains
	const VoxelVolume *volume;
	VoxelBoxLocalRay ray;
	VoxelBoxShapes shapes;
	int index;
	// Nothing can be hit before this distance
	float min_distance;

	bool operator<(const RaycastCandidate &other) const {
		return min_distance != other.min_distance ? min_distance < other.min_distance : index < other.index;
	}
};

struct NearestHit {
	VoxelBoxRayHit hit;
	VoxelNode *node = nullptr;
	int index = 0;

	// Compares what scripts get as the distance, so they can tell why a node won
	void add(const VoxelBoxRayHit &other_hit, const RaycastCandidate &candidate) {
		const float distance = hit.distance;
		const float other_distance = other_hit.distance;
		if (node == nullptr || other_distance < distance ||
			(other_distance == distance && candidate.index < index)) {
			hit = other_hit;
			node = candidate.node;
			index = candidate.index;
		}
	}
};

} // namespace

Ref<VoxelRaycastResult> VoxelRaycaster::cast_ray(
		const Vector3 origin,
		const Vector3 direction,
		const Array nodes,
		const float max_distance,
		const uint32_t collision_mask
) {
	ZN_PROFILE_SCOPE();

	ERR_FAIL_COND_V_MSG(
			!origin.is_finite() || !direction.is_finite() || Math::is_nan(max_distance),
			Ref<VoxelRaycastResult>(),
			"Can't cast a ray from or to a position that is not finite"
	);

	VoxelBoxRay ray;
	const bool has_length = ray.set(origin, direction, max_distance);

	StdVector<RaycastCandidate> volumes;
	StdVector<RaycastCandidate> terrains;

	const char *first_error = nullptr;
	int first_error_index = 0;
	int error_count = 0;

	// Nodes often have the same mesher
	Ref<VoxelMesher> mesher;
	VoxelBoxShapes shapes;
	bool shapes_valid = false;
	bool can_hit = false;

	const int node_count = nodes.size();
	for (int i = 0; i < node_count; ++i) {
		const char *error = nullptr;
		VoxelNode *node = Object::cast_to<VoxelNode>(nodes[i].get_validated_object());
		if (node == nullptr) {
			error = "it was freed, or is not a voxel node";
		} else {
			Ref<VoxelMesher> node_mesher = node->get_mesher();
			if (i == 0 || node_mesher != mesher) {
				mesher = node_mesher;
				shapes_valid = shapes.set(mesher, can_hit);
			}
			if (!shapes_valid) {
				error = "its mesher is not VoxelMesherBlocky or VoxelMesherCubes";
			}
		}
		if (error != nullptr) {
			if (first_error == nullptr) {
				first_error = error;
				first_error_index = i;
			}
			++error_count;
			continue;
		}
		if (!has_length || !can_hit) {
			continue;
		}

		const VoxelVolume *volume = Object::cast_to<VoxelVolume>(node);
		if (volume != nullptr && volume->is_empty()) {
			continue;
		}
		RaycastCandidate candidate;
		// Nodes only have a global transform inside the tree
		if (!candidate.ray.set(ray, node->is_inside_tree() ? node->get_global_transform() : node->get_transform())) {
			continue;
		}
		candidate.node = node;
		candidate.volume = volume;
		candidate.index = i;
		candidate.min_distance = 0.f;
		if (volume == nullptr) {
			candidate.shapes = shapes;
			terrains.push_back(candidate);
			continue;
		}
		const Box3i used_box = volume->get_used_box();
		double enter_distance;
		if (!candidate.ray.enters_box(used_box, ray.max_distance, enter_distance)) {
			continue;
		}
		// Collision boxes may stick out of their voxel
		candidate.ray.enters_box(used_box.padded(1), ray.max_distance, enter_distance);
		candidate.min_distance = enter_distance;
		candidate.shapes = shapes;
		volumes.push_back(candidate);
	}

	if (first_error != nullptr) {
		ZN_PRINT_ERROR(
				format("Can't cast a ray at node {} of the list: {}. It was left out{}",
					   first_error_index,
					   first_error,
					   error_count > 1 ? format(", like {} more", error_count - 1) : StdString())
		);
	}

	NearestHit nearest;

	// From near to far, so most of them don't have to be searched
	std::sort(volumes.begin(), volumes.end());
	for (const RaycastCandidate &candidate : volumes) {
		if (nearest.node != nullptr && candidate.min_distance > static_cast<float>(nearest.hit.distance)) {
			break;
		}
		VoxelBoxRayHit hit;
		if (raycast_boxes_volume(
					candidate.volume->get_storage(),
					candidate.volume->get_used_box(),
					candidate.shapes,
					candidate.ray,
					ray.max_distance,
					collision_mask,
					hit
			)) {
			nearest.add(hit, candidate);
		}
	}

	// Terrains are large, so they are only searched until the nearest volume. They all get the same limit, so the order
	// of the list makes no difference.
	const double cut_distance =
			nearest.node != nullptr ? nearest.hit.distance : std::numeric_limits<double>::infinity();
	for (const RaycastCandidate &candidate : terrains) {
		VoxelBoxRayHit hit;
		if (raycast_boxes_terrain(
					candidate.node->get_storage(),
					candidate.shapes,
					candidate.ray,
					ray.max_distance,
					cut_distance,
					collision_mask,
					hit
			)) {
			nearest.add(hit, candidate);
		}
	}

	if (nearest.node == nullptr) {
		return Ref<VoxelRaycastResult>();
	}
	Ref<VoxelRaycastResult> result = make_raycast_result(nearest.hit);
	result->node.set(nearest.node);
	return result;
}

void VoxelRaycaster::_bind_methods() {
	ClassDB::bind_static_method(
			VoxelRaycaster::get_class_static(),
			D_METHOD("cast_ray", "origin", "direction", "nodes", "max_distance", "collision_mask"),
			&VoxelRaycaster::cast_ray,
			DEFVAL(10.0),
			DEFVAL(0xffffffff)
	);
}

} // namespace zylann::voxel
