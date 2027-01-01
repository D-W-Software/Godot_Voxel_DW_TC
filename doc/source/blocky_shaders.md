Shaders for blocky terrain
===========================

[VoxelMesherBlocky](api/VoxelMesherBlocky.md) can give shaders more than positions and texture coordinates: the light of voxels, a number chosen for each block, ambient occlusion, how much a block glows, and where the center of its voxel is. This page tells how to read this data, shows example shaders using it, and which effects of Godot go well with them.

The code on this page comes from a demo made of plain generated blocks. It is in the folder `project/demos/block_shaders` of the [repository](https://github.com/D-W-Software/Godot_Voxel_DW_TC). To try it, build the extension, open `project/` in Godot with the Forward+ renderer and run `block_shaders.tscn`. Left and right change the time of day, up and down go through the views.

!!! note
	The Compatibility renderer of Godot 4.7 and older only gives shaders the first component of `CUSTOM1` and `CUSTOM2`, so these examples need Forward+ or Mobile there.


Data available to shaders
--------------------------

Data                 | Content                                                                                   | How to get it
---------------------|-------------------------------------------------------------------------------------------|----------------
`CUSTOM0.r`          | Sky light, from 0 to 1                                                                    | `VoxelMesherBlocky.light_enabled` and `VoxelTerrain.light_enabled`
`CUSTOM0.g`          | Block light, from 0 to 1                                                                  | Same
`CUSTOM1.r`, `.g`    | Low and high bytes of `VoxelBlockyModel.shader_data`, a number from 0 to 65535            | `VoxelMesherBlocky.shader_data_enabled`
`CUSTOM1.b`          | Ambient occlusion, from 0 (black) to 1 (not darkened)                                     | Same
`CUSTOM1.a`          | `VoxelBlockyModel.light_emission` divided by 15                                           | Same
`CUSTOM2.xyz`        | Offset from the vertex to the center of its voxel. Multiply it by `127.0 / 64.0`          | Same
`COLOR`              | `VoxelBlockyModel.color`, times the tint, times ambient occlusion                         | Always. The tint needs `VoxelMesherBlocky.tint_mode`
`TANGENT`, `BINORMAL`| Directions of the texture, for normal maps                                                | `VoxelBlockyLibraryBase.bake_tangents`, on by default

- **Light** is explained in [VoxelTerrain.light_enabled](api/VoxelTerrain.md#i_light_enabled) and [VoxelMesherBlocky.light_enabled](api/VoxelMesherBlocky.md#i_light_enabled). It is smooth: it already blends between voxels. With `VoxelTerrain.colored_light_enabled`, `CUSTOM0.g` is the level of the strongest of the three colors: the mesh does not contain the color.
- **Shader data** means what you want. In the demo, 4 bits tell how a block moves in the wind, 4 bits how smooth it is and 4 bits how metallic it is. This way, one material is enough for all blocks, so they are drawn together. Read it in `vertex()` and pass it to `fragment()` in a `flat` varying, otherwise it gets interpolated. The library must be baked again after changing it.
- **Tint** is a color per voxel, for example to vary the color of grass. With `TINT_RAW_COLOR`, it comes from the color channel of voxels, and is multiplied into `COLOR`. Colors are stored as you picked them, so convert `COLOR` to linear in the shader, as the demo does.
- **Ambient occlusion** is multiplied into `COLOR` by default, which also darkens sunlight. If your shader uses `CUSTOM1.b`, turn off `occlusion_in_color`, or it is applied twice.
- **Tangents** let you use `NORMAL_MAP`. Fluids don't have tangents of their own.
- With LODs, the offset in `CUSTOM2` is in voxels of the LOD of the mesh. Multiply it by `pow(2.0, lod_index)`.

This is how the demo turns the data on:

```gdscript
func _create_terrain() -> void:
	var mesher := VoxelMesherBlocky.new()
	mesher.library = _create_library()
	mesher.light_enabled = true
	mesher.shader_data_enabled = true
	# The shader applies ambient occlusion itself, to the light of voxels only
	mesher.occlusion_in_color = false

	terrain = VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = WorldGenerator.new()
	terrain.light_enabled = true
	terrain.bounds = AABB(Vector3(-48, -16, -48), Vector3(96, 48, 96))
	terrain.max_view_distance = 128
	add_child(terrain)
	terrain.add_child(VoxelViewer.new())
```

And this is how it packs numbers into `shader_data`, for instance `metal.shader_data = _pack_shader_data(0, 0.7, 1.0)`:

```gdscript
func _pack_shader_data(sway: int, smoothness := 0.0, metallic := 0.0) -> int:
	return sway | (roundi(smoothness * 15.0) << 4) | (roundi(metallic * 15.0) << 8)
```

The shaders of the demo share a file which unpacks the data and computes light, `block_data.gdshaderinc`:

```glsl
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
```


Terrain
--------

This is `block_terrain.gdshader`, the material of all blocks except water:

```glsl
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
```

### Light

The light of voxels is used as ambient light: writing it to `IRRADIANCE` replaces the ambient light of the environment. A `DirectionalLight3D` still lights blocks and casts shadows as in any scene. Outside, both add up. In a cave there is no sky light, and the sun is hidden by the ground above, so only block light remains.

`RADIANCE` does the same for reflections. Without it, shiny blocks would reflect the sky inside caves, and metal beside a lamp would stay black at night.

Meshes contain levels of light, not colors. The colors are uniforms, so changing the time of day only takes a few parameters and no block has to be meshed again:

```gdscript
func _update_time_of_day() -> void:
	if not is_node_ready():
		return
	var angle := (time_of_day - 6.0) / 12.0 * PI
	var sun_direction := Vector3(cos(angle), sin(angle), 0.4).normalized()
	var daylight := smoothstep(-0.15, 0.35, sun_direction.y)

	# The sun lights blocks as in any scene
	sun.basis = Basis.looking_at(-sun_direction)
	sun.light_energy = 1.1 * smoothstep(0.0, 0.2, sun_direction.y)
	sun.light_color = Color(1.0, 0.6, 0.35).lerp(Color(1.0, 0.96, 0.9), daylight)
	sun.visible = sun.light_energy > 0.0
	environment.background_energy_multiplier = lerpf(0.04, 1.0, daylight)

	# The light of the sky comes from voxels. Blocks don't have to be meshed again when it changes.
	for material: ShaderMaterial in [terrain_material, water_material]:
		material.set_shader_parameter("sky_light_color", Color(0.4, 0.5, 0.9).lerp(Color(0.75, 0.86, 1.0), daylight))
		material.set_shader_parameter("sky_light_energy", lerpf(0.06, 0.5, daylight))
```

With many materials, [global uniforms](https://docs.godotengine.org/en/stable/tutorials/shaders/shader_reference/shading_language.html#global-uniforms) avoid setting each of them.

!!! warning
	The sun has no shadow beyond `directional_shadow_max_distance`, so it lights caves that are further than this. Make the distance large enough for the caves that players can see.

### Wind

Vertices move in `vertex()`. Godot also runs this function when it draws shadows, so shadows follow. The center of the voxel gives two things:

- The height of the vertex in its voxel. The movement of plants is multiplied by the square of it, so it is zero at the ground.
- The position of the voxel in the world. All vertices of a voxel get the same random numbers from it, so each plant has its own place and its own rhythm, without falling apart.

Leaves move as whole blocks, so small gaps can open between them. In the demo they have `culls_neighbors` turned off and a `transparency_index` of 1, so there are always faces behind these gaps. Keep the movement of blocks small: collisions, light and culling don't follow it.

### Glowing and shiny blocks

Emission comes from `CUSTOM1.a`, so blocks that emit light in the voxel world also look like it. The halo around them is the `glow` effect of the environment. `ROUGHNESS` and `METALLIC` come from `shader_data`.

The material uses `ALPHA_SCISSOR_THRESHOLD` for leaves and plants. This makes drawing full blocks a bit slower too. If it matters in your project, use a second material without it for them.


Water
------

This is `block_water.gdshader`, the `material` of the [VoxelBlockyFluid](api/VoxelBlockyFluid.md):

```glsl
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
```

- **Normals** come from the slope of a few waves, computed from the position in the world, so they continue from block to block. Only the normal moves, not the surface.
- **Refraction** reads the screen with a small offset. The screen texture only has opaque things in it, so other transparent objects can't be seen through this water.
- **Fog** depends on the distance between the surface and what is behind it. Each color fades at its own speed, and what is lost is replaced by the color of the water.
- **Light** is the same over a whole block, which is visible at night near glowing blocks. The top of fluids is a bit lower than the top of their voxel, and the mesher only makes light smooth on the sides of voxels.

It does not use the flow direction in `UV` (see [Fluids](blocky_terrain.md#fluids)), and has no special look when the camera is under water.


Effects of Godot
-----------------

These are settings of the `Environment` and of lights. Terrain changes while the game runs, which excludes effects that must be baked, such as `LightmapGI`. The following is about Godot 4.7 and 4.8. The demo was only run with 4.7: what this table says about 4.8 comes from the documentation and source code of Godot.

Effect                                       | Good for                                        | Limits with blocky terrain
---------------------------------------------|-------------------------------------------------|-----------------------------
Glow                                         | Halos around glowing blocks                     | Spreads over the screen, also over dark places next to a glowing block.
Volumetric fog                               | Sun rays, mist                                  | Forward+ only. It knows the sun and its shadows, so it follows changes of the terrain, but not the light of voxels: glowing blocks don't light it, unless you add an `OmniLight3D`. Its emission and `volumetric_fog_ambient_inject` also brighten caves.
Screen space reflections                     | Shiny blocks and floors                         | Forward+ only. Reflects only what is on the screen, on surfaces with a roughness below 0.7. Transparent surfaces such as the water above don't get any; they reflect the sky or a `ReflectionProbe`. Be careful with probes: inside its box, a probe replaces `RADIANCE`, and also `IRRADIANCE` unless its `ambient_mode` is `AMBIENT_DISABLED`, so the light of voxels is lost there. By default it is also not updated when the terrain changes.
Contact shadows                              | Small shadows where things touch                | Not available in Godot 4.7. Godot 4.8 has them in Forward+: turn on `rendering/lights_and_shadows/contact_shadow/enabled` in the project settings (off by default). They only work for a `DirectionalLight3D` with shadows, and `shadow_contact_shadows_allow` turns them off for one light. Only what is visible on the screen casts them. They remove sunlight, not the light of voxels. In both versions, ambient occlusion of the mesher does a part of this. `ssao_enabled` adds more, also around objects that are not voxels, and `ssao_light_affect` applies it to sunlight too. For plants, lower the shadow bias of the sun.
SDFGI                                        | Light bouncing between surfaces                 | Forward+ only. It replaces `IRRADIANCE` and `RADIANCE`, also on transparent surfaces and with any `gi_mode` of the terrain, so it can't be combined with the light of voxels as done here: choose one. It also does not notice changes of the terrain until the camera moves away and comes back, so edits leave wrong light behind.
