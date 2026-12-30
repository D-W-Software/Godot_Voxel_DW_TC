#ifndef VOXEL_PATH_VOXELS_H
#define VOXEL_PATH_VOXELS_H

#include "../../storage/voxel_buffer.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include <cstdint>
#include <limits>
#include <memory>

namespace zylann::voxel {

namespace blocky {
struct BakedLibrary;
}

struct PathTableSettings;

// What voxels mean for agents that search a way, for each voxel ID. It never changes after it was built, so any number
// of threads can read it without locking.
// Everything is in whole numbers, so searches have the same results on every platform.
struct PathVoxels {
	// Size of a voxel
	static constexpr uint32_t VOXEL_SIZE = 4096;
	// A cost of 1
	static constexpr uint32_t COST_ONE = 1000;
	static constexpr unsigned int GROUP_COUNT = 32;

	// The values are saved in resources, don't change them
	enum Kind : uint8_t { //
		// Only in settings. Voxels here have one of the other kinds.
		KIND_AUTO = 0,
		KIND_OPEN = 1,
		KIND_SOLID = 2,
		KIND_CLIMBABLE = 3,
		KIND_LIQUID = 4,
		KIND_CLOSED = 5,
		KIND_FORBIDDEN = 6,
		KIND_COUNT = 7
	};

	enum Shape : uint8_t { //
		SHAPE_EMPTY,
		// Covers the whole voxel from 0 to `top`
		SHAPE_SLAB,
		// See `get_boxes`
		SHAPE_BOXES
	};

	// Inside of the voxel, and never flat
	struct Box {
		// X, Y, Z
		FixedArray<uint16_t, 3> min;
		FixedArray<uint16_t, 3> max;
	};

	struct Voxel {
		Kind kind = KIND_OPEN;
		uint8_t group = 0;
		// Closed and forbidden voxels are full slabs. Those who may pass closed ones have to ignore that.
		Shape shape = SHAPE_EMPTY;
		// Highest point of the shape, 0 if it is empty
		uint16_t top = 0;
		uint16_t box_count = 0;
		uint32_t first_box = 0;
		// Factor for the length of steps
		uint32_t cost = COST_ONE;
		// Added to steps into cells beside the voxel
		uint32_t nearby_cost = 0;
	};

	// In `lowest_costs`, means that no voxel has that kind and group
	static constexpr uint32_t NO_COST = std::numeric_limits<uint32_t>::max();

	// Where to read voxel IDs
	VoxelBuffer::ChannelId channel = VoxelBuffer::CHANNEL_TYPE;

	// Indexed by voxel ID
	StdVector<Voxel> voxels;
	// All IDs that are not in `voxels`
	Voxel other_voxels;
	StdVector<Box> boxes;

	// Lowest `Voxel::cost` by kind and group, including `other_voxels`
	FixedArray<FixedArray<uint32_t, GROUP_COUNT>, KIND_COUNT> lowest_costs;
	// If false, there is no need to search for voxels nearby
	bool has_nearby_costs = false;

	inline const Voxel &get_voxel(const uint32_t id) const {
		return id < voxels.size() ? voxels[id] : other_voxels;
	}

	// Empty unless the shape is `SHAPE_BOXES`
	inline Span<const Box> get_boxes(const Voxel &voxel) const {
		return Span<const Box>(boxes.data() + voxel.first_box, voxel.box_count);
	}
};

// Settings of a `VoxelPathTable`. Other threads only get them through a `shared_ptr` to const, and they never change
// after they were given out.
struct PathTableSettings {
	struct Voxel {
		PathVoxels::Kind kind = PathVoxels::KIND_AUTO;
		uint8_t group = 0;
		// In thousandths, like in `PathVoxels`
		uint32_t cost = PathVoxels::COST_ONE;
		uint32_t nearby_cost = 0;

		inline bool operator==(const Voxel &other) const {
			return kind == other.kind && group == other.group && cost == other.cost && nearby_cost == other.nearby_cost;
		}
	};

	// Indexed by voxel ID. IDs that are not in there have the default settings.
	StdVector<Voxel> voxels;
	uint32_t collision_mask = 0xffffffff;
};

// For `VoxelMesherBlocky`. The library must be locked for reading.
std::shared_ptr<const PathVoxels> build_path_voxels(
		const blocky::BakedLibrary &library,
		const PathTableSettings &settings
);

// For `VoxelMesherCubes`
std::shared_ptr<const PathVoxels> build_path_voxels_of_cubes();

} // namespace zylann::voxel

#endif // VOXEL_PATH_VOXELS_H
