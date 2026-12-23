#ifndef VOXEL_BLOCKY_LIGHT_H
#define VOXEL_BLOCKY_LIGHT_H

#include "../../constants/cube_tables.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_light.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/span.h"
#include "../../util/containers/std_vector.h"
#include "../../util/io/log.h"
#include "../../util/math/funcs.h"
#include "../../util/math/vector3f.h"
#include "blocky_baked_library.h"

namespace zylann::voxel::blocky {

// Fork patch: light of the vertices. Each has sky light, then block light: one component without color, or red, green
// and blue. Both kinds are smoothed by the same code, `N` is the number of components.
constexpr unsigned int UNCOLORED_LIGHT_COMPONENTS = 2;
constexpr unsigned int COLORED_LIGHT_COMPONENTS = 4;

// Reads the light channel (see storage/voxel_light.h) of the padded input buffer. To be used on the thread that created
// it, until another one is created.
struct LightSampler {
	// One of them is used, none if the light is uniform
	Span<const uint8_t> uncolored_data;
	Span<const uint16_t> colored_data;
	light::Levels uniform_levels;
	bool enabled = false;
	// What the vertices get. The buffer can have the other kind of light, for example while a terrain switches: light
	// without color is then white, and light with a color becomes the strongest of its colors.
	bool colored = false;

	static LightSampler create(const VoxelBuffer &voxels, const bool enabled, const bool colored) {
		LightSampler sampler;
		if (!enabled) {
			return sampler;
		}
		const VoxelBuffer::Depth depth = voxels.get_channel_depth(light::CHANNEL);
		if (!light::is_light_depth(depth)) {
			ZN_PRINT_ERROR_ONCE("VoxelMesherBlocky: the light channel must be 8-bit or 16-bit, light is not baked");
			return sampler;
		}
		sampler.colored = colored;
		Span<const uint8_t> bytes;
		if (voxels.get_channel_compression(light::CHANNEL) == VoxelBuffer::COMPRESSION_UNIFORM) {
			sampler.uniform_levels = light::get_levels(voxels, Vector3i());
		} else if (!voxels.get_channel_as_bytes_read_only(light::CHANNEL, bytes)) {
			return sampler;
		} else if (depth == light::UNCOLORED_DEPTH) {
			sampler.uncolored_data = bytes;
		} else if (colored) {
			sampler.colored_data = bytes.reinterpret_cast_to<const uint16_t>();
		} else {
			static thread_local StdVector<uint8_t> tls_uncolored_light;
			light::remove_color(bytes, tls_uncolored_light);
			sampler.uncolored_data = to_span(tls_uncolored_light);
		}
		sampler.enabled = true;
		return sampler;
	}

	inline unsigned int get_component_count() const {
		return colored ? COLORED_LIGHT_COMPONENTS : UNCOLORED_LIGHT_COMPONENTS;
	}

