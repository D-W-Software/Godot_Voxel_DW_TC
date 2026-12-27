#include "multimesh.h"
#include "array_mesh.h"

namespace zylann::godot {

int get_visible_instance_count(const MultiMesh &mm) {
	int visible_count = mm.get_visible_instance_count();
	if (visible_count == -1) {
		visible_count = mm.get_instance_count();
	}
	return visible_count;
}

bool are_multimesh_transforms_stored() {
	// Try it, because there is no function that tells if there is a renderer. That can't change while Godot runs.
	static const bool s_stored = []() {
		const Transform3D transform(Basis(), Vector3(1, 2, 3));
		Ref<MultiMesh> multimesh;
		multimesh.instantiate();
		multimesh->set_transform_format(MultiMesh::TRANSFORM_3D);
		// Renderers print an error without a mesh
		Ref<ArrayMesh> mesh;
		mesh.instantiate();
		multimesh->set_mesh(mesh);
		multimesh->set_instance_count(1);
		multimesh->set_instance_transform(0, transform);
		return multimesh->get_instance_transform(0).is_equal_approx(transform);
	}();
	return s_stored;
}

} // namespace zylann::godot
