#ifndef VOXEL_BLOCKY_SHADER_DATA_H
#define VOXEL_BLOCKY_SHADER_DATA_H

#include "../../storage/voxel_light.h"
#include "../../util/math/funcs.h"
#include "blocky_baked_library.h"
#include "voxel_mesher_blocky.h"

namespace zylann::voxel::blocky {

// Steps per voxel of the offsets stored in vertices. A corner of a cube is 32 steps away from the center, so it is
// stored exactly.
constexpr float SHADER_DATA_OFFSET_STEPS = 64.f;

// Normalized signed bytes are decoded as `max(value / 127, -1)`, so -128 is not used.
inline uint8_t encode_shader_data_offset(const float offset) {
	const float steps = math::clamp(offset * SHADER_DATA_OFFSET_STEPS, -127.f, 127.f);
	// Rounds to the nearest step. Positive numbers are used because casting is faster than calling a rounding function.
	return static_cast<uint8_t>(static_cast<int>(steps + 127.5f) - 127);
}

// Writes the shader data of all the vertices at the end of `arrays` that don't have it yet. They must all belong to the
// given voxel. `pos` is the position of the voxel in the mesh, before LOD scaling. Vertices without occlusion are not
// darkened.
inline void append_shader_data(VoxelMesherBlocky::Arrays &arrays, const BakedModel &voxel, const Vector3f pos) {
	const unsigned int vertex_count = arrays.positions.size();
	const unsigned int begin = arrays.shader_data.size() / 4;

	arrays.occlusion.resize(vertex_count, 1.f);
	arrays.shader_data.resize(vertex_count * 4);
	arrays.center_offsets.resize(vertex_count * 4);

	const uint8_t data_low = voxel.shader_data & 0xff;
	const uint8_t data_high = voxel.shader_data >> 8;
	const uint8_t emission = (voxel.light_emission * 255) / light::MAX_LEVEL;
	const Vector3f center = pos + Vector3f(0.5f, 0.5f, 0.5f);

	uint8_t *data_w = arrays.shader_data.data();
	uint8_t *offsets_w = arrays.center_offsets.data();

	for (unsigned int i = begin; i < vertex_count; ++i) {
		data_w[i * 4] = data_low;
		data_w[i * 4 + 1] = data_high;
		data_w[i * 4 + 2] = static_cast<uint8_t>(math::clamp(arrays.occlusion[i], 0.f, 1.f) * 255.f + 0.5f);
		data_w[i * 4 + 3] = emission;

		const Vector3f offset = center - arrays.positions[i];
		offsets_w[i * 4] = encode_shader_data_offset(offset.x);
		offsets_w[i * 4 + 1] = encode_shader_data_offset(offset.y);
		offsets_w[i * 4 + 2] = encode_shader_data_offset(offset.z);
		offsets_w[i * 4 + 3] = 0;
	}
}

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_SHADER_DATA_H
