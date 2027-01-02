# VoxelMesherBlocky

Inherits: [VoxelMesher](VoxelMesher.md)

Produces a mesh by batching models corresponding to each voxel value, similar to games like Minecraft or StarMade.

## Description: 

Occluded faces are removed from the result, and some degree of ambient occlusion can be baked on the edges. Values are expected to be in the [VoxelBuffer.CHANNEL_TYPE](VoxelBuffer.md#i_CHANNEL_TYPE) channel. Models are defined with a [VoxelBlockyLibrary](VoxelBlockyLibrary.md), in which model indices correspond to the voxel values. Models don't have to be cubes.

## Properties: 


Type                                                                      | Name                                                         | Default       
------------------------------------------------------------------------- | ------------------------------------------------------------ | --------------
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [colored_light_enabled](#i_colored_light_enabled)            | false         
[VoxelBlockyLibraryBase](VoxelBlockyLibraryBase.md)                       | [library](#i_library)                                        |               
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [light_enabled](#i_light_enabled)                            | false         
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [occlusion_darkness](#i_occlusion_darkness)                  | 0.8           
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [occlusion_enabled](#i_occlusion_enabled)                    | true          
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [occlusion_in_color](#i_occlusion_in_color)                  | true          
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shader_data_enabled](#i_shader_data_enabled)                | false         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shadow_occluder_negative_x](#i_shadow_occluder_negative_x)  | false         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shadow_occluder_negative_y](#i_shadow_occluder_negative_y)  | false         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shadow_occluder_negative_z](#i_shadow_occluder_negative_z)  | false         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shadow_occluder_positive_x](#i_shadow_occluder_positive_x)  | false         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shadow_occluder_positive_y](#i_shadow_occluder_positive_y)  | false         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [shadow_occluder_positive_z](#i_shadow_occluder_positive_z)  | false         
[TintMode](VoxelMesherBlocky.md#enumerations)                             | [tint_mode](#i_tint_mode)                                    | TINT_NONE (0) 
<p></p>

## Methods: 


Return                                                                  | Signature                                                                                                                                                                                   
----------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [get_shadow_occluder_side](#i_get_shadow_occluder_side) ( [Side](VoxelMesherBlocky.md#enumerations) side ) const                                                                            
[void](#)                                                               | [set_shadow_occluder_side](#i_set_shadow_occluder_side) ( [Side](VoxelMesherBlocky.md#enumerations) side, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled )  
<p></p>

## Enumerations: 

enum **Side**: 

- <span id="i_SIDE_NEGATIVE_X"></span>**SIDE_NEGATIVE_X** = **0**
- <span id="i_SIDE_POSITIVE_X"></span>**SIDE_POSITIVE_X** = **1**
- <span id="i_SIDE_NEGATIVE_Y"></span>**SIDE_NEGATIVE_Y** = **2**
- <span id="i_SIDE_POSITIVE_Y"></span>**SIDE_POSITIVE_Y** = **3**
- <span id="i_SIDE_NEGATIVE_Z"></span>**SIDE_NEGATIVE_Z** = **4**
- <span id="i_SIDE_POSITIVE_Z"></span>**SIDE_POSITIVE_Z** = **5**

enum **TintMode**: 

- <span id="i_TINT_NONE"></span>**TINT_NONE** = **0** --- Only use colors from library models.
- <span id="i_TINT_RAW_COLOR"></span>**TINT_RAW_COLOR** = **1** --- Modulate voxel colors based on the [VoxelBuffer.CHANNEL_COLOR](VoxelBuffer.md#i_CHANNEL_COLOR) channel. Values are interpreted as being raw RGBA color. If the channel is 16-bit, colors are packed with 4 bits per component. If 32-bits, colors are packed with 8 bits per component. Other depths are not supported. See [VoxelTool.color_to_u32](VoxelTool.md#i_color_to_u32) for encoding. You may also change the format of the color channel to use this, see [VoxelNode.format](VoxelNode.md#i_format). Alpha will only have an effect if the material supports transparency, but will not affect how faces are culled by the mesher.


## Property Descriptions

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_colored_light_enabled"></span> **colored_light_enabled** = false

If enabled together with [light_enabled](VoxelMesherBlocky.md#i_light_enabled), the mesher writes the color of block light. `CUSTOM0` then has 4 bytes per vertex ([Mesh.ARRAY_CUSTOM_RGBA8_UNORM](https://docs.godotengine.org/en/stable/classes/class_mesh.html#class-mesh-constant-ARRAY-CUSTOM-RGBA8-UNORM)) instead of 2 floats: `CUSTOM0.r` is sky light, and `CUSTOM0.g`, `CUSTOM0.b` and `CUSTOM0.a` are red, green and blue block light, all from 0 (dark) to 1 (level 15). Each is smoothed separately, as described in [light_enabled](VoxelMesherBlocky.md#i_light_enabled). In a shader: `varying vec4 light; void vertex() { light = CUSTOM0; }`, then `light.r` is sky light and `light.gba` the color of block light.

Turn on [VoxelTerrain.colored_light_enabled](VoxelTerrain.md#i_colored_light_enabled) too. The layout only depends on this option, so a shader must be written for it: if the light channel has no color, block light is white. A terrain prints a warning once if only one of the two options is on.

Changing this does not update existing meshes: set it before giving the mesher to a terrain, or assign another mesher.

[b]Note:[/b] Before Godot 4.8, the Compatibility renderer only passes the first component of 8-bit custom attributes to shaders, so only sky light arrives there. Use light without color with that renderer.

### [VoxelBlockyLibraryBase](VoxelBlockyLibraryBase.md)<span id="i_library"></span> **library**

Library of models that will be used by this mesher. If you are using a mesher without a terrain, make sure you call [VoxelBlockyLibraryBase.bake](VoxelBlockyLibraryBase.md#i_bake) before building meshes, otherwise results will be empty or out-of-date.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_light_enabled"></span> **light_enabled** = false

If enabled, the mesher reads block light and sky light from [VoxelBuffer.CHANNEL_DATA5](VoxelBuffer.md#i_CHANNEL_DATA5) (see [VoxelTerrain.light_enabled](VoxelTerrain.md#i_light_enabled), which computes it) and writes them to the `CUSTOM0` vertex attribute, as 2 floats per vertex ([Mesh.ARRAY_CUSTOM_RG_FLOAT](https://docs.godotengine.org/en/stable/classes/class_mesh.html#class-mesh-constant-ARRAY-CUSTOM-RG-FLOAT)): `CUSTOM0.r` is sky light and `CUSTOM0.g` is block light, both from 0 (dark) to 1 (level 15). If the light has a color (see [VoxelTerrain.colored_light_enabled](VoxelTerrain.md#i_colored_light_enabled)), block light is the level of its strongest color channel, unless [colored_light_enabled](VoxelMesherBlocky.md#i_colored_light_enabled) is on. `COLOR` is unchanged (model color times ambient occlusion), so materials that ignore light keep working.

Light is smoothed like ambient occlusion: each corner of a face averages the light of the 4 voxels touching it in front of the face, skipping voxels whose [VoxelBlockyModel.light_opacity](VoxelBlockyModel.md#i_light_opacity) is 15 (they always hold 0) and the diagonal voxel when both voxels beside it are such; vertices inside a face blend its corners bilinearly. Geometry inside a voxel (not on its sides) takes the light of its voxel, or the brightest of its 6 neighbors if the voxel blocks all light. LOD skirts get full sky light and no block light.

Turn on [VoxelTerrain.light_enabled](VoxelTerrain.md#i_light_enabled) too, otherwise the light channel stays 0 and everything is dark. In a shader: `varying vec2 light; void vertex() { light = CUSTOM0.rg; }`.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_occlusion_darkness"></span> **occlusion_darkness** = 0.8

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_occlusion_enabled"></span> **occlusion_enabled** = true

Enables baked ambient occlusion. To render it, you need a material that applies vertex colors.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_occlusion_in_color"></span> **occlusion_in_color** = true

If enabled, vertex colors are darkened by ambient occlusion. If disabled, they only have the color of the model and the tint (see [tint_mode](VoxelMesherBlocky.md#i_tint_mode)), so a shader can apply ambient occlusion itself. It then needs [shader_data_enabled](VoxelMesherBlocky.md#i_shader_data_enabled) to get it.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shader_data_enabled"></span> **shader_data_enabled** = false

If enabled, the mesher writes data about the voxel of each vertex to the `CUSTOM1` and `CUSTOM2` vertex attributes, for shaders. This adds 8 bytes per vertex. `CUSTOM0` is only used by [light_enabled](VoxelMesherBlocky.md#i_light_enabled).

`CUSTOM1` has the format [Mesh.ARRAY_CUSTOM_RGBA8_UNORM](https://docs.godotengine.org/en/stable/classes/class_mesh.html#class-mesh-constant-ARRAY-CUSTOM-RGBA8-UNORM):

- R: low byte of [VoxelBlockyModel.shader_data](VoxelBlockyModel.md#i_shader_data), divided by 255

- G: high byte of [VoxelBlockyModel.shader_data](VoxelBlockyModel.md#i_shader_data), divided by 255

- B: ambient occlusion, from 0 (black) to 1 (not darkened). This is what vertex colors are multiplied by if [occlusion_in_color](VoxelMesherBlocky.md#i_occlusion_in_color) is on. It is always 1 if [occlusion_enabled](VoxelMesherBlocky.md#i_occlusion_enabled) is off, on geometry inside a voxel (not on its sides), and on LOD skirts.

- A: [VoxelBlockyModel.light_emission](VoxelBlockyModel.md#i_light_emission), divided by 15. It does not depend on [VoxelBlockyModel.light_color](VoxelBlockyModel.md#i_light_color).

`CUSTOM2` has the format [Mesh.ARRAY_CUSTOM_RGBA8_SNORM](https://docs.godotengine.org/en/stable/classes/class_mesh.html#class-mesh-constant-ARRAY-CUSTOM-RGBA8-SNORM):

- XYZ: offset from the vertex to the center of its voxel. It is stored in steps of 1/64 voxel, and becomes an offset in voxels when multiplied by `127.0 / 64.0`. Offsets are rounded to the nearest step, so they are exact for corners of cubes. They are clamped to 127 steps (almost 2 voxels) on each axis.

- W: reserved, always 0

To unpack them in a shader:

```
varying flat int shader_data;
varying float occlusion;
varying flat float emission;

void vertex() {
	shader_data = int(round(CUSTOM1.r * 255.0) + round(CUSTOM1.g * 255.0) * 256.0);
	occlusion = CUSTOM1.b;
	emission = CUSTOM1.a;
	vec3 voxel_center = VERTEX + CUSTOM2.xyz * 127.0 / 64.0;
}
```
With LODs, the offset is in voxels of the LOD of the mesh, which are `pow(2.0, lod_index)` units large: multiply the offset by that size before adding it to `VERTEX`.

The Compatibility renderer of Godot 4.7 and older only gives shaders the R component of these formats (G and B are 0, A is 1), so this data needs the Forward+ or Mobile renderer there. This is fixed in Godot 4.8.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shadow_occluder_negative_x"></span> **shadow_occluder_negative_x** = false

When enabled, generates a quad covering the negative X side of the chunk if it is fully covered by opaque voxels, in order to force directional lights to project a shadow.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shadow_occluder_negative_y"></span> **shadow_occluder_negative_y** = false

When enabled, generates a quad covering the negative Y side of the chunk if it is fully covered by opaque voxels, in order to force directional lights to project a shadow.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shadow_occluder_negative_z"></span> **shadow_occluder_negative_z** = false

When enabled, generates a quad covering the negative Z side of the chunk if it is fully covered by opaque voxels, in order to force directional lights to project a shadow.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shadow_occluder_positive_x"></span> **shadow_occluder_positive_x** = false

When enabled, generates a quad covering the positive X side of the chunk if it is fully covered by opaque voxels, in order to force directional lights to project a shadow.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shadow_occluder_positive_y"></span> **shadow_occluder_positive_y** = false

When enabled, generates a quad covering the positive Y side of the chunk if it is fully covered by opaque voxels, in order to force directional lights to project a shadow.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_shadow_occluder_positive_z"></span> **shadow_occluder_positive_z** = false

When enabled, generates a quad covering the positive Z side of the chunk if it is fully covered by opaque voxels, in order to force directional lights to project a shadow.

### [TintMode](VoxelMesherBlocky.md#enumerations)<span id="i_tint_mode"></span> **tint_mode** = TINT_NONE (0)

Configures a way to apply color from voxel data.

## Method Descriptions

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_get_shadow_occluder_side"></span> **get_shadow_occluder_side**( [Side](VoxelMesherBlocky.md#enumerations) side ) 

*(This method has no documentation)*

### [void](#)<span id="i_set_shadow_occluder_side"></span> **set_shadow_occluder_side**( [Side](VoxelMesherBlocky.md#enumerations) side, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled ) 

*(This method has no documentation)*

_Generated on Jan 02, 2027_
