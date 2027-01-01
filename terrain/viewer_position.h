#ifndef VOXEL_VIEWER_POSITION_H
#define VOXEL_VIEWER_POSITION_H

#include "../constants/voxel_constants.h"
#include "../util/math/conv.h"
#include "../util/math/vector3i.h"

namespace zylann::voxel {

// Converts the position of a viewer to voxels. Viewers that are too far away are moved closer, but still outside of any
// volume, so that boxes can be computed around them without overflowing.
inline Vector3i get_viewer_position_in_voxels(const Vector3 local_position) {
	return math::clamp(
			math::floor_to_int(local_position),
			Vector3iUtil::create(-constants::MAX_VOLUME_SIZE),
			Vector3iUtil::create(constants::MAX_VOLUME_SIZE)
	);
}

} // namespace zylann::voxel

#endif // VOXEL_VIEWER_POSITION_H
