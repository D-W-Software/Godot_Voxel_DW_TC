#ifndef VOXEL_MESH_BLOCK_VT_H
#define VOXEL_MESH_BLOCK_VT_H

#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/material.h"
#include "../../util/profiling.h"
#include "../voxel_mesh_block.h"
#include <atomic>
#include <limits>
#include <memory>

namespace zylann::voxel {

struct MeshingDependency;
class VoxelBuffer;

// Stores mesh and collider for one chunk of `VoxelLodTerrain`.
// It doesn't store voxel data, because it may be using different block size, or different data structure.
//
// Note that such a block can also not contain a mesh, in case voxels in this area do not produce geometry. For example,
// it can be used to check if an area has been loaded (so we *know* that it should or should not have a mesh, as opposed
// to not knowing while threads are still computing the mesh).
class VoxelMeshBlockVT : public VoxelMeshBlock {
public:
	// See VoxelMesherBlocky.
	// This unfortunately has to be a whole separate mesh instance because Godot doesn't support setting
	// `cast_shadow` mode per mesh surface. This might have an impact on performance.
	zylann::godot::DirectMeshInstance shadow_occluder;

	RefCount mesh_viewers;
	RefCount collision_viewers;

	// True if this block is in the update list of `VoxelTerrain`, so multiple edits done before it processes will not
	// add it multiple times
	bool is_in_update_list = false;

	// Will be true if the block has ever been processed by meshing (regardless of there being a mesh or not).
	// This is needed to know if the area is loaded, in terms of collisions. If the game uses voxels directly for
	// collision, it may be a better idea to use `is_area_editable` and not use mesh blocks
	bool is_loaded = false;

	// Fork patch: in `VoxelTerrain::_mesh_blocks_to_unload`
	bool is_in_unload_queue = false;

	// Fork patch: the instancer was told that this block exited while the block keeps its mesh, so it must be told that
	// the block entered at the next mesh update, even if there is a mesh already.
	bool is_instancer_exited = false;

	// Fork patch: collision viewers came back, but the collision is still disabled until the next mesh update.
	bool is_collision_outdated = false;

	// Fork patch: first mesh request made since `is_collision_outdated` was set. Results of older requests don't clear
	// it.
	static constexpr uint64_t NO_MESH_REQUEST = std::numeric_limits<uint64_t>::max();
	uint64_t collision_mesh_request = NO_MESH_REQUEST;

	// Fork patch: when bounds changed, instances load again with the first mesh requested since then, once all voxels
	// are there. 0 if they don't have to.
	uint64_t instancer_mesh_request = 0;
	// Fork patch: no surface was left when instances had to load again. Edits since then are not remembered.
	bool is_instancer_reload_canceled = false;

	// Fork patch: request of the mesh update that was applied last. Results of older requests are ignored.
	uint64_t applied_mesh_request = 0;

	// Fork patch: last mesh request, until its result comes back. If its task has not started, it will see the latest
	// voxels, so another one is not needed.
	struct PendingMeshRequest {
		// Null if there is no pending request. See `MeshBlockTask::started`
		std::shared_ptr<std::atomic_bool> started;
		uint64_t number = 0;
		bool require_visual = false;
		bool collision_hint = false;
		// What the task references. Only for comparison: they can be dangling once the task has started.
		const MeshingDependency *meshing_dependency = nullptr;
		StdVector<const VoxelBuffer *> buffers;
	};
	PendingMeshRequest pending_mesh_request;

	// Fork patch: a mesh update was asked for while light was not computed yet, and will be scheduled once it is
	bool is_waiting_for_light = false;

	// Which faces of the block see each other through open voxels, from its last meshing (see
	// `VoxelMesher::Output::connectivity_mask`). All connected until the block is meshed.
	uint16_t connectivity_mask = 0x7fff;

	// False if occlusion culling found that the camera cannot see this block (see `VoxelTerrain`). The block is then
	// hidden but keeps its mesh.
	bool occlusion_visible = true;

	VoxelMeshBlockVT(const Vector3i bpos, unsigned int size) : VoxelMeshBlock(bpos) {
		_position_in_voxels = bpos * size;
	}

	void set_world(Ref<World3D> p_world) {
		if (_world != p_world) {
			_world = p_world;

			// To update world. I replaced visibility by presence in world because Godot 3 culling performance is
			// horrible
			_set_visible(_visible && _parent_visible);

			if (_static_body.is_valid()) {
				_static_body.set_world(*p_world);
			}
		}
	}

	void set_material_override(Ref<Material> material) {
		// Can be invalid if the mesh is empty, we don't create instances for empty meshes
		if (_mesh_instance.is_valid()) {
			_mesh_instance.set_material_override(material);
		}
	}

