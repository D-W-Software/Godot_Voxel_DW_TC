#ifndef VOXEL_BLOCKY_SIDE_CONNECTIONS_H
#define VOXEL_BLOCKY_SIDE_CONNECTIONS_H

#include "blocky_baked_library.h"

namespace zylann::voxel::blocky {

// Finds which sides of a model can use connected textures, and which directions their UVs follow. Sets
// `connectable_sides_mask` and `side_uv_directions`. Must run after the geometry of the model is baked (and rotated).
void bake_side_connections(BakedModel &baked_model);

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_SIDE_CONNECTIONS_H
