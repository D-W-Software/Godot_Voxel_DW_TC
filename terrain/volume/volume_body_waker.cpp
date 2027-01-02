#include "volume_body_waker.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/physics_direct_space_state_3d.h"
#include "../../util/godot/classes/physics_server_3d.h"
#include "../../util/godot/classes/project_settings.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/core/callable_mp.h"
#include "../../util/godot/core/dictionary.h"
#include "../../util/profiling.h"

using namespace zylann::godot;

namespace zylann::voxel {

VoxelVolumeBodyWaker::VoxelVolumeBodyWaker() {
	_shape = PhysicsServer3D::get_singleton()->box_shape_create();
	_has_separate_thread = ProjectSettings::get_singleton()->get_setting("physics/3d/run_on_separate_thread", false);
}

VoxelVolumeBodyWaker::~VoxelVolumeBodyWaker() {
	free_physics_server_rid(*PhysicsServer3D::get_singleton(), _shape);
}

void VoxelVolumeBodyWaker::wake(const Ref<World3D> &world, const Transform3D &box_transform, const Vector3 half_size) {
	const Box box{ world, box_transform, half_size };
	if (!_has_separate_thread || Engine::get_singleton()->is_in_physics_frame()) {
		wake_now(box);
		return;
	}
	if (_waiting_boxes.empty()) {
#if defined(ZN_GODOT)
		MainLoop *main_loop = OS::get_singleton()->get_main_loop();
#elif defined(ZN_GODOT_EXTENSION)
		MainLoop *main_loop = Engine::get_singleton()->get_main_loop();
#endif
		SceneTree *tree = Object::cast_to<SceneTree>(main_loop);
		ZN_ASSERT_RETURN(tree != nullptr);
		tree->connect(
				"physics_frame",
				callable_mp(this, &VoxelVolumeBodyWaker::on_physics_frame).bind(Ref<RefCounted>(this)),
				Object::CONNECT_ONE_SHOT
		);
	}
	_waiting_boxes.push_back(box);
}

void VoxelVolumeBodyWaker::on_physics_frame(const Ref<RefCounted> &self) {
	const StdVector<Box> boxes = std::move(_waiting_boxes);
	_waiting_boxes.clear();
	for (const Box &box : boxes) {
		wake_now(box);
	}
}

void VoxelVolumeBodyWaker::wake_now(const Box &box) {
	ZN_PROFILE_SCOPE();
	PhysicsServer3D &ps = *PhysicsServer3D::get_singleton();
	PhysicsDirectSpaceState3D *space_state = ps.space_get_direct_state(box.world->get_space());
	ZN_ASSERT_RETURN(space_state != nullptr);

	ps.shape_set_data(_shape, box.half_size);
	Ref<PhysicsShapeQueryParameters3D> parameters;
	parameters.instantiate();
	parameters->set_shape_rid(_shape);
	parameters->set_transform(box.transform);
	parameters->set_collision_mask(0xffffffff);

	Array results;
	int max_results = 64;
	while (true) {
		results = intersect_shape(*space_state, parameters, max_results);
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
		if (collider != nullptr && collider->is_class("SoftBody3D")) {
			continue;
		}
		const PhysicsServer3DEnums::BodyMode mode = ps.body_get_mode(rid);
		if (mode != PhysicsServer3DEnums::BODY_MODE_RIGID && mode != PhysicsServer3DEnums::BODY_MODE_RIGID_LINEAR) {
			continue;
		}
		// Also if it is awake: Jolt may be about to let it sleep, and only looks at how far it moved before. This
		// starts the time until then again.
		ps.body_set_state(rid, PhysicsServer3DEnums::BODY_STATE_SLEEPING, false);
	}
}

} // namespace zylann::voxel
