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

} // namespace zylann::voxel::tests
