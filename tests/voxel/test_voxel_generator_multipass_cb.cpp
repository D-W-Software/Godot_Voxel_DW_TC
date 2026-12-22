#include "test_voxel_generator_multipass_cb.h"
#include "../../constants/voxel_constants.h"
#include "../../generators/multipass/voxel_generator_multipass_cb.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

void test_voxel_generator_multipass_cb_debug_column() {
	struct L {
		static void test_column(int pass_count, int extent, int height) {
			Ref<VoxelGeneratorMultipassCB> generator;
			generator.instantiate();
			generator->set_pass_count(pass_count);
			// The first pass cannot have an extent
			for (int pass_index = 1; pass_index < pass_count; ++pass_index) {
				generator->set_pass_extent_blocks(pass_index, extent);
			}
			generator->set_column_height_blocks(height);

			const TypedArray<godot::VoxelBuffer> column = generator->debug_generate_test_column(Vector2i(-3, 5));
			ZN_TEST_ASSERT(column.size() == height);

			const Vector3i expected_block_size = Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2);
			for (int i = 0; i < column.size(); ++i) {
				const Ref<godot::VoxelBuffer> block = column[i];
				ZN_TEST_ASSERT(block.is_valid());
				ZN_TEST_ASSERT(block->get_buffer().get_size() == expected_block_size);
			}
		}
	};

	for (int pass_count = 1; pass_count <= VoxelGeneratorMultipassCB::MAX_PASSES; ++pass_count) {
		for (int extent = 1; extent <= VoxelGeneratorMultipassCB::MAX_PASS_EXTENT; ++extent) {
			L::test_column(pass_count, extent, 0);
			L::test_column(pass_count, extent, 1);
			L::test_column(pass_count, extent, 8);
			L::test_column(pass_count, extent, VoxelGeneratorMultipassCB::MAX_COLUMN_HEIGHT_BLOCKS);
		}
	}
}

} // namespace zylann::voxel::tests
