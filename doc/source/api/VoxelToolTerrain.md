# VoxelToolTerrain

Inherits: [VoxelTool](VoxelTool.md)

Implementation of [VoxelTool](VoxelTool.md) specialized for uses on [VoxelTerrain](VoxelTerrain.md).

## Description: 

Functions in this class are specific to [VoxelTerrain](VoxelTerrain.md). For generic functions, you may also check [VoxelTool](VoxelTool.md).

It's not a class to instantiate alone, you may get it from [VoxelTerrain](VoxelTerrain.md) using the `get_voxel_tool()` method.

## Methods: 


Return                                                                                          | Signature                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             
----------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[VoxelTransferResult](VoxelTransferResult.md)                                                   | [check_place_voxels](#i_check_place_voxels) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [VoxelBuffer](VoxelBuffer.md) buffer, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) replaceable_ids=PackedInt32Array() ) const                                                                                                                                                                                                                                                                                
[void](#)                                                                                       | [do_hemisphere](#i_do_hemisphere) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) center, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) radius, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) flat_direction, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) smoothness=0.0 )                                                                                                                                                                                                      
[VoxelConnectionResult](VoxelConnectionResult.md)                                               | [find_connected_voxels](#i_find_connected_voxels) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) start, [VoxelConnectionRules](VoxelConnectionRules.md) rules, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) max_voxel_count, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) max_size=Vector3i(-1, -1, -1), [int](https://docs.godotengine.org/en/stable/classes/class_int.html) max_distance=-1, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback=Callable() ) const 
[void](#)                                                                                       | [for_each_voxel_metadata_in_area](#i_for_each_voxel_metadata_in_area) ( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) voxel_area, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback )                                                                                                                                                                                                                                                                                                                                                  
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)  | [get_top_voxels](#i_get_top_voxels) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) size, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) ids ) const                                                                                                                                                                                                                                                                        
[VoxelTransferResult](VoxelTransferResult.md)                                                   | [lift_connected_voxels](#i_lift_connected_voxels) ( [VoxelConnectionResult](VoxelConnectionResult.md) found_voxels, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) replacement_value=0 )                                                                                                                                                                                                                                                                                                                                                                                        
[VoxelTransferResult](VoxelTransferResult.md)                                                   | [place_voxels](#i_place_voxels) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [VoxelBuffer](VoxelBuffer.md) buffer, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) replaceable_ids=PackedInt32Array() )                                                                                                                                                                                                                                                                                                  
[void](#)                                                                                       | [run_blocky_random_tick](#i_run_blocky_random_tick) ( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) area, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) voxel_count, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) batch_count=16, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) tags_mask=4294967295 )                                                                                                        
<p></p>

## Constants: 

- <span id="i_TOP_VOXEL_NOT_LOADED"></span>**TOP_VOXEL_NOT_LOADED** = **-2147483648** --- Height that [get_top_voxels](VoxelToolTerrain.md#i_get_top_voxels) gives for columns where a voxel that is not loaded was met before a match.
- <span id="i_TOP_VOXEL_NOT_FOUND"></span>**TOP_VOXEL_NOT_FOUND** = **-2147483647** --- Height that [get_top_voxels](VoxelToolTerrain.md#i_get_top_voxels) gives for columns without a match.

## Method Descriptions

### [VoxelTransferResult](VoxelTransferResult.md)<span id="i_check_place_voxels"></span> **check_place_voxels**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [VoxelBuffer](VoxelBuffer.md) buffer, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) replaceable_ids=PackedInt32Array() ) 

Tells if [place_voxels](VoxelToolTerrain.md#i_place_voxels) would work with the same arguments, and which voxels are in the way. It changes nothing. The answer is only sure until something else changes the terrain. There is no need to call this before [place_voxels](VoxelToolTerrain.md#i_place_voxels), which makes the same checks.

This is not for previews of large buffers in every frame: it takes a large part of the time of [place_voxels](VoxelToolTerrain.md#i_place_voxels), and other threads can't read or change the voxels of the area meanwhile.

### [void](#)<span id="i_do_hemisphere"></span> **do_hemisphere**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) center, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) radius, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) flat_direction, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) smoothness=0.0 ) 

Operates on a hemisphere, where `flat_direction` is pointing away from the flat surface (like a normal). `smoothness` determines how the flat part blends with the rounded part, with higher values producing softer more rounded edge.

### [VoxelConnectionResult](VoxelConnectionResult.md)<span id="i_find_connected_voxels"></span> **find_connected_voxels**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) start, [VoxelConnectionRules](VoxelConnectionRules.md) rules, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) max_voxel_count, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) max_size=Vector3i(-1, -1, -1), [int](https://docs.godotengine.org/en/stable/classes/class_int.html) max_distance=-1, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback=Callable() ) 

Finds all voxels that hang together with the one at `start`, such as a structure, a tree, or the leaves around a trunk. Voxels connect through their six sides, if `rules` allow it. It searches the channel set with [VoxelTool.channel](VoxelTool.md#i_channel), and changes nothing.

- `max_voxel_count`: the search stops when there are more voxels, from 1 to 16,777,216. The time and memory of a search grow with the number of voxels it finds.

- `max_size`: the search stops when the box around the voxels gets larger than this. A negative number on an axis means no limit.

- `max_distance`: voxels that are more steps away from the start are left out. This is not an error, and the search is still finished. A negative number means no limit.

Example:

```
# Gets the voxels of a tree, sorted by their distance from where it was cut. Gets nothing if the tree is too large or
# not completely loaded.
func find_tree(terrain: VoxelTerrain, trunk: Vector3i, rules: VoxelConnectionRules) -> Array[Vector3i]:
	var vt: VoxelToolTerrain = terrain.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	var result := vt.find_connected_voxels(trunk, rules, 2000, Vector3i(32, 48, 32))
	var tree: Array[Vector3i] = []
	if result.is_finished():
		for i in result.get_voxel_count():
			tree.append(result.get_position(i))
	return tree
```
The search stops with [VoxelConnectionResult.STATUS_NOT_LOADED](VoxelConnectionResult.md#i_STATUS_NOT_LOADED) if a found voxel connects towards a place that is not loaded. The generator is never called. Voxels outside of [VoxelTerrain.bounds](VoxelTerrain.md#i_bounds) never belong, even if `rules` contain 0. [get_top_voxels](VoxelToolTerrain.md#i_get_top_voxels) is different there: it counts them as loaded with value 0.

`callback` can refuse connections that the rules allow. It gets the position and ID of a voxel that was found, and of the one beside it: `func(from: Vector3i, from_id: int, to: Vector3i, to_id: int) -> bool`. Each pair of voxels comes up once at most. A script function is called for each of them, which takes far longer than the rest of the search: about 0.3 microseconds per call for the shortest functions in a release build. For 10,000 voxels that was 3 ms for a solid box and 13 ms for thin beams in other voxels that belong, instead of about 1 ms or less. So only use it for what the rules can't tell, such as metadata.

The callback can do anything, also edit or free the terrain, because the search works with copies of the blocks it has reached. But if it changes voxels, the result can have some of them as they were before, and others as they are after that. The same is true if other threads change the terrain meanwhile.

Prints an error and returns `null` if there are no rules, if `max_voxel_count` is out of range, if a size is 0, if the callback is not valid, or if the channel has more than 16 bits per voxel.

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

### [VoxelTransferResult](VoxelTransferResult.md)<span id="i_lift_connected_voxels"></span> **lift_connected_voxels**( [VoxelConnectionResult](VoxelConnectionResult.md) found_voxels, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) replacement_value=0 ) 

Takes voxels that were found with [find_connected_voxels](VoxelToolTerrain.md#i_find_connected_voxels) out of the terrain, and puts them into a new [VoxelBuffer](VoxelBuffer.md), which is in the result. Either all of them are lifted as one edit, or nothing changes and the result says why. So always look at [VoxelTransferResult.is_ok](VoxelTransferResult.md#i_is_ok). Light and meshes of the whole structure update once.

- The values of all channels and the metadata of the voxels are moved. Only light that the terrain computes is not, because it depends on the surroundings. In the terrain, `replacement_value` remains in the channel that was searched, and default values in the others.

- The buffer has the size of the box around the voxels and the channel depths of the terrain. Where no voxel was found, it has air and no metadata.

- Air is the value 0. If the search found air, because its rules contain 0, nothing is lifted: it could not be told from the empty space in the buffer.

- Each voxel must still have the ID that was found. Other channels and metadata may have changed since the search, and are lifted as they are now.

- The search must be finished. That is also the case if it left out voxels that are farther away than its `max_distance`. They stay in the terrain, so a structure that is larger than that is cut apart. If it should only be lifted as a whole, limit the search with `max_voxel_count` or `max_size` instead, which stop it.

- The box around the voxels can have 67,108,864 voxels at most, for example 1024 x 256 x 256, because the buffer has memory for all of them.

Only blocks from which voxels were lifted count as modified, and only the meshes that show these voxels or the ones right beside them update. Light updates in the whole box, and [VoxelTerrain._on_area_edited](VoxelTerrain.md#i__on_area_edited) and multiplayer synchronizers also get the whole box. So voxels that are far apart take longer than the same number close together.

Example:

```
# Moves a structure by some voxels. Puts it back if something is in the way there.
func move_structure(vt: VoxelToolTerrain, start: Vector3i, rules: VoxelConnectionRules, motion: Vector3i) -> bool:
	var found := vt.find_connected_voxels(start, rules, 10000)
	var lifted := vt.lift_connected_voxels(found)
	if not lifted.is_ok():
		return false
	var origin := lifted.get_box_position()
	if vt.place_voxels(origin + motion, lifted.get_buffer()).is_ok():
		return true
	vt.place_voxels(origin, lifted.get_buffer())
	return false
```
Prints an error and returns `null` if `found_voxels` is null, if the channel has more than 16 bits per voxel, or if it can't have `replacement_value`.

### [VoxelTransferResult](VoxelTransferResult.md)<span id="i_place_voxels"></span> **place_voxels**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [VoxelBuffer](VoxelBuffer.md) buffer, [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) replaceable_ids=PackedInt32Array() ) 

Puts all voxels of a buffer that are not air into the terrain, such as those of [lift_connected_voxels](VoxelToolTerrain.md#i_lift_connected_voxels). `position` is where the lowest corner of the buffer goes. Either all of them are placed as one edit, or nothing changes and the result says why. So always look at [VoxelTransferResult.is_ok](VoxelTransferResult.md#i_is_ok). Light and meshes of the whole structure update once.

- Air is the value 0 in the channel set with [VoxelTool.channel](VoxelTool.md#i_channel). Air in the buffer never replaces anything, also not in other channels. Metadata on air in the buffer is not placed.

- Voxels can only go where the terrain has air, or one of the values in `replaceable_ids`, such as water or grass. If others are in the way, the result is [VoxelTransferResult.STATUS_OVERLAP](VoxelTransferResult.md#i_STATUS_OVERLAP) and has their positions.

- All channels are written, except light that the terrain computes. Metadata is copied. The metadata of what is replaced is erased, also if it was on air.

- The buffer does not change, so it can be placed again. Another thread must not change it meanwhile.

- Each channel must have the same depth as in the terrain, unless the buffer only has default values there.

- The buffer can have 67,108,864 voxels at most.

Only blocks in which voxels were placed count as modified. What updates is the same as with [lift_connected_voxels](VoxelToolTerrain.md#i_lift_connected_voxels).

To turn a buffer before, use [VoxelBlockyTypeLibrary.rotate_buffer_90](VoxelBlockyTypeLibrary.md#i_rotate_buffer_90), or [VoxelBuffer.rotate_90](VoxelBuffer.md#i_rotate_90) if there are no types.

Use [VoxelTool.paste](VoxelTool.md#i_paste) or [VoxelTool.paste_masked](VoxelTool.md#i_paste_masked) to replace everything in an area, or to place what fits.

Prints an error and returns `null` if `buffer` is null, if the channel has more than 16 bits per voxel, or if `replaceable_ids` has more than 65,536 values or one that is not from 0 to 65,535.

### [void](#)<span id="i_run_blocky_random_tick"></span> **run_blocky_random_tick**( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) area, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) voxel_count, [Callable](https://docs.godotengine.org/en/stable/classes/class_callable.html) callback, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) batch_count=16, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) tags_mask=4294967295 ) 

Picks random voxels within the specified area. If voxel models have [VoxelBlockyModel.random_tickable](VoxelBlockyModel.md#i_random_tickable) set to `true` and [VoxelBlockyModel.tags_mask](VoxelBlockyModel.md#i_tags_mask) matches any bit in `tags_mask`, executes a function on them. This only works for terrains using [VoxelMesherBlocky](VoxelMesherBlocky.md).

The given callback takes two arguments: voxel position (Vector3i), voxel value (int).


The purpose of `batch_count` is to optimize the picking process through the internal data structure. The algorithm goes as follows: `voxel_count` is divided in batches of length `batch_count`. For each batch, a random block intersecting `area` is chosen, and `batch_count` voxels are picked at random inside of it. If `voxel_count` is not divisible by `batch_count`, an extra block will be picked to do the remainder.

`batch` can bias randomness by concentrating picks in specific blocks, but if this function is used every frame over time, that bias should average out. If you want no bias at all, set `batch_count` to 1.

_Generated on Jan 01, 2027_
