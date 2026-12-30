#ifndef VOXEL_PATH_COST_CONVERSION_H
#define VOXEL_PATH_COST_CONVERSION_H

#include "../../util/errors.h"
#include "../../util/string/format.h"
#include "path_voxels.h"
#include <cmath>
#include <cstdint>

namespace zylann::voxel {

// Rounds a cost to thousandths. Prints an error and returns false if it is not a number between the limits.
inline bool convert_path_cost(
		const double cost,
		const uint32_t min_cost,
		const uint32_t max_cost,
		uint32_t &out_cost
) {
	const double rounded_cost = std::floor(cost * PathVoxels::COST_ONE + 0.5);
	// Not true with NaN
	const bool is_valid = rounded_cost >= min_cost && rounded_cost <= max_cost;
	if (!is_valid) {
		ZN_PRINT_ERROR(
				format("Cost {} is not between {} and {}",
					   cost,
					   static_cast<double>(min_cost) / PathVoxels::COST_ONE,
					   static_cast<double>(max_cost) / PathVoxels::COST_ONE)
		);
		return false;
	}
	out_cost = static_cast<uint32_t>(rounded_cost);
	return true;
}

inline double path_cost_to_double(const uint64_t cost) {
	return static_cast<double>(cost) / PathVoxels::COST_ONE;
}

inline bool is_valid_path_group(const int64_t group) {
	if (group < 0 || group >= PathVoxels::GROUP_COUNT) {
		ZN_PRINT_ERROR(format("Voxel group {} is not between 0 and {}", group, PathVoxels::GROUP_COUNT - 1));
		return false;
	}
	return true;
}

} // namespace zylann::voxel

#endif // VOXEL_PATH_COST_CONVERSION_H
