#ifndef VOXEL_KEPT_INSTANCE_LAYER_H
#define VOXEL_KEPT_INSTANCE_LAYER_H

#include "../../util/containers/std_vector.h"
#include "../../util/math/transform3f.h"
#include <cstdint>

namespace zylann::voxel {

// Instances of edited data blocks that stay the same when their render block loads again
struct KeptInstanceLayer {
	uint16_t layer_id = 0;
	// One bit per data block. If they are as large as render blocks, only the first one is used.
	uint8_t octant_mask = 0;
	// Relative to the render block
	StdVector<Transform3f> transforms;
};

} // namespace zylann::voxel

#endif // VOXEL_KEPT_INSTANCE_LAYER_H
