#ifndef ZN_GODOT_PHYSICS_DIRECT_SPACE_STATE_3D_H
#define ZN_GODOT_PHYSICS_DIRECT_SPACE_STATE_3D_H

#include "physics_server_3d.h"

#if defined(ZN_GODOT_EXTENSION)
#include <godot_cpp/classes/physics_direct_space_state3d.hpp>
#include <godot_cpp/classes/physics_shape_query_parameters3d.hpp>
using namespace godot;
#endif

#include "../core/array.h"

namespace zylann::godot {

// Modules and extensions have different functions for this, but both have the one of scripts
inline Array intersect_shape(
		PhysicsDirectSpaceState3D &space_state,
		const Ref<PhysicsShapeQueryParameters3D> &parameters,
		const int max_results
) {
	return space_state.call("intersect_shape", parameters, max_results);
}

} // namespace zylann::godot

#endif // ZN_GODOT_PHYSICS_DIRECT_SPACE_STATE_3D_H
