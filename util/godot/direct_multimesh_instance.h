#ifndef DIRECT_MULTIMESH_INSTANCE_H
#define DIRECT_MULTIMESH_INSTANCE_H

#include "../containers/span.h"
#include "../math/color8.h"
#include "../math/transform3f.h"
#include "../non_copyable.h"
#include "classes/geometry_instance_3d.h"
#include "classes/multimesh.h"
#include "classes/rendering_server.h"
#include "macros.h"

ZN_GODOT_FORWARD_DECLARE(class World3D);
ZN_GODOT_FORWARD_DECLARE(class Material);

namespace zylann::godot {

// Thin wrapper around VisualServer multimesh instance API
class DirectMultiMeshInstance : public zylann::NonCopyable {
public:
	DirectMultiMeshInstance();
	DirectMultiMeshInstance(DirectMultiMeshInstance &&src);
	~DirectMultiMeshInstance();

	void create();
	void destroy();
	bool is_valid() const;
	void set_world(World3D *world);
	void set_multimesh(Ref<MultiMesh> multimesh);
	Ref<MultiMesh> get_multimesh() const;
	void set_transform(Transform3D world_transform);
	void set_visible(bool visible);
	void set_material_override(Ref<Material> material);
	void set_cast_shadows_setting(RenderingServerEnums::ShadowCastingSetting mode);
	void set_shader_instance_parameter(const StringName &key, const Variant &value);
	void set_render_layer(int render_layer);
	void set_gi_mode(GeometryInstance3D::GIMode mode);
	void set_interpolated(const bool enabled);

	void operator=(DirectMultiMeshInstance &&src);

#ifdef VOXEL_TESTS
	// If the instance is valid, in a world and not hidden
	bool debug_is_shown() const {
		return _multimesh_instance.is_valid() && _debug_in_world && _debug_visible;
	}
#endif

	static void make_transform_3d_bulk_array(Span<const Transform3D> transforms, PackedFloat32Array &bulk_array);
	static void make_transform_3d_bulk_array(Span<const Transform3f> transforms, PackedFloat32Array &bulk_array);

	struct TransformAndColor8 {
		Transform3D transform;
		zylann::Color8 color;
	};

	static void make_transform_and_color8_3d_bulk_array(
			Span<const TransformAndColor8> data,
			PackedFloat32Array &bulk_array
	);

	struct TransformAndColor32 {
		Transform3D transform;
		Color color;
	};

	static void make_transform_and_color32_3d_bulk_array(
			Span<const TransformAndColor32> data,
			PackedFloat32Array &bulk_array
	);

private:
	RID _multimesh_instance;
	Ref<MultiMesh> _multimesh;
#ifdef VOXEL_TESTS
	// What the rendering server was told last, because it can't be asked
	bool _debug_in_world = false;
	bool _debug_visible = true;
#endif
};

} // namespace zylann::godot

#endif // DIRECT_MULTIMESH_INSTANCE_H
