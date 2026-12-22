#ifndef VOXEL_BLOCKY_CONNECTIVITY_H
#define VOXEL_BLOCKY_CONNECTIVITY_H

#include "../../storage/voxel_buffer.h"
#include "../../util/containers/span.h"
#include "../../util/math/vector3i.h"
#include "blocky_baked_library.h"
#include <cstdint>

// Face-to-face visibility graph of a mesh block ("cave culling" data, as in Minecraft's chunk visibility graph).
// For each pair of faces of the block, tells whether there is a path through open (non-opaque) voxels inside the
// block going from one face to the other. Hiding blocks the camera cannot see uses this, by flooding mesh blocks
// from the one containing the camera.

namespace zylann::voxel::blocky {

// Faces of a mesh block, as used in connectivity masks. Unlike `Cube::Side`, the index is `axis * 2 + positive`.
enum ConnectivityFace : uint8_t {
	CONNECTIVITY_FACE_NEGATIVE_X = 0,
	CONNECTIVITY_FACE_POSITIVE_X,
	CONNECTIVITY_FACE_NEGATIVE_Y,
	CONNECTIVITY_FACE_POSITIVE_Y,
	CONNECTIVITY_FACE_NEGATIVE_Z,
	CONNECTIVITY_FACE_POSITIVE_Z,
	CONNECTIVITY_FACE_COUNT
};

static constexpr unsigned int CONNECTIVITY_PAIR_COUNT = 15;
// No face sees another (solid block).
static constexpr uint16_t CONNECTIVITY_NONE = 0;
// Every face sees every other (empty block). Also the conservative value used when connectivity is not known.
static constexpr uint16_t CONNECTIVITY_ALL = (1 << CONNECTIVITY_PAIR_COUNT) - 1;

// Index of the bit of the pair of faces `a` and `b` (`a != b`, in any order) in a connectivity mask, from 0 to 14.
inline unsigned int get_connectivity_pair_bit_index(unsigned int a, unsigned int b) {
	if (a > b) {
		const unsigned int t = a;
		a = b;
		b = t;
	}
	// Pairs are ordered (0,1), (0,2) ... (0,5), (1,2) ... (4,5)
	return (a * (2 * CONNECTIVITY_FACE_COUNT - a - 1)) / 2 + (b - a - 1);
}

inline bool are_faces_connected(const uint16_t connectivity_mask, const unsigned int a, const unsigned int b) {
	return (connectivity_mask & (1 << get_connectivity_pair_bit_index(a, b))) != 0;
}

// Connectivity mask of a single region of open voxels touching the faces in `faces_mask` (bits indexed by
// `ConnectivityFace`): every pair of those faces is connected.
uint16_t get_connectivity_from_faces(const uint8_t faces_mask);

// A voxel blocks the view only if its model is a full opaque cube. Anything else (air, transparent or partial
// models, fluids, unknown IDs) is open.
inline bool is_model_opaque_for_connectivity(const BakedLibrary &library, const uint32_t model_id) {
	if (model_id >= library.models.size()) {
		return false;
	}
	const BakedModel &model = library.models[model_id];
	return !model.empty && model.model.full_sides_mask == 0b111111 && model.transparency_index == 0 &&
			model.culls_neighbors && model.fluid_index == NULL_FLUID_INDEX;
}

// Fills `library.connectivity_opaque` from its models. Called when the library is baked, after side culling
// information is computed.
void generate_connectivity_opacity(BakedLibrary &library);

// Computes the connectivity mask of a mesh block from its padded type channel (ZXY order, `padding` voxels of
// neighbors on each side, which are ignored). Cost is linear in the voxel count. Needs
// `library.connectivity_opaque` (model IDs outside of it are open).
// Returns `CONNECTIVITY_ALL` if the block is taller than 32 voxels without padding.
uint16_t compute_connectivity(
		const Span<const uint8_t> type_buffer_raw,
		const VoxelBuffer::Depth depth,
		const Vector3i padded_size,
		const unsigned int padding,
		const BakedLibrary &library
);

// Same for a block whose voxels all have the same model.
inline uint16_t compute_connectivity_uniform(const uint32_t model_id, const BakedLibrary &library) {
	return model_id < library.connectivity_opaque.size() && library.connectivity_opaque[model_id] != 0
			? CONNECTIVITY_NONE
			: CONNECTIVITY_ALL;
}

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_CONNECTIVITY_H
