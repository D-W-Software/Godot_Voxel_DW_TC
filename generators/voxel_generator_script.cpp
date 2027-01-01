#include "voxel_generator_script.h"
#include "../constants/voxel_string_names.h"
#include "../storage/voxel_buffer_gd.h"
#include "../util/godot/check_ref_ownership.h"
#include "../util/godot/classes/engine.h"
#include "../util/godot/classes/script.h"

#ifdef ZN_GODOT
#include "../util/godot/core/class_db.h"
#endif

namespace zylann::voxel {

VoxelGeneratorScript::VoxelGeneratorScript() {}

VoxelGenerator::Result VoxelGeneratorScript::generate_block(VoxelGenerator::VoxelQueryData input) {
	Result result;

	// Create a temporary wrapper so Godot can pass it to scripts
	Ref<godot::VoxelBuffer> buffer_wrapper(
			memnew(godot::VoxelBuffer(static_cast<godot::VoxelBuffer::Allocator>(input.voxel_buffer.get_allocator())))
	);
	buffer_wrapper.instantiate();
	buffer_wrapper->get_buffer().copy_format(input.voxel_buffer);
	buffer_wrapper->get_buffer().create(input.voxel_buffer.get_size());

	{
		ZN_GODOT_CHECK_REF_COUNT_DOES_NOT_CHANGE(buffer_wrapper);
		if (!GDVIRTUAL_CALL(_generate_block, buffer_wrapper, input.origin_in_voxels, input.lod)) {
			WARN_PRINT_ONCE("VoxelGeneratorScript::_generate_block is unimplemented!");
		}
	}

	// The wrapper is discarded
	buffer_wrapper->get_buffer().move_to(input.voxel_buffer);

	// We may expose this to scripts the day it actually gets used
	// if (ret.get_type() == Variant::DICTIONARY) {
	// 	Dictionary d = ret;
	// 	result.max_lod_hint = d.get("max_lod_hint", false);
	// }

	return result;
}

int VoxelGeneratorScript::get_used_channels_mask() const {
	int mask = 0;
	if (!GDVIRTUAL_CALL(_get_used_channels_mask, mask)) {
		WARN_PRINT_ONCE("VoxelGeneratorScript::_get_used_channels_mask is unimplemented!");
	}
	return mask;
}

bool VoxelGeneratorScript::get_surface_heights(
		Vector2i origin,
		Vector2i size,
		unsigned int step,
		Span<int32_t> out_heights
) {
	if (step == 1) {
		return call_get_surface_heights(origin, size, out_heights);
	}
	// Scripts give the heights of adjacent columns, so ask for each column alone
	unsigned int i = 0;
	for (int dz = 0; dz < size.y; ++dz) {
		for (int dx = 0; dx < size.x; ++dx) {
			const Vector2i column = origin + Vector2i(dx, dz) * static_cast<int>(step);
			if (!call_get_surface_heights(column, Vector2i(1, 1), out_heights.sub(i, 1))) {
				return false;
			}
			// Lower corner of the voxel containing that height
			out_heights[i] &= ~static_cast<int32_t>(step - 1);
			++i;
		}
	}
	return true;
}

bool VoxelGeneratorScript::call_get_surface_heights(Vector2i origin, Vector2i size, Span<int32_t> out_heights) {
	PackedInt32Array heights;
	if (!GDVIRTUAL_CALL(_get_surface_heights, origin, size, heights)) {
		// Not implemented: no hint
		return false;
	}
	if (heights.size() == 0) {
		return false;
	}
	ERR_FAIL_COND_V_MSG(
			static_cast<size_t>(heights.size()) != out_heights.size(),
			false,
			"_get_surface_heights must return one height per column (size.x * size.y), or an empty array"
	);
	for (unsigned int i = 0; i < out_heights.size(); ++i) {
		out_heights[i] = heights[i];
	}
	return true;
}

bool VoxelGeneratorScript::is_runnable() const {
	Ref<Script> my_script = get_script();
	if (my_script.is_null()) {
		return false;
	}
	if (Engine::get_singleton()->is_editor_hint()) {
		return my_script->is_tool();
	}
	return true;
}

void VoxelGeneratorScript::_bind_methods() {
	GDVIRTUAL_BIND(_generate_block, "out_buffer", "origin_in_voxels", "lod");
	GDVIRTUAL_BIND(_get_used_channels_mask);
	GDVIRTUAL_BIND(_get_surface_heights, "origin", "size");
}

} // namespace zylann::voxel
