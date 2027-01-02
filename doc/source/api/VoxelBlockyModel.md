# VoxelBlockyModel

Inherits: [Resource](https://docs.godotengine.org/en/stable/classes/class_resource.html)

Inherited by: [VoxelBlockyModelCube](VoxelBlockyModelCube.md), [VoxelBlockyModelEmpty](VoxelBlockyModelEmpty.md), [VoxelBlockyModelFluid](VoxelBlockyModelFluid.md), [VoxelBlockyModelMesh](VoxelBlockyModelMesh.md)

Model stored in [VoxelBlockyLibrary](VoxelBlockyLibrary.md) and used by [VoxelMesherBlocky](VoxelMesherBlocky.md).

## Description: 

Represents a model to be used for voxels of a specific TYPE value. Such models must be contained within a [VoxelBlockyLibrary](VoxelBlockyLibrary.md) to be used with [VoxelTerrain](VoxelTerrain.md) or directly with a [VoxelMesherBlocky](VoxelMesherBlocky.md).

A model can be setup in various ways, see child classes.

## Properties: 


Type                                                                                                | Name                                         | Default                                    
--------------------------------------------------------------------------------------------------- | -------------------------------------------- | -------------------------------------------
[AABB[]](https://docs.godotengine.org/en/stable/classes/class_aabb[].html)                          | [collision_aabbs](#i_collision_aabbs)        | []                                         
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [collision_mask](#i_collision_mask)          | 1                                          
[Color](https://docs.godotengine.org/en/stable/classes/class_color.html)                            | [color](#i_color)                            | Color(1, 1, 1, 1)                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [connect_group](#i_connect_group)            | 0                                          
[PackedVector2Array](https://docs.godotengine.org/en/stable/classes/class_packedvector2array.html)  | [connect_uv_offsets](#i_connect_uv_offsets)  | PackedVector2Array(0, 0, 0, 0, 0, 0, 0, 0) 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                              | [culls_neighbors](#i_culls_neighbors)        | true                                       
[Color](https://docs.godotengine.org/en/stable/classes/class_color.html)                            | [light_color](#i_light_color)                | Color(1, 1, 1, 1)                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [light_emission](#i_light_emission)          | 0                                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [light_opacity](#i_light_opacity)            | 15                                         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                              | [lod_skirts_enabled](#i_lod_skirts_enabled)  | true                                       
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                              | [random_tickable](#i_random_tickable)        | false                                      
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [shader_data](#i_shader_data)                | 0                                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [tags_mask](#i_tags_mask)                    | 1                                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [transparency_index](#i_transparency_index)  | 0                                          
<p></p>

## Methods: 


Return                                                                          | Signature                                                                                                                                                                                                                           
------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[Material](https://docs.godotengine.org/en/stable/classes/class_material.html)  | [get_material_override](#i_get_material_override) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) const                                                                                              
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [get_mesh_ortho_rotation_index](#i_get_mesh_ortho_rotation_index) ( ) const                                                                                                                                                         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [is_mesh_collision_enabled](#i_is_mesh_collision_enabled) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) surface_index ) const                                                                              
[void](#)                                                                       | [rotate_90](#i_rotate_90) ( [Axis](https://docs.godotengine.org/en/stable/classes/class_vector3i.html#enum-vector3i-axis) axis, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) clockwise )                  
[void](#)                                                                       | [set_material_override](#i_set_material_override) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index, [Material](https://docs.godotengine.org/en/stable/classes/class_material.html) material )           
[void](#)                                                                       | [set_mesh_collision_enabled](#i_set_mesh_collision_enabled) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) surface_index, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled )  
[void](#)                                                                       | [set_mesh_ortho_rotation_index](#i_set_mesh_ortho_rotation_index) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) i )                                                                                        
<p></p>

## Enumerations: 

enum **Side**: 

- <span id="i_SIDE_NEGATIVE_X"></span>**SIDE_NEGATIVE_X** = **1**
- <span id="i_SIDE_POSITIVE_X"></span>**SIDE_POSITIVE_X** = **0**
- <span id="i_SIDE_NEGATIVE_Y"></span>**SIDE_NEGATIVE_Y** = **2**
- <span id="i_SIDE_POSITIVE_Y"></span>**SIDE_POSITIVE_Y** = **3**
- <span id="i_SIDE_NEGATIVE_Z"></span>**SIDE_NEGATIVE_Z** = **4**
- <span id="i_SIDE_POSITIVE_Z"></span>**SIDE_POSITIVE_Z** = **5**
- <span id="i_SIDE_COUNT"></span>**SIDE_COUNT** = **6**


## Property Descriptions

### [AABB[]](https://docs.godotengine.org/en/stable/classes/class_aabb[].html)<span id="i_collision_aabbs"></span> **collision_aabbs** = []

List of bounding boxes relative to the model. They are used for box-based collision, using [VoxelBoxMover](VoxelBoxMover.md), and for the body of a [VoxelVolume](VoxelVolume.md). They are not used with mesh-based collision.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_mask"></span> **collision_mask** = 1

Collision mask used for box-based collision [VoxelBoxMover](VoxelBoxMover.md) and voxel raycasts ([VoxelToolTerrain](VoxelToolTerrain.md)), and to choose which voxels are solid in the body of a [VoxelVolume](VoxelVolume.md) (see [VoxelVolume.collision_voxel_mask](VoxelVolume.md#i_collision_voxel_mask)). It is not used for mesh-based collisions.

### [Color](https://docs.godotengine.org/en/stable/classes/class_color.html)<span id="i_color"></span> **color** = Color(1, 1, 1, 1)

Color of the model. It will be used to modulate its color when built into a voxel mesh.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_connect_group"></span> **connect_group** = 0

Group used to connect textures between neighbor voxels: voxels whose models have the same group count as joined. 0 means the model has no group and never connects. Negative values are replaced by 0.

Only sides made of a single quad covering the whole face of the voxel, with UVs aligned to the axes of the face, can connect. If several surfaces of the mesh have geometry on the same side, such as a base and an overlay, each of them must be such a quad, and their textures must have the same right and up directions. Otherwise the whole side keeps its regular tiles. For example, the top and lateral sides of a [VoxelBlockyModelCube](VoxelBlockyModelCube.md) lower than one voxel cannot. Fluid models never connect.

[VoxelMesherBlocky](VoxelMesherBlocky.md) draws each quarter of such a side with the tile matching the neighbors around it (see [connect_uv_offsets](VoxelBlockyModel.md#i_connect_uv_offsets)). Shading and collision do not change. Sides cut by a neighbor (see [VoxelBlockyModelMesh.side_cutout_enabled](VoxelBlockyModelMesh.md#i_side_cutout_enabled)) and LOD skirts keep the regular tile.

### [PackedVector2Array](https://docs.godotengine.org/en/stable/classes/class_packedvector2array.html)<span id="i_connect_uv_offsets"></span> **connect_uv_offsets** = PackedVector2Array(0, 0, 0, 0, 0, 0, 0, 0)

Offsets to add to the UVs of a side to get its joined tiles, instead of its regular tile. Offsets are in the same units as the UVs of the mesh (0 to 1 over the whole texture), not in atlas tiles. For example, with an atlas of 4x4 tiles, the next tile to the right is at `Vector2(0.25, 0)`.

There are always 4 offsets. Setting a different number of them prints an error and changes nothing. In order:

- 0: joined left-right

- 1: joined up-down

- 2: joined on both sides, with an open inner corner

- 3: joined all round

Left, right, up and down are relative to the texture: right is where U increases, up is where V decreases. Offsets have no effect if [connect_group](VoxelBlockyModel.md#i_connect_group) is 0.

All surfaces of a side get the same offsets, each added to its own UVs. So if a model has several surfaces, such as a base and an overlay, their tiles must be laid out the same way in the texture of each surface.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_culls_neighbors"></span> **culls_neighbors** = true

If enabled, this voxel culls the faces of its neighbors. Disabling can be useful for denser transparent voxels, such as foliage.

### [Color](https://docs.godotengine.org/en/stable/classes/class_color.html)<span id="i_light_color"></span> **light_color** = Color(1, 1, 1, 1)

Color of the light emitted by voxels of this model, used when [VoxelTerrain.colored_light_enabled](VoxelTerrain.md#i_colored_light_enabled) is on. The level of each color channel is [light_emission](VoxelBlockyModel.md#i_light_emission) times that channel, rounded, from 0 to 15. If the light has a color other than black, its strongest channel keeps at least level 1. Alpha is ignored.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_light_emission"></span> **light_emission** = 0

Light emitted by voxels of this model, from 0 (none) to 15 (brightest). Used when [VoxelTerrain.light_enabled](VoxelTerrain.md#i_light_enabled) is on: the light spreads through neighbor voxels, losing at least 1 level per voxel, and is stored as block light in the light channel (see [VoxelTerrain.light_enabled](VoxelTerrain.md#i_light_enabled)).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_light_opacity"></span> **light_opacity** = 15

How many light levels are lost when light enters a voxel of this model, from 0 (transparent, such as air or glass) to 15 (blocks all light, such as full solid blocks). Light always loses at least 1 level per voxel, except sky light at full strength going straight down through voxels of opacity 0. [VoxelBlockyModelEmpty](VoxelBlockyModelEmpty.md) defaults to 0. Used when [VoxelTerrain.light_enabled](VoxelTerrain.md#i_light_enabled) is on.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_lod_skirts_enabled"></span> **lod_skirts_enabled** = true

If enabled and the terrain has LODs, this model will produce skirts when located at the edge of a chunk. This is intented to hide "cracks" between chunks of different LOD.

You may turn this off if the model is transparent, as the skirt would become visible from behind other surfaces.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_random_tickable"></span> **random_tickable** = false

If enabled, voxels having this ID in the TYPE channel will be used by [VoxelToolTerrain.run_blocky_random_tick](VoxelToolTerrain.md#i_run_blocky_random_tick).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_shader_data"></span> **shader_data** = 0

Number from 0 to 65535 that shaders can read, when [VoxelMesherBlocky.shader_data_enabled](VoxelMesherBlocky.md#i_shader_data_enabled) is on. Its meaning is up to the project, for example a kind of effect. Values out of range are clamped. The library must be baked again after changing it.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_tags_mask"></span> **tags_mask** = 1

Bitmask used to filter this model in some operations. For example, see [VoxelToolTerrain.run_blocky_random_tick](VoxelToolTerrain.md#i_run_blocky_random_tick).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_transparency_index"></span> **transparency_index** = 0

Determines how transparency is handled when the sides of the model are culled by neighbor voxels.

If the neighbor voxel at a given side has a transparency index lower or equal to the current voxel, the side will be culled.

## Method Descriptions

### [Material](https://docs.godotengine.org/en/stable/classes/class_material.html)<span id="i_get_material_override"></span> **get_material_override**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) 

Gets the material override for a specific surface of the model.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_mesh_ortho_rotation_index"></span> **get_mesh_ortho_rotation_index**( ) 

Gets the 90-degree rotation ID that will be applied to the model when the library is baked.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_mesh_collision_enabled"></span> **is_mesh_collision_enabled**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) surface_index ) 

Tells if a specific surface produces mesh-based collisions.

### [void](#)<span id="i_rotate_90"></span> **rotate_90**( [Axis](https://docs.godotengine.org/en/stable/classes/class_vector3i.html#enum-vector3i-axis) axis, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) clockwise ) 

*(This method has no documentation)*

### [void](#)<span id="i_set_material_override"></span> **set_material_override**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index, [Material](https://docs.godotengine.org/en/stable/classes/class_material.html) material ) 

Sets a material override for a specific surface of the model. It allows to use the same mesh on multiple models, but using different materials on each.

### [void](#)<span id="i_set_mesh_collision_enabled"></span> **set_mesh_collision_enabled**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) surface_index, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled ) 

Enables or disables mesh-based collision on a specific surface. It allows a model to have solid parts and others where players can pass through.

### [void](#)<span id="i_set_mesh_ortho_rotation_index"></span> **set_mesh_ortho_rotation_index**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) i ) 

Gets the 90-degree rotation ID that will be applied to the model when the library is baked. This is a number representing one of 24 possible 90-degree rotations. You can also use [rotate_90](VoxelBlockyModel.md#i_rotate_90).

_Generated on Jan 02, 2027_
