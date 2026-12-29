#include "blocky_model_bounds.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/conv.h"
#include <algorithm>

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

// Models of 4x4x4 voxels, or 1x31x1
const float MAX_SEARCHED_VOXELS = 128.f;

// Gets how many voxels can have a model that reaches a given position
float get_searched_voxel_count(const Vector3f bounds_min, const Vector3f bounds_max) {
	float count = 1.f;
	for (unsigned int axis = 0; axis < Vector3iUtil::AXIS_COUNT; ++axis) {
		// Sizes are not exact
		count *= Math::ceil(bounds_max[axis] - bounds_min[axis] - 0.01f) + 1.f;
	}
	return count;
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
	library.has_too_large_models = false;
	library.too_large_models_bounds_min = library.models_bounds_min;
	library.too_large_models_bounds_max = library.models_bounds_max;

	struct ModelBounds {
		Vector3f min;
		Vector3f max;
		float searched_voxel_count = 0.f;
	};
	StdVector<ModelBounds> models_bounds;
	for (const BakedModel &model : library.models) {
		ModelBounds bounds;
		if (try_get_model_bounds(model, bounds.min, bounds.max)) {
			bounds.min = math::min(library.models_bounds_min, bounds.min);
			bounds.max = math::max(library.models_bounds_max, bounds.max);
			bounds.searched_voxel_count = get_searched_voxel_count(bounds.min, bounds.max);
			models_bounds.push_back(bounds);
		}
	}
	std::stable_sort(models_bounds.begin(), models_bounds.end(), [](const ModelBounds &a, const ModelBounds &b) {
		return a.searched_voxel_count < b.searched_voxel_count;
	});

	for (const ModelBounds &bounds : models_bounds) {
		const Vector3f new_min = math::min(library.models_bounds_min, bounds.min);
		const Vector3f new_max = math::max(library.models_bounds_max, bounds.max);
		if (get_searched_voxel_count(new_min, new_max) <= MAX_SEARCHED_VOXELS) {
			library.models_bounds_min = new_min;
			library.models_bounds_max = new_max;
		} else {
			library.has_too_large_models = true;
			library.too_large_models_bounds_min = math::min(library.too_large_models_bounds_min, bounds.min);
			library.too_large_models_bounds_max = math::max(library.too_large_models_bounds_max, bounds.max);
		}
	}
}

} // namespace zylann::voxel::blocky
