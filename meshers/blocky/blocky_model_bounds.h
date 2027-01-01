#ifndef VOXEL_BLOCKY_MODEL_BOUNDS_H
#define VOXEL_BLOCKY_MODEL_BOUNDS_H

#include "blocky_baked_library.h"

namespace zylann::voxel::blocky {

// Gets the bounds of the geometry of a model, relative to its voxel. Returns false if it has none.
bool try_get_model_bounds(const BakedModel &baked_model, Vector3f &out_min, Vector3f &out_max);

// Fills the bounds of models in the library. Called when the library is baked.
// Finding the models that reach a position takes time in proportion to the volume of the bounds of all of them
// together, so it is limited. The smallest models are included first. Those that do not fit are too large.
void generate_models_bounds(BakedLibrary &library);

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_MODEL_BOUNDS_H
