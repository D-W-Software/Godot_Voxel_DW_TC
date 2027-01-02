#include "test_voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../util/testing/test_macros.h"
#include <array>

namespace zylann::voxel::tests {

void test_voxel_blocky_model_cube_invalid_side() {
	Ref<VoxelBlockyModelCube> model;
	model.instantiate();

	for (int side = 0; side < VoxelBlockyModel::SIDE_COUNT; ++side) {
		model->set_tile(static_cast<VoxelBlockyModel::Side>(side), Vector2i(side + 1, side + 2));
	}

	const std::array<int, 3> invalid_sides = { -1, VoxelBlockyModel::SIDE_COUNT, 1000 };
	for (const int side : invalid_sides) {
		model->set_tile(static_cast<VoxelBlockyModel::Side>(side), Vector2i(20, 20));
		ZN_TEST_ASSERT(model->get_tile(static_cast<VoxelBlockyModel::Side>(side)) == Vector2i());
	}

	for (int side = 0; side < VoxelBlockyModel::SIDE_COUNT; ++side) {
		ZN_TEST_ASSERT(model->get_tile(static_cast<VoxelBlockyModel::Side>(side)) == Vector2i(side + 1, side + 2));
	}
}

void test_voxel_blocky_model_cube_custom_collision_box() {
	const AABB custom_box(Vector3(0.125, 0.0, 0.25), Vector3(0.5, 0.75, 0.125));
	const AABB second_box(Vector3(0, 0, 0), Vector3(0.25, 1, 0.25));

	const auto has_boxes = [](const Ref<VoxelBlockyModelCube> &model, Span<const AABB> expected) {
		const Span<const AABB> boxes = model->get_collision_aabbs();
		bool is_same = boxes.size() == expected.size();
		for (size_t i = 0; i < boxes.size() && is_same; ++i) {
			is_same = boxes[i].is_equal_approx(expected[i]);
		}
		return is_same;
	};

	// The box of the cube follows its height
	{
		Ref<VoxelBlockyModelCube> model;
		model.instantiate();
		for (const float height : { 0.75f, 0.3f, 1.f, 0.5f }) {
			model->set_height(height);
			const AABB box(Vector3(0, 0, 0), Vector3(1, height, 1));
			ZN_TEST_ASSERT(has_boxes(model, Span<const AABB>(&box, 1)));
		}
		Ref<VoxelBlockyModelCube> copy = model->duplicate();
		const AABB box(Vector3(0, 0, 0), Vector3(1, 0.5, 1));
		ZN_TEST_ASSERT(has_boxes(copy, Span<const AABB>(&box, 1)));
		// With a second box too
		const std::array<AABB, 2> boxes = { box, second_box };
		model->set_collision_aabbs(Span<const AABB>(boxes.data(), boxes.size()));
		model->set_height(0.25f);
		const std::array<AABB, 2> expected = { AABB(Vector3(0, 0, 0), Vector3(1, 0.25, 1)), second_box };
		ZN_TEST_ASSERT(has_boxes(model, Span<const AABB>(expected.data(), expected.size())));
	}
	// Custom boxes stay, in any order of the properties
	for (int order = 0; order < 2; ++order) {
		const std::array<AABB, 2> boxes = { custom_box, second_box };
		const Span<const AABB> boxes_span(boxes.data(), boxes.size());
		Ref<VoxelBlockyModelCube> model;
		model.instantiate();
		if (order == 0) {
			model->set_collision_aabbs(boxes_span);
			model->set_height(0.75f);
		} else {
			model->set_height(0.75f);
			model->set_collision_aabbs(boxes_span);
		}
		ZN_TEST_ASSERT(has_boxes(model, boxes_span));
		Ref<VoxelBlockyModelCube> copy = model->duplicate();
		ZN_TEST_ASSERT(copy->get_height() == 0.75f);
		ZN_TEST_ASSERT(has_boxes(copy, boxes_span));
	}
	// No boxes stay none
	{
		Ref<VoxelBlockyModelCube> model;
		model.instantiate();
		model->set_collision_aabbs(Span<const AABB>());
		model->set_height(0.5f);
		ZN_TEST_ASSERT(has_boxes(model, Span<const AABB>()));
	}
}

} // namespace zylann::voxel::tests
