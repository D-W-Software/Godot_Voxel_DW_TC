#ifndef VOXEL_INSTANCER_TASK_OUTPUT_QUEUE_H
#define VOXEL_INSTANCER_TASK_OUTPUT_QUEUE_H

#include "../../util/containers/std_vector.h"
#include "../../util/math/transform3f.h"
#include "../../util/math/vector3i.h"
#include "../../util/thread/mutex.h"
#include <cstdint>

namespace zylann::voxel {

struct InstanceLoadingTaskOutput {
	Vector3i render_block_position;
	// Load that this result comes from. See `VoxelInstancer::Block::load_id`.
	uint32_t load_id = 0;
	uint16_t layer_id;
	// If true, there was nothing to load and nothing to generate. Only tells that loading is done.
	bool nothing_to_load = false;
	// If true, the stream could not tell which instances are saved there. The block must stay in the loading state.
	bool read_failed = false;
	// Tells which parts of the block contain edited data (non-generated).
	// When data chunks are half the size of render chunks, this is 8 bits in XYZ order.
	uint8_t edited_mask;
	StdVector<Transform3f> transforms;
};

struct InstancerTaskOutputQueue {
	StdVector<InstanceLoadingTaskOutput> results;
	Mutex mutex;
};

} // namespace zylann::voxel

#endif // VOXEL_INSTANCER_TASK_OUTPUT_QUEUE_H
