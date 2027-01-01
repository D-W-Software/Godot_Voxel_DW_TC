// Shared by the shaders of this demo: the data VoxelMesherBlocky writes to CUSTOM0, CUSTOM1 and CUSTOM2, and the
// light of voxels. The material sets the colors and energies, so all blocks follow the time of day.

// Meaning of VoxelBlockyModel.shader_data in this demo. It is up to each project.
// Bits 0 to 3: how the block moves. Bits 4 to 7: smoothness. Bits 8 to 11: metallic.
const int SWAY_NONE = 0;
const int SWAY_PLANT = 1;
const int SWAY_LEAVES = 2;

uniform vec3 sky_light_color : source_color = vec3(0.75, 0.85, 1.0);
uniform float sky_light_energy = 0.5;
uniform vec3 block_light_color : source_color = vec3(1.0, 0.75, 0.45);
uniform float block_light_energy = 1.5;
// Light levels fall by the same amount per voxel. A curve above 1 makes the light fade faster near its source.
uniform float light_curve = 2.0;

int unpack_shader_data(vec4 custom1) {
	return int(round(custom1.r * 255.0) + round(custom1.g * 255.0) * 256.0);
}

vec3 get_voxel_center(vec3 vertex, vec4 custom2) {
	return vertex + custom2.xyz * 127.0 / 64.0;
}

// `light` is CUSTOM0.rg: sky light and block light, from 0 to 1.
vec3 get_sky_light(vec2 light) {
	return sky_light_color * sky_light_energy * pow(clamp(light.r, 0.0, 1.0), light_curve);
}

vec3 get_block_light(vec2 light) {
	return block_light_color * block_light_energy * pow(clamp(light.g, 0.0, 1.0), light_curve);
}

// For RADIANCE. The sky is only reflected where its light gets, and where block light is not much stronger. Elsewhere,
// reflections have the color of the light of voxels.
vec4 get_reflected_light(vec2 light) {
	vec3 sky = get_sky_light(light);
	vec3 block = get_block_light(light);
	float sky_amount = light.r * dot(sky, vec3(1.0)) / max(dot(sky + block * 0.3, vec3(1.0)), 0.0001);
	return vec4(sky + block, 1.0 - clamp(sky_amount, 0.0, 1.0));
}
