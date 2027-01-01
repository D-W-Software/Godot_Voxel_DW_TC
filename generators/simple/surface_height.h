#ifndef VOXEL_GENERATOR_SURFACE_HEIGHT_H
#define VOXEL_GENERATOR_SURFACE_HEIGHT_H

#include "../../util/math/funcs.h"
#include <cmath>
#include <cstdint>
#include <limits>

namespace zylann::voxel {

// Fork patch (D-W-Software): Y of the highest voxel that generators filling blocky voxels below `ground_height` make
// solid, at the level of detail whose voxels are `step` wide. They count how many whole voxels fit below the ground, so
// a voxel is solid if its top is not above the ground.
// They compute that with floats relative to the origin of each block, where rounding can add a voxel if the ground is
// just below the top of that voxel. Such a voxel counts as solid here, so that the result is never lower than what was
// generated. `magnitude` is the sum of the absolute values of the numbers `ground_height` was computed from.
inline int32_t get_blocky_surface_height(double ground_height, double magnitude, unsigned int step) {
	// Enough for blocks up to this height
	const double max_block_size = 128.0;
	const double margin = std::numeric_limits<float>::epsilon() *
			(magnitude + std::abs(ground_height) + max_block_size * static_cast<double>(step));
	return math::to_int32_saturated((std::floor((ground_height + margin) / step) - 1.0) * step);
}

} // namespace zylann::voxel

#endif // VOXEL_GENERATOR_SURFACE_HEIGHT_H
