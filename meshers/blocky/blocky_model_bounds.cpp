#include "blocky_model_bounds.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"

namespace zylann::voxel::blocky {

namespace {

void expand_bounds(Span<const Vector3f> positions, bool &is_first, Vector3f &bounds_min, Vector3f &bounds_max) {
	for (const Vector3f &position : positions) {
		if (is_first) {
			bounds_min = position;
			bounds_max = position;
			is_first = false;
		} else {
			bounds_min = math::min(bounds_min, position);
			bounds_max = math::max(bounds_max, position);
		}
	}
}

} // namespace

bool try_get_model_bounds(const BakedModel &baked_model, Vector3f &out_min, Vector3f &out_max) {
	if (baked_model.empty) {
		return false;
	}
	const BakedModel::Model &model = baked_model.model;
	bool is_first = true;
	for (unsigned int i = 0; i < model.surface_count; ++i) {
		expand_bounds(to_span(model.surfaces[i].positions), is_first, out_min, out_max);
		for (const FixedArray<BakedModel::SideSurface, MAX_SURFACES> &side_surfaces : model.sides_surfaces) {
			expand_bounds(to_span(side_surfaces[i].positions), is_first, out_min, out_max);
		}
	}
	return !is_first;
}

void generate_models_bounds(BakedLibrary &library) {
	library.models_bounds_min = Vector3f(0.f, 0.f, 0.f);
	library.models_bounds_max = Vector3f(1.f, 1.f, 1.f);
	for (const BakedModel &model : library.models) {
		Vector3f model_min;
		Vector3f model_max;
		if (try_get_model_bounds(model, model_min, model_max)) {
			library.models_bounds_min = math::min(library.models_bounds_min, model_min);
			library.models_bounds_max = math::max(library.models_bounds_max, model_max);
		}
	}
}

} // namespace zylann::voxel::blocky