	void set_mesh(
			Ref<Mesh> mesh,
			GeometryInstance3D::GIMode gi_mode,
			RenderingServerEnums::ShadowCastingSetting shadow_setting,
			int render_layers_mask,
			Ref<Mesh> shadow_occluder_mesh
#ifdef TOOLS_ENABLED
			,
			RenderingServerEnums::ShadowCastingSetting shadow_occluder_mode
#endif
	) {
		if (shadow_occluder_mesh.is_null()) {
			if (shadow_occluder.is_valid()) {
				shadow_occluder.destroy();
			}
		} else {
			if (!shadow_occluder.is_valid()) {
				// Create instance if it doesn't exist
				shadow_occluder.create();
				shadow_occluder.set_interpolated(false);
				shadow_occluder.set_render_layers_mask(render_layers_mask);
#ifdef TOOLS_ENABLED
				shadow_occluder.set_cast_shadows_setting(shadow_occluder_mode);
#else
				shadow_occluder.set_cast_shadows_setting(RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY);
#endif
				set_mesh_instance_visible(shadow_occluder, _visible && _parent_visible);
			}
			shadow_occluder.set_mesh(shadow_occluder_mesh);
		}

		VoxelMeshBlock::set_mesh(mesh, gi_mode, shadow_setting, render_layers_mask);

		// Fork patch
		_shadow_setting = shadow_setting;
		if (_shadows_only) {
			VoxelMeshBlock::set_shadow_casting(RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY);
		}

		// Fork: `VoxelTerrain.mesh_visibility_range`
		if (_visibility_range_end > 0.f) {
			if (_mesh_instance.is_valid()) {
				_mesh_instance.set_visibility_range_end(_visibility_range_end);
			}
			if (shadow_occluder.is_valid()) {
				shadow_occluder.set_visibility_range_end(_visibility_range_end);
			}
		}
	}

	void drop_mesh() {
		if (shadow_occluder.is_valid()) {
			shadow_occluder.destroy();
		}
		VoxelMeshBlock::drop_mesh();
	}

	void set_render_layers_mask(int mask) {
		if (shadow_occluder.is_valid()) {
			shadow_occluder.set_render_layers_mask(mask);
		}
		VoxelMeshBlock::set_render_layers_mask(mask);
	}

	// Fork: the renderer hides the block's instances further than `end` from the camera (0 = always drawn). They stay
	// in the world, so they reappear when the camera comes closer.
	void set_visibility_range_end(float end) {
		if (_visibility_range_end == end) {
			return;
		}
		_visibility_range_end = end;
		if (_mesh_instance.is_valid()) {
			_mesh_instance.set_visibility_range_end(end);
		}
		if (shadow_occluder.is_valid()) {
			shadow_occluder.set_visibility_range_end(end);
		}
	}

	float get_visibility_range_end() const {
		return _visibility_range_end;
	}

	// Fork patch: when `true`, the block is not drawn but still casts shadows (if it is visible otherwise).
	void set_shadows_only(bool shadows_only) {
		if (_shadows_only == shadows_only) {
			return;
		}
		_shadows_only = shadows_only;
		VoxelMeshBlock::set_shadow_casting(
				shadows_only ? RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY : _shadow_setting
		);
	}

	bool is_shadows_only() const {
		return _shadows_only;
	}

	void set_shadow_casting(RenderingServerEnums::ShadowCastingSetting setting) {
		_shadow_setting = setting;
		if (!_shadows_only) {
			VoxelMeshBlock::set_shadow_casting(setting);
		}
	}

	bool is_visible() const {
		return _visible && !_shadows_only;
	}

	void set_visible(bool visible) {
		if (_visible == visible) {
			return;
		}
		_visible = visible;
		_set_visible(_visible && _parent_visible);
	}

	void set_parent_visible(bool parent_visible) {
		if (_parent_visible && parent_visible) {
			return;
		}
		_parent_visible = parent_visible;
		_set_visible(_visible && _parent_visible);
	}

	void set_parent_transform(const Transform3D &parent_transform) {
		ZN_PROFILE_SCOPE();

		if (shadow_occluder.is_valid()) {
			const Transform3D local_transform(Basis(), _position_in_voxels);
			const Transform3D world_transform = parent_transform * local_transform;

			if (shadow_occluder.is_valid()) {
				shadow_occluder.set_transform(world_transform);
			}
		}

		VoxelMeshBlock::set_parent_transform(parent_transform);
	}

protected:
	void _set_visible(bool visible) {
		if (shadow_occluder.is_valid()) {
			set_mesh_instance_visible(shadow_occluder, visible);
		}
		VoxelMeshBlock::_set_visible(visible);
	}

private:
	float _visibility_range_end = 0.f;
	RenderingServerEnums::ShadowCastingSetting _shadow_setting = RenderingServerEnums::SHADOW_CASTING_SETTING_ON;
	bool _shadows_only = false;
};

} // namespace zylann::voxel

#endif // VOXEL_MESH_BLOCK_VT_H
