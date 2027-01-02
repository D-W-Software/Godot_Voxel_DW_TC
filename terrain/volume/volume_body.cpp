#include "volume_body.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/physics_direct_space_state_3d.h"
#include "../../util/godot/classes/physics_server_3d.h"
#include "../../util/godot/classes/project_settings.h"
#include "../../util/godot/classes/world_3d.h"
#include "../../util/godot/core/dictionary.h"
#include "../../util/profiling.h"
#include "voxel_volume.h"
#include <algorithm>

using namespace zylann::godot;

namespace zylann::voxel {

namespace {

PhysicsServer3D &get_server() {
	return *PhysicsServer3D::get_singleton();
}

// The order doesn't matter, it only allows to find equal boxes in two lists
bool is_box_before(const AABB &a, const AABB &b) {
	for (unsigned int axis = 0; axis < 3; ++axis) {
		if (a.position[axis] != b.position[axis]) {
			return a.position[axis] < b.position[axis];
		}
	}
	for (unsigned int axis = 0; axis < 3; ++axis) {
		if (a.size[axis] != b.size[axis]) {
			return a.size[axis] < b.size[axis];
		}
	}
	return false;
}

AABB scale_box(const AABB &box, const Vector3 scale) {
	return AABB(box.position * scale, box.size * scale).abs();
}

} // namespace

VolumeBody::VolumeBody(const VoxelVolume &volume) {
	PhysicsServer3D &ps = get_server();
	_body = ps.body_create();
	ps.body_set_mode(_body, PhysicsServer3DEnums::BODY_MODE_KINEMATIC);
	ps.body_set_ray_pickable(_body, false);
	// Collision queries have the volume as `collider`
	ps.body_attach_object_instance_id(_body, volume.get_instance_id());
	_query_shape = ps.box_shape_create();
	_has_separate_thread = ProjectSettings::get_singleton()->get_setting("physics/3d/run_on_separate_thread", false);
	set_collision_layer(volume.get_collision_layer());
	set_collision_mask(volume.get_collision_mask());
	if (volume.is_inside_tree()) {
		enter_world(volume);
	}
}

VolumeBody::~VolumeBody() {
	wake_bodies();
	PhysicsServer3D &ps = get_server();
	free_physics_server_rid(ps, _body);
	for (const Shape &shape : _shapes) {
		free_physics_server_rid(ps, shape.rid);
	}
	free_physics_server_rid(ps, _query_shape);
}

void VolumeBody::enter_world(const VoxelVolume &volume) {
	_space = volume.get_world_3d()->get_space();
	jump(volume.get_global_transform());
}

void VolumeBody::exit_world() {
	wake_bodies();
	_wake_areas.clear();
	_space = RID();
	set_space(_space);
}

void VolumeBody::set_collision_layer(const uint32_t layer) {
	get_server().body_set_collision_layer(_body, layer);
}

void VolumeBody::set_collision_mask(const uint32_t mask) {
	get_server().body_set_collision_mask(_body, mask);
}

void VolumeBody::set_space(const RID space) {
	PhysicsServer3D &ps = get_server();
	if (ps.body_get_space(_body) != space) {
		ps.body_set_space(_body, space);
	}
}

bool VolumeBody::update_transform(const Transform3D &transform) {
	_volume_transform = transform;
	const bool had_volume = _has_volume;
	Vector3 axes[3] = { transform.basis.get_column(0), transform.basis.get_column(1), transform.basis.get_column(2) };
	Vector3 scale(axes[0].length(), axes[1].length(), axes[2].length());
	_has_volume = Math::abs(transform.basis.determinant()) > CMP_EPSILON2;
	if (!_has_volume) {
		return false;
	}
	if (transform.basis.determinant() < 0) {
		scale.x = -scale.x;
	}
	for (unsigned int axis = 0; axis < 3; ++axis) {
		axes[axis] /= scale[axis];
	}

	// Happens when a parent is scaled differently along its axes, and the volume is turned in it
	const bool is_skewed = Math::abs(axes[0].dot(axes[1])) > 0.001 || Math::abs(axes[1].dot(axes[2])) > 0.001 ||
			Math::abs(axes[2].dot(axes[0])) > 0.001;
	if (is_skewed && !_is_skewed) {
		ZN_PRINT_WARNING("The body of a VoxelVolume can't be skewed. Its shapes don't match the voxels.");
	}
	_is_skewed = is_skewed;

	Basis basis;
	basis.set_column(0, axes[0]);
	basis.set_column(1, axes[1]);
	basis.set_column(2, axes[2]);
	_transform = Transform3D(basis.orthonormalized(), transform.origin);

	// Rounding of turned volumes must not resize shapes in each frame. Comparing with the scale of the shapes keeps
	// these differences from adding up.
	const Vector3 difference = (scale - _scale).abs();
	const Vector3 tolerance = scale.abs() * 0.0001;
	if (difference.x > tolerance.x || difference.y > tolerance.y || difference.z > tolerance.z) {
		_scale = scale;
		resize_all_shapes();
		return false;
	}
	return had_volume;
}

void VolumeBody::move(const Transform3D &transform) {
	if (!_space.is_valid() || transform == _volume_transform) {
		return;
	}
	ZN_PROFILE_SCOPE();
	// What lies on the body is near its old place, what is in the way is near the new one
	wake_bodies();
	if (!update_transform(transform)) {
		// Shapes that grow don't carry anything
		finish_jump();
		return;
	}
	send_transform();
	wake_bodies();
}

void VolumeBody::jump(const Transform3D &transform) {
	if (!_space.is_valid()) {
		return;
	}
	ZN_PROFILE_SCOPE();
	wake_bodies();
	update_transform(transform);
	finish_jump();
}

void VolumeBody::send_transform() {
	get_server().body_set_state(_body, PhysicsServer3DEnums::BODY_STATE_TRANSFORM, _transform);
}

void VolumeBody::finish_jump() {
	if (!_has_volume) {
		set_space(RID());
		return;
	}
	set_space(_space);
	flush_shapes();
	// Kinematic bodies get a velocity from the distance to their last transform. Static ones are just there. The mode
	// resets that, and setting the transform again keeps a later move from being taken as the first one, which would
	// have no velocity.
	PhysicsServer3D &ps = get_server();
	ps.body_set_mode(_body, PhysicsServer3DEnums::BODY_MODE_STATIC);
	send_transform();
	ps.body_set_mode(_body, PhysicsServer3DEnums::BODY_MODE_KINEMATIC);
	send_transform();
	wake_bodies();
}

// Must not be called twice for a chunk without applying changes in between
void VolumeBody::set_chunk(const Vector3i chunk_position, StdVector<AABB> &&boxes) {
	_changes.push_back(Change{ chunk_position, std::move(boxes) });
}

void VolumeBody::replace_all_chunks_later() {
	_changes.clear();
	_chunks.clear();
	_free_shapes.clear();
	for (unsigned int i = 0; i < _shapes.size(); ++i) {
		_free_shapes.push_back(i);
	}
}

void VolumeBody::clear() {
	replace_all_chunks_later();
	apply_changes();
}

void VolumeBody::apply_changes() {
	ZN_PROFILE_SCOPE();
	static constexpr unsigned int NEW_SHAPE = 0xffffffff;

	// Shapes of boxes that remain are not touched, so that what rests on them doesn't notice
	unsigned int added_count = 0;
	for (Change &change : _changes) {
		StdVector<AABB> &boxes = change.boxes;
		std::sort(boxes.begin(), boxes.end(), is_box_before);
		StdVector<ChunkBox> new_boxes;
		new_boxes.reserve(boxes.size());
		// Has the same order
		const StdVector<ChunkBox> &prev_boxes = _chunks[change.chunk_position];
		unsigned int prev_i = 0;
		for (const AABB &box : boxes) {
			while (prev_i < prev_boxes.size() && is_box_before(prev_boxes[prev_i].box, box)) {
				_free_shapes.push_back(prev_boxes[prev_i].shape_index);
				++prev_i;
			}
			ChunkBox chunk_box{ box, NEW_SHAPE };
			if (prev_i < prev_boxes.size() && prev_boxes[prev_i].box == box) {
				chunk_box.shape_index = prev_boxes[prev_i].shape_index;
				++prev_i;
			} else {
				++added_count;
			}
			new_boxes.push_back(chunk_box);
		}
		for (; prev_i < prev_boxes.size(); ++prev_i) {
			_free_shapes.push_back(prev_boxes[prev_i].shape_index);
		}
		for (unsigned int i = 0; i < new_boxes.size(); ++i) {
			if (new_boxes[i].shape_index != NEW_SHAPE) {
				_shapes[new_boxes[i].shape_index].index_in_chunk = i;
			}
		}
		if (new_boxes.empty()) {
			_chunks.erase(change.chunk_position);
		} else {
			_chunks[change.chunk_position] = std::move(new_boxes);
		}
	}

	if (added_count == 0 && _free_shapes.empty()) {
		_changes.clear();
		return;
	}
	wake_bodies();

	// Jolt looks at all shapes again after each change of a body that is in a space. Taking out the body costs about as
	// much as one change, but areas notice that.
	PhysicsServer3D &ps = get_server();
	const uint64_t cost = static_cast<uint64_t>(added_count + _free_shapes.size()) * (_shapes.size() + added_count);
	const bool take_out = cost > 4096;
	if (take_out) {
		set_space(RID());
	}

	for (const Change &change : _changes) {
		auto chunk_it = _chunks.find(change.chunk_position);
		if (chunk_it == _chunks.end()) {
			continue;
		}
		StdVector<ChunkBox> &chunk_boxes = chunk_it->second;
		for (unsigned int i = 0; i < chunk_boxes.size(); ++i) {
			ChunkBox &chunk_box = chunk_boxes[i];
			if (chunk_box.shape_index != NEW_SHAPE) {
				continue;
			}
			if (!_free_shapes.empty()) {
				chunk_box.shape_index = _free_shapes.back();
				_free_shapes.pop_back();
				Shape &shape = _shapes[chunk_box.shape_index];
				shape.chunk_position = change.chunk_position;
				shape.index_in_chunk = i;
				resize_shape(chunk_box.shape_index, chunk_box.box);
			} else {
				chunk_box.shape_index = _shapes.size();
				const RID rid = ps.box_shape_create();
				ps.shape_set_data(rid, scale_box(chunk_box.box, _scale).size * 0.5);
				ps.body_add_shape(_body, rid, get_shape_transform(chunk_box.box));
				_shapes.push_back(Shape{ rid, change.chunk_position, i });
			}
		}
	}
	_changes.clear();

	// The physics server moves all shapes after a removed one, so only the last ones are removed. Going from the end,
	// the last shape is never one that has to be removed too.
	std::sort(_free_shapes.begin(), _free_shapes.end());
	for (; !_free_shapes.empty(); _free_shapes.pop_back()) {
		const unsigned int index = _free_shapes.back();
		const unsigned int last_index = _shapes.size() - 1;
		const RID removed_rid = _shapes[index].rid;
		if (index != last_index) {
			const Shape last_shape = _shapes[last_index];
			ChunkBox &chunk_box = _chunks[last_shape.chunk_position][last_shape.index_in_chunk];
			ps.body_set_shape(_body, index, last_shape.rid);
			ps.body_set_shape_transform(_body, index, get_shape_transform(chunk_box.box));
			_shapes[index] = last_shape;
			chunk_box.shape_index = index;
		}
		ps.body_remove_shape(_body, last_index);
		free_physics_server_rid(ps, removed_rid);
		_shapes.pop_back();
	}

	update_bounds();
	if (take_out && _space.is_valid() && _has_volume) {
		set_space(_space);
		send_transform();
	}
	flush_shapes();
	wake_bodies();
}

// Godot Physics puts off changes of shapes until the next step or until something is freed. Queries would not see them.
void VolumeBody::flush_shapes() {
	PhysicsServer3D &ps = get_server();
	free_physics_server_rid(ps, _query_shape);
	_query_shape = ps.box_shape_create();
}

Transform3D VolumeBody::get_shape_transform(const AABB &box) const {
	return Transform3D(Basis(), scale_box(box, _scale).get_center());
}

void VolumeBody::resize_shape(const unsigned int shape_index, const AABB &box) {
	PhysicsServer3D &ps = get_server();
	ps.shape_set_data(_shapes[shape_index].rid, scale_box(box, _scale).size * 0.5);
	ps.body_set_shape_transform(_body, shape_index, get_shape_transform(box));
}

// Takes the body out of its space
void VolumeBody::resize_all_shapes() {
	set_space(RID());
	for (auto it = _chunks.begin(); it != _chunks.end(); ++it) {
		for (const ChunkBox &chunk_box : it->second) {
			resize_shape(chunk_box.shape_index, chunk_box.box);
		}
	}
	update_bounds();
}

void VolumeBody::update_bounds() {
	bool is_first = true;
	_bounds = AABB();
	for (auto it = _chunks.begin(); it != _chunks.end(); ++it) {
		for (const ChunkBox &chunk_box : it->second) {
			_bounds = is_first ? chunk_box.box : _bounds.merge(chunk_box.box);
			is_first = false;
		}
	}
	_bounds = scale_box(_bounds, _scale);
}

void VolumeBody::wake_bodies() {
	if (!_space.is_valid() || !_has_volume || _shapes.empty()) {
		return;
	}
	// A bit more than the distance from which physics engines see a contact
	const real_t margin = 0.1;
	_wake_areas.push_back(
			WakeArea{ _transform * Transform3D(Basis(), _bounds.get_center()),
					  _bounds.size * 0.5 + Vector3(margin, margin, margin) }
	);
	if (!_has_separate_thread || Engine::get_singleton()->is_in_physics_frame()) {
		wake_pending_bodies();
	}
}

void VolumeBody::wake_pending_bodies() {
	ZN_PROFILE_SCOPE();
	StdVector<WakeArea> areas = std::move(_wake_areas);
	_wake_areas.clear();
	if (areas.empty()) {
		return;
	}
	PhysicsDirectSpaceState3D *space_state = get_server().space_get_direct_state(_space);
	ZN_ASSERT_RETURN(space_state != nullptr);
	for (const WakeArea &area : areas) {
		wake_bodies_in_area(*space_state, area);
	}
}

void VolumeBody::wake_bodies_in_area(PhysicsDirectSpaceState3D &space_state, const WakeArea &area) {
	PhysicsServer3D &ps = get_server();
	ps.shape_set_data(_query_shape, area.half_size);
	Ref<PhysicsShapeQueryParameters3D> parameters;
	parameters.instantiate();
	parameters->set_shape_rid(_query_shape);
	parameters->set_transform(area.transform);
	parameters->set_collision_mask(0xffffffff);

	Array results;
	int max_results = 64;
	while (true) {
		results = intersect_shape(space_state, parameters, max_results);
		if (results.size() < max_results || max_results >= 65536) {
			break;
		}
		max_results *= 8;
	}
	// A body with several shapes is there several times
	for (int i = 0; i < results.size(); ++i) {
		const Dictionary result = results[i];
		const RID rid = result["rid"];
		const Object *collider = result["collider"];
		if (rid == _body || (collider != nullptr && collider->is_class("SoftBody3D"))) {
			continue;
		}
		const PhysicsServer3DEnums::BodyMode mode = ps.body_get_mode(rid);
		if (mode != PhysicsServer3DEnums::BODY_MODE_RIGID && mode != PhysicsServer3DEnums::BODY_MODE_RIGID_LINEAR) {
			continue;
		}
		const bool is_sleeping = ps.body_get_state(rid, PhysicsServer3DEnums::BODY_STATE_SLEEPING);
		if (is_sleeping) {
			ps.body_set_state(rid, PhysicsServer3DEnums::BODY_STATE_SLEEPING, false);
		}
	}
}

} // namespace zylann::voxel
