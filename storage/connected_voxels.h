#ifndef VOXEL_CONNECTED_VOXELS_H
#define VOXEL_CONNECTED_VOXELS_H

#include "../util/containers/fixed_array.h"
#include "../util/containers/std_vector.h"
#include "../util/math/box3i.h"
#include "../util/math/vector3i.h"
#include <cstdint>

namespace zylann::voxel {

// Fork addition: finds voxels that hang together with a start voxel, over their six sides. Only depends on `VoxelData`,
// not on terrain nodes.

class VoxelData;

// Tells which voxels connect with each other
struct VoxelConnectionTable {
	static constexpr unsigned int ID_COUNT = 65536;
	static constexpr unsigned int SIDE_COUNT = 6;
	static constexpr uint8_t ALL_SIDES = (1 << SIDE_COUNT) - 1;
	static constexpr unsigned int GROUP_COUNT = 32;

	struct Voxel {
		// If false, voxels with this ID are never found, and the other fields have their default value
		bool belongs = false;
		// Sides that connect, one bit for each: -X, +X, -Y, +Y, -Z, +Z
		uint8_t sides = 0;
		uint8_t group = 0;

		bool operator==(const Voxel &other) const {
			return belongs == other.belongs && sides == other.sides && group == other.group;
		}
	};

	// Indexed by ID. IDs beyond the end don't belong.
	StdVector<Voxel> voxels;
	// For each group, one bit for each group it connects with. Always the same in both directions.
	FixedArray<uint32_t, GROUP_COUNT> connected_groups;

	// Groups only connect with themselves at first
	VoxelConnectionTable();

	inline Voxel get_voxel(const uint64_t id) const {
		return id < voxels.size() ? voxels[id] : Voxel();
	}
};

// Negative values: no limit
struct ConnectedVoxelsLimits {
	// The search stops before it finds more. The start counts too.
	int32_t max_voxel_count = -1;
	// Per axis. The search stops before the box around the found voxels gets larger.
	Vector3i max_size = Vector3i(-1, -1, -1);
	// In steps from voxel to voxel. Voxels that are farther are left out, and don't stop the search.
	int32_t max_distance = -1;
};

// Can refuse connections that the table allows
class ConnectedVoxelsFilter {
public:
	enum Answer : uint8_t { //
		ANSWER_CONNECT,
		ANSWER_REFUSE,
		// Stops the search
		ANSWER_FAIL
	};

	virtual ~ConnectedVoxelsFilter() {}

	// The first voxel is already found, the second is beside it and not found yet. Each pair comes up once at most.
	// No lock is held, and the search only uses its own memory, so this can do anything with voxels, including another
	// search.
	virtual Answer can_connect(
			const Vector3i from_position,
			const uint32_t from_id,
			const Vector3i to_position,
			const uint32_t to_id
	) = 0;
};

struct ConnectedVoxels {
	enum Status : uint8_t {
		// Everything that hangs together was found, up to the limit of distance
		STATUS_FINISHED,
		// There are more voxels than allowed
		STATUS_LIMIT_VOXEL_COUNT,
		// The box around the voxels would be larger than allowed
		STATUS_LIMIT_SIZE,
		// The start is not loaded, or a found voxel connects towards one that is not loaded
		STATUS_NOT_LOADED,
		// The start has an ID that doesn't belong, or is outside of the bounds
		STATUS_START_DOES_NOT_BELONG,
		// The filter failed
		STATUS_CALLBACK_FAILED
	};

	Status status = STATUS_START_DOES_NOT_BELONG;
	// Channel in which IDs were searched
	uint8_t channel = 0;

	// The following have one item for each voxel, in the order of distance. The start is the first. If the search was
	// stopped, they have what was found before.

	StdVector<Vector3i> positions;
	// The smallest number of steps from the start
	StdVector<int32_t> distances;
	// What the voxels were when they were found
	StdVector<uint16_t> ids;

	// Around all positions. Empty if there are none.
	Box3i box;
};

// Finds voxels that hang together with the one at `start`. Changes nothing, and never calls the generator.
// Each block of voxels is copied when it is needed for the first time, while only that block is locked. So the search
// sees each block as it was at one moment, and is not disturbed by edits.
// Voxels outside of the bounds never belong.
// `filter` is optional. `data` must stay valid until the end, also if the filter frees what owns it.
void find_connected_voxels(
		VoxelData &data,
		const unsigned int channel,
		const Vector3i start,
		const VoxelConnectionTable &table,
		const ConnectedVoxelsLimits &limits,
		ConnectedVoxelsFilter *filter,
		ConnectedVoxels &result
);

} // namespace zylann::voxel

#endif // VOXEL_CONNECTED_VOXELS_H