	// Levels from 0 to 15
	template <unsigned int N>
	inline FixedArray<uint8_t, N> get(const unsigned int voxel_index) const {
		static_assert(N == UNCOLORED_LIGHT_COMPONENTS || N == COLORED_LIGHT_COMPONENTS);
		FixedArray<uint8_t, N> dst;
		if constexpr (N == UNCOLORED_LIGHT_COMPONENTS) {
			if (uncolored_data.size() > 0) {
				const uint8_t v = uncolored_data[voxel_index];
				dst[0] = light::get_sky(v);
				dst[1] = light::get_block(v);
			} else {
				dst[0] = uniform_levels.sky;
				dst[1] = uniform_levels.get_block();
			}
		} else {
			light::Levels levels = uniform_levels;
			if (colored_data.size() > 0) {
				levels = light::unpack(colored_data[voxel_index], light::COLORED_DEPTH);
			} else if (uncolored_data.size() > 0) {
				levels = light::unpack(uncolored_data[voxel_index], light::UNCOLORED_DEPTH);
			}
			dst[0] = levels.sky;
			dst[1] = levels.red;
			dst[2] = levels.green;
			dst[3] = levels.blue;
		}
		return dst;
	}
};

// Light stored in voxels that block all light is always 0, so it must not darken their neighbors.
inline bool is_light_opaque(const BakedLibrary &lib, uint32_t voxel_id) {
	return voxel_id < lib.models.size() && lib.models[voxel_id].light_opacity >= light::MAX_LEVEL;
}

// Light from 0 to 1 at the 4 corners of a face, in the order of `Cube::g_side_corners`. All components of the first
// corner come first.
typedef FixedArray<float, 4 * COLORED_LIGHT_COMPONENTS> CornerLight;

// Smooth light: each corner of the face averages the light of the 4 voxels touching it in front of the face (like
// ambient occlusion), skipping voxels that block all light.
template <unsigned int N, typename Type_T>
void compute_corner_light(
		CornerLight &corner_light,
		const LightSampler &light_sampler,
		const BakedLibrary &library,
		const Span<const Type_T> type_buffer,
		const unsigned int voxel_index,
		const unsigned int side,
		const FixedArray<int, Cube::SIDE_COUNT> &side_neighbor_lut,
		const FixedArray<int, Cube::EDGE_COUNT> &edge_neighbor_lut,
		const FixedArray<int, Cube::CORNER_COUNT> &corner_neighbor_lut
) {
	const unsigned int front_index = voxel_index + side_neighbor_lut[side];

	for (unsigned int j = 0; j < 4; ++j) {
		const unsigned int corner = Cube::g_side_corners[side][j];
		FixedArray<unsigned int, N> sums;
		fill(sums, 0u);
		unsigned int count = 0;

		const auto add_sample = [&light_sampler, &sums, &count](const unsigned int i) {
			const FixedArray<uint8_t, N> levels = light_sampler.get<N>(i);
			for (unsigned int c = 0; c < N; ++c) {
				sums[c] += levels[c];
			}
			++count;
		};

		if (!is_light_opaque(library, type_buffer[front_index])) {
			add_sample(front_index);
		}
		unsigned int opaque_edges = 0;
		for (unsigned int k = 0; k < 4; ++k) {
			const unsigned int edge = Cube::g_side_edges[side][k];
			if (Cube::g_edge_corners[edge][0] != corner && Cube::g_edge_corners[edge][1] != corner) {
				continue;
			}
			const unsigned int edge_index = voxel_index + edge_neighbor_lut[edge];
			if (is_light_opaque(library, type_buffer[edge_index])) {
				++opaque_edges;
			} else {
				add_sample(edge_index);
			}
		}
		// Light does not leak diagonally between two opaque voxels
		if (opaque_edges < 2) {
			const unsigned int corner_index = voxel_index + corner_neighbor_lut[corner];
			if (!is_light_opaque(library, type_buffer[corner_index])) {
				add_sample(corner_index);
			}
		}
		if (count == 0) {
			add_sample(front_index);
		}

		const float k = 1.f / static_cast<float>(count * light::MAX_LEVEL);
		for (unsigned int c = 0; c < N; ++c) {
			corner_light[j * N + c] = static_cast<float>(sums[c]) * k;
		}
	}
}

// Blends the light of the corners at the position of each vertex on the face
template <unsigned int N>
void append_side_light(
		StdVector<float> &dst,
		const CornerLight &corner_light,
		const unsigned int side,
		const StdVector<Vector3f> &side_positions
) {
	const unsigned int vertex_count = side_positions.size();
	const unsigned int append_index = dst.size();
	dst.resize(append_index + vertex_count * N);
	float *w = dst.data() + append_index;

	for (unsigned int i = 0; i < vertex_count; ++i) {
		const Vector3f vp = side_positions[i];
		const float px = math::clamp(vp.x, 0.f, 1.f);
		const float py = math::clamp(vp.y, 0.f, 1.f);
		const float pz = math::clamp(vp.z, 0.f, 1.f);
		FixedArray<float, N> sums;
		fill(sums, 0.f);
		float weight_sum = 0.f;
		for (unsigned int j = 0; j < 4; ++j) {
			const Vector3f cp = Cube::g_corner_position[Cube::g_side_corners[side][j]];
			const float weight = (1.f - math::abs(px - cp.x)) * (1.f - math::abs(py - cp.y)) *
					(1.f - math::abs(pz - cp.z));
			for (unsigned int c = 0; c < N; ++c) {
				sums[c] += corner_light[j * N + c] * weight;
			}
			weight_sum += weight;
		}
		for (unsigned int c = 0; c < N; ++c) {
			if (weight_sum > 0.f) {
				w[i * N + c] = sums[c] / weight_sum;
			} else {
				w[i * N + c] = 0.25f *
						(corner_light[c] + corner_light[N + c] + corner_light[2 * N + c] + corner_light[3 * N + c]);
			}
		}
	}
}

// Inner geometry takes the light of its own voxel, or of its brightest neighbors if the voxel blocks all light (its own
// light is then 0)
template <unsigned int N>
void append_inner_light(
		StdVector<float> &dst,
		const LightSampler &light_sampler,
		const bool light_opaque,
		const unsigned int voxel_index,
		const FixedArray<int, Cube::SIDE_COUNT> &side_neighbor_lut,
		const unsigned int vertex_count
) {
	FixedArray<uint8_t, N> levels = light_sampler.get<N>(voxel_index);
	if (light_opaque) {
		fill(levels, uint8_t(0));
		for (unsigned int side = 0; side < Cube::SIDE_COUNT; ++side) {
			const FixedArray<uint8_t, N> side_levels = light_sampler.get<N>(voxel_index + side_neighbor_lut[side]);
			for (unsigned int c = 0; c < N; ++c) {
				levels[c] = math::max(levels[c], side_levels[c]);
			}
		}
	}
	const unsigned int append_index = dst.size();
	dst.resize(append_index + vertex_count * N);
	float *w = dst.data() + append_index;
	for (unsigned int i = 0; i < vertex_count; ++i) {
		for (unsigned int c = 0; c < N; ++c) {
			w[i * N + c] = static_cast<float>(levels[c]) / light::MAX_LEVEL;
		}
	}
}

} // namespace zylann::voxel::blocky

#endif // VOXEL_BLOCKY_LIGHT_H
