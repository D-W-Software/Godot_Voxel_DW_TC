# VoxelToolTerrain

Inherits: [VoxelTool](VoxelTool.md)

Implementation of [VoxelTool](VoxelTool.md) specialized for uses on [VoxelTerrain](VoxelTerrain.md).

## Description: 

Functions in this class are specific to [VoxelTerrain](VoxelTerrain.md). For generic functions, you may also check [VoxelTool](VoxelTool.md).

It's not a class to instantiate alone, you may get it from [VoxelTerrain](VoxelTerrain.md) using the `get_voxel_tool()` method.

## Methods: 


Return                                                                                          | Signature                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       
----------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                                       | [do_hemisphere](#i_do_hemisphere) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) center, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) radius, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) flat_direction, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) smoothness=0.0 )                                                                                                
[void](#)                                                                                       | [for_each_voxel_metadata_in_area](#i_for_each_voxel_metadata_in_area) ( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) voxel_area, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback )                                                                                                                                                                                                                                            
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)  | [get_top_voxels](#i_get_top_voxels) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) size, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) ids ) const                                                                                                                                                                  
[void](#)                                                                                       | [run_blocky_random_tick](#i_run_blocky_random_tick) ( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) area, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) voxel_count, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) batch_count=16, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) tags_mask=4294967295 )  
<p></p>

## Constants: 

- <span id="i_TOP_VOXEL_NOT_LOADED"></span>**TOP_VOXEL_NOT_LOADED** = **-2147483648** --- Height that [get_top_voxels](VoxelToolTerrain.md#i_get_top_voxels) gives for columns where a voxel that is not loaded was met before a match.
- <span id="i_TOP_VOXEL_NOT_FOUND"></span>**TOP_VOXEL_NOT_FOUND** = **-2147483647** --- Height that [get_top_voxels](VoxelToolTerrain.md#i_get_top_voxels) gives for columns without a match.

## Method Descriptions

### [void](#)<span id="i_do_hemisphere"></span> **do_hemisphere**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) center, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) radius, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) flat_direction, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) smoothness=0.0 ) 

Operates on a hemisphere, where `flat_direction` is pointing away from the flat surface (like a normal). `smoothness` determines how the flat part blends with the rounded part, with higher values producing softer more rounded edge.

### [void](#)<span id="i_for_each_voxel_metadata_in_area"></span> **for_each_voxel_metadata_in_area**( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) voxel_area, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback ) 

Executes a function for each voxel holding metadata in the given area.

The given callback takes two arguments: voxel position (Vector3i), voxel metadata (Variant).

IMPORTANT: inserting new or removing metadata from inside this function is not allowed.

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_top_voxels"></span> **get_top_voxels**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) size, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) ids ) 

Finds the highest voxel of each column of an area that has one of the values in `ids`, in the channel set with [VoxelTool.channel](VoxelTool.md#i_channel). This is useful for maps, weather and finding places on the ground. It is much faster than reading voxels one by one, or searching a copy of the area made with [VoxelTool.copy](VoxelTool.md#i_copy). It gains the least with more than 4 values that are in few columns or only deep in the ground.

`position` is the lowest corner of the area, in voxels of the terrain. Only voxels inside of the area count.

The result has two numbers for each column: the height (Y of the voxel) and its value. The column at `(position.x + dx, position.z + dz)` starts at index `2 * (dx + dz * size.x)`. If a column has no result, the value is `-1` and the height is one of these:

- [TOP_VOXEL_NOT_FOUND](VoxelToolTerrain.md#i_TOP_VOXEL_NOT_FOUND): no voxel of the column has one of the values.

- [TOP_VOXEL_NOT_LOADED](VoxelToolTerrain.md#i_TOP_VOXEL_NOT_LOADED): going down from the top of the area, a voxel that is not loaded was met before a match. A higher match could be there, so the rest of the column is not searched. What is not loaded below a match does not matter.

Example: a map of the ground around the origin, where values 1 to 3 are ground:

```
var vt: VoxelToolTerrain = terrain.get_voxel_tool()
vt.channel = VoxelBuffer.CHANNEL_TYPE
var origin := Vector3i(-32, -64, -32)
var size := Vector3i(64, 128, 64)
var tops := vt.get_top_voxels(origin, size, [1, 2, 3])
for dz in size.z:
    for dx in size.x:
        var i := 2 * (dx + dz * size.x)
        if tops[i + 1] == -1:
            # Nothing found, or not loaded. Could be tried again later.
            continue
        var ground_position := Vector3i(origin.x + dx, tops[i], origin.z + dz)
        var ground_id := tops[i + 1]
```
The generator is never called. Where the terrain has not loaded voxels yet, or only knows that they come from the generator, they are not loaded. Voxels outside of [VoxelTerrain.bounds](VoxelTerrain.md#i_bounds) count as loaded with value 0, as in [VoxelTool.get_voxel](VoxelTool.md#i_get_voxel). So if `ids` contains 0, it can be found above the bounds.

`ids` can have up to 65536 values from 0 to 65535, in any order. If it is empty, nothing is found.

Blocks of voxels are read one after the other, so if other threads change the terrain meanwhile, the result can contain changes in some blocks and not in others.

Prints an error and returns an empty array if a size is not positive, if the area has more than 1,048,576 columns or is outside of the range of 32-bit coordinates, if a value is out of range, or if the channel has more than 16 bits per voxel.

### [void](#)<span id="i_run_blocky_random_tick"></span> **run_blocky_random_tick**( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) area, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) voxel_count, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) batch_count=16, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) tags_mask=4294967295 ) 

Picks random voxels within the specified area. If voxel models have [VoxelBlockyModel.random_tickable](VoxelBlockyModel.md#i_random_tickable) set to `true` and [VoxelBlockyModel.tags_mask](VoxelBlockyModel.md#i_tags_mask) matches any bit in `tags_mask`, executes a function on them. This only works for terrains using [VoxelMesherBlocky](VoxelMesherBlocky.md).

The given callback takes two arguments: voxel position (Vector3i), voxel value (int).


The purpose of `batch_count` is to optimize the picking process through the internal data structure. The algorithm goes as follows: `voxel_count` is divided in batches of length `batch_count`. For each batch, a random block intersecting `area` is chosen, and `batch_count` voxels are picked at random inside of it. If `voxel_count` is not divisible by `batch_count`, an extra block will be picked to do the remainder.

`batch` can bias randomness by concentrating picks in specific blocks, but if this function is used every frame over time, that bias should average out. If you want no bias at all, set `batch_count` to 1.

_Generated on Jan 01, 2027_
