// Water, for the material of a VoxelBlockyFluid. It reads what is behind it, so it is drawn after opaque blocks.
shader_type spatial;

#include "block_data.gdshaderinc"

uniform sampler2D screen_texture : hint_screen_texture, repeat_disable, filter_linear_mipmap;
uniform sampler2D depth_texture : hint_depth_texture, repeat_disable, filter_nearest;
uniform vec3 water_color : source_color = vec3(0.1, 0.35, 0.4);
// How much red, green and blue light is lost per unit of water
uniform vec3 absorption = vec3(0.55, 0.22, 0.17);
uniform float wave_strength = 0.07;
uniform float wave_speed = 1.0;
uniform float refraction_strength = 0.6;

varying vec2 light;
varying vec3 world_position;
varying vec3 world_normal;

// Slope of the sum of a few waves going in different directions.
vec2 get_wave_slope(vec2 position, float time) {
	const vec2 waves[5] = {
		vec2(1.9, 0.7), vec2(-1.1, 2.3), vec2(3.1, -2.2), vec2(-3.7, -2.9), vec2(1.3, 5.3)
	};
	vec2 slope = vec2(0.0);
	for (int i = 0; i < 5; ++i) {
		float wave_length = length(waves[i]);
		slope += waves[i] / wave_length * cos(dot(waves[i], position) + time * sqrt(wave_length) * 1.4 + float(i));
	}
	return slope;
}

vec3 get_view_position(vec2 uv, mat4 inv_projection_matrix) {
	float depth = texture(depth_texture, uv).r;
	vec4 position = inv_projection_matrix * vec4(uv * 2.0 - 1.0, depth, 1.0);
	return position.xyz / position.w;
}

void vertex() {
	light = CUSTOM0.rg;
	world_position = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	world_normal = MODEL_NORMAL_MATRIX * NORMAL;
}

void fragment() {
	vec3 flat_normal = NORMAL;
	if (world_normal.y > 0.5) {
		vec2 slope = get_wave_slope(world_position.xz, TIME * wave_speed) * wave_strength;
		NORMAL = normalize((VIEW_MATRIX * vec4(-slope.x, 1.0, -slope.y, 0.0)).xyz);
	}

	// Refraction: look at the screen a bit aside. If something in front of the water is there, don't.
	vec2 uv = SCREEN_UV + (NORMAL - flat_normal).xy * refraction_strength / max(-VERTEX.z, 1.0);
	vec3 behind = get_view_position(uv, INV_PROJECTION_MATRIX);
	if (behind.z > VERTEX.z) {
		uv = SCREEN_UV;
		behind = get_view_position(uv, INV_PROJECTION_MATRIX);
	}

	// Fog: the more water there is on the way, the less gets through
	vec3 transmittance = exp(-absorption * distance(behind, VERTEX));
	EMISSION = textureLod(screen_texture, uv, 0.0).rgb * transmittance;
	ALBEDO = water_color * (1.0 - transmittance);

	ROUGHNESS = 0.05;
	SPECULAR = 0.35;
	IRRADIANCE = vec4(get_sky_light(light) + get_block_light(light), 1.0);
	RADIANCE = get_reflected_light(light);
}
