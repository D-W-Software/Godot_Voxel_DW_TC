#ifndef VOXEL_VOLUME_SERIALIZER_H
#define VOXEL_VOLUME_SERIALIZER_H

#include "../../storage/voxel_buffer.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/variant.h"
#include "../../util/math/box3i.h"
#include <cstdint>
#include <memory>

namespace zylann::voxel {

class VoxelData;
struct VoxelFormat;

// Turns the blocks of a `VoxelVolume` into bytes and back. The format is described in
// `doc/source/specs/volume_format_v1.md`.
namespace VolumeSerializer {

static constexpr uint8_t FORMAT_VERSION = 1;
// Loading never reserves more than this for encoded metadata, in addition to what the voxels can take
static constexpr uint32_t MAX_METADATA_SIZE = 16 * 1024 * 1024;
// How many arrays and dictionaries can be inside of each other in metadata
static constexpr unsigned int MAX_METADATA_DEPTH = 100;

struct Block {
	Vector3i position;
	std::shared_ptr<VoxelBuffer> voxels;
};

struct LoadedVolume {
	Vector3i origin;
	StdVector<Block> blocks;
	// Smallest box with all voxels that are not air or have metadata
	Box3i used_box;
};

// `block_positions` must have all blocks that are not empty, in any order. Prints an error and returns false if the
// blocks can't be saved.
bool save(VoxelData &data, StdVector<Vector3i> block_positions, const Vector3i origin, StdVector<uint8_t> &dst);

// The bytes can have anything in them. Prints an error if they can't be loaded, and `out_volume` must not be used then.
Error load(
		Span<const uint8_t> bytes,
		const VoxelFormat &volume_format,
		const Box3i bounds,
		const int max_size,
		LoadedVolume &out_volume
);

} // namespace VolumeSerializer
} // namespace zylann::voxel

#endif // VOXEL_VOLUME_SERIALIZER_H
