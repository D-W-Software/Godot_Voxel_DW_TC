// One material for every block except water. VoxelBlockyModel.shader_data tells what is special about a block.
shader_type spatial;

#include "block_data.gdshaderinc"

uniform sampler2D albedo_atlas : source_color, filter_nearest_mipmap, repeat_disable;
uniform sampler2D normal_atlas : hint_normal, filter_nearest_mipmap, repeat_disable;
uniform float emission_energy = 2.0;
uniform vec2 wind_direction = vec2(0.8, 0.6);
uniform float wind_speed = 2.0;
// 0 stops the wind
uniform float wind_strength = 1.0;

varying vec2 light;
varying float occlusion;
varying flat float emission;
varying flat int shader_data;

// Two random numbers from 0 to 1, always the same for the same voxel.
vec2 get_voxel_random(vec3 world_center) {
	ivec3 voxel = ivec3(floor(world_center));
	uint n = uint(voxel.x) * 1597334677u + uint(voxel.y) * 3812015801u + uint(voxel.z) * 2798796415u;
	n = (n ^ (n >> 15u)) * 2246822519u;
	n ^= n >> 13u;
	return vec2(float(n & 65535u), float(n >> 16u)) / 65535.0;
}

vec3 get_sway(int kind, float height, vec3 world_center) {
	vec2 random = get_voxel_random(world_center);
	vec2 random_offset = random - 0.5;
	// Gusts travel along the wind, and each voxel is a bit early or late
	float phase = TIME * wind_speed - dot(world_center.xz, wind_direction) * 0.7 + random.x * 2.5;
	float wave = (sin(phase) * 0.7 + sin(phase * 2.3 + random.y * TAU) * 0.3) * wind_strength;
	if (kind == SWAY_PLANT) {
		// Nothing moves at the ground, the top moves most
		vec2 sway = random_offset * 0.3 + wind_direction * (wave * 0.18 * height * height);
		return vec3(sway.x, 0.0, sway.y);
	}
	// Leaves move as whole blocks
	vec2 sway = random_offset * 0.08 + wind_direction * (wave * 0.05);
	return vec3(sway.x, wave * 0.025, sway.y);
}

// Also runs in the shadow pass, so shadows move with the blocks.
void vertex() {
	light = CUSTOM0.rg;
	occlusion = CUSTOM1.b;
	emission = CUSTOM1.a;
	shader_data = unpack_shader_data(CUSTOM1);

	int sway_kind = shader_data & 15;
	if (sway_kind != SWAY_NONE) {
		vec3 center = get_voxel_center(VERTEX, CUSTOM2);
		float height = VERTEX.y - (center.y - 0.5);
		VERTEX += get_sway(sway_kind, height, (MODEL_MATRIX * vec4(center, 1.0)).xyz);
	}
}

void fragment() {
	vec4 color = texture(albedo_atlas, UV);
	// COLOR is the color of the model, times the tint. It is stored as picked in the editor, which is not linear.
	ALBEDO = color.rgb * pow(COLOR.rgb, vec3(2.2));
	ALPHA = color.a;
	ALPHA_SCISSOR_THRESHOLD = 0.5;
	NORMAL_MAP = texture(normal_atlas, UV).rgb;

	ROUGHNESS = 1.0 - float((shader_data >> 4) & 15) / 15.0;
	METALLIC = float((shader_data >> 8) & 15) / 15.0;
	EMISSION = ALBEDO * emission * emission_energy;

	// Voxel light replaces the ambient light of the environment. The sun is not part of it: it lights the block as
	// usual, with its shadows.
	IRRADIANCE = vec4(get_sky_light(light) + get_block_light(light), 1.0);
	RADIANCE = get_reflected_light(light);
	AO = occlusion;
}
