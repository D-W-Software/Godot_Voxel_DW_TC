#ifndef VOXEL_INTERPOLATED_TRANSFORM_H
#define VOXEL_INTERPOLATED_TRANSFORM_H

#include "../../util/godot/core/transform_3d.h"
#include <cstdint>

namespace zylann::voxel {

// Transform of a node that is moved in physics frames, as it has to be shown in the frames between them. Nodes that
// draw with the `RenderingServer` have to do this themselves, because the scene tree only interpolates its own geometry
// nodes.
class InterpolatedTransform {
public:
	// Shows the transform at once. Moves that come later in the same physics frame are shown at once too if
	// `is_placing` is true, because nodes are often added to the tree before they get their position.
	void reset(const Transform3D &transform, const uint64_t physics_frame, const bool is_placing) {
		_previous = transform;
		_current = transform;
		_shown = transform;
		_physics_frame = physics_frame;
		_is_placing = is_placing;
	}

	// To call when the node moved in a physics frame. After this, `update` has to be called in each frame until it
	// returns false.
	void move(const Transform3D &transform, const uint64_t physics_frame) {
		if (physics_frame != _physics_frame) {
			_previous = _current;
			_physics_frame = physics_frame;
			_is_placing = false;
		}
		_current = transform;
		if (_is_placing) {
			_previous = transform;
		}
	}

	// Returns false if the shown transform won't change until the next move.
	// `fraction` tells how much of the time between the last physics frame and the next one has passed.
	bool update(const uint64_t physics_frame, const double fraction) {
		if (physics_frame != _physics_frame || _previous == _current) {
			_previous = _current;
			_shown = _current;
			return false;
		}
		_shown = interpolate(_previous, _current, static_cast<real_t>(fraction));
		return true;
	}

	const Transform3D &get_shown() const {
		return _shown;
	}

private:
	static bool has_right_angles(const Basis &basis) {
		const Vector3 x = basis.get_column(0).normalized();
		const Vector3 y = basis.get_column(1).normalized();
		const Vector3 z = basis.get_column(2).normalized();
		const real_t tolerance = 0.001f;
		return Math::abs(x.dot(y)) < tolerance && Math::abs(y.dot(z)) < tolerance && Math::abs(z.dot(x)) < tolerance;
	}

	static Transform3D interpolate(const Transform3D &from, const Transform3D &to, const real_t fraction) {
		if (from.basis != to.basis && has_right_angles(from.basis) && has_right_angles(to.basis)) {
			return from.interpolate_with(to, fraction);
		}
		// Cheaper if there is only a translation, and the only way that keeps shearing
		Transform3D result;
		for (int i = 0; i < 3; ++i) {
			result.basis.set_column(i, from.basis.get_column(i).lerp(to.basis.get_column(i), fraction));
		}
		result.origin = from.origin.lerp(to.origin, fraction);
		return result;
	}

	Transform3D _previous;
	Transform3D _current;
	Transform3D _shown;
	// When `_current` was set
	uint64_t _physics_frame = 0;
	bool _is_placing = false;
};

} // namespace zylann::voxel

#endif // VOXEL_INTERPOLATED_TRANSFORM_H
