# VoxelConnectionResult

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Voxels found by [VoxelToolTerrain.find_connected_voxels](VoxelToolTerrain.md#i_find_connected_voxels).

## Description: 

Tells if everything that hangs together was found, and has the position, distance and ID of each voxel. It does not change if the terrain changes later, and does not remember which terrain was searched. So before changing the voxels of an older result, check that they still have their IDs. [VoxelToolTerrain.lift_connected_voxels](VoxelToolTerrain.md#i_lift_connected_voxels) does that.

Always look at [is_finished](VoxelConnectionResult.md#i_is_finished) or [get_status](VoxelConnectionResult.md#i_get_status) first. If the search was stopped, for example by a limit, the result only has the voxels that were found before, which are the nearest ones.

Voxels are sorted by distance. The first one is the start. Among voxels with the same distance, the order is always the same for the same voxels, but has no meaning.

## Methods: 


Return                                                                                              | Signature                                                                                                            
--------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                      | [get_box_position](#i_get_box_position) ( ) const                                                                    
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                      | [get_box_size](#i_get_box_size) ( ) const                                                                            
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [get_channel](#i_get_channel) ( ) const                                                                              
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [get_distance](#i_get_distance) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) const 
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)      | [get_distances](#i_get_distances) ( ) const                                                                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [get_id](#i_get_id) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) const             
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)      | [get_ids](#i_get_ids) ( ) const                                                                                      
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                      | [get_position](#i_get_position) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) const 
[PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)  | [get_positions](#i_get_positions) ( ) const                                                                          
[Status](VoxelConnectionResult.md#enumerations)                                                     | [get_status](#i_get_status) ( ) const                                                                                
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [get_voxel_count](#i_get_voxel_count) ( ) const                                                                      
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                              | [is_finished](#i_is_finished) ( ) const                                                                              
<p></p>

## Enumerations: 

enum **Status**: 

- <span id="i_STATUS_FINISHED"></span>**STATUS_FINISHED** = **0** --- Everything that hangs together with the start was found. If the search had a largest distance, voxels that are farther were left out.
- <span id="i_STATUS_LIMIT_VOXEL_COUNT"></span>**STATUS_LIMIT_VOXEL_COUNT** = **1** --- There are more voxels than allowed. The result has as many as allowed.
- <span id="i_STATUS_LIMIT_SIZE"></span>**STATUS_LIMIT_SIZE** = **2** --- The box around the voxels would be larger than allowed.
- <span id="i_STATUS_NOT_LOADED"></span>**STATUS_NOT_LOADED** = **3** --- A found voxel connects towards a place that is not loaded, or the start is not loaded. Nobody knows if there is more.
- <span id="i_STATUS_START_DOES_NOT_BELONG"></span>**STATUS_START_DOES_NOT_BELONG** = **4** --- The rules don't have the ID of the start, or the start is outside of the bounds of the terrain. There are no voxels.
- <span id="i_STATUS_CALLBACK_FAILED"></span>**STATUS_CALLBACK_FAILED** = **5** --- The callback did not return a `bool`, or its object was freed. If a function that is declared with `-> bool` has a script error or the wrong number of arguments, Godot returns `false` for it, which can't be told from a refused connection.


## Method Descriptions

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_box_position"></span> **get_box_position**( ) 

Gets the lowest corner of the smallest box around all found voxels.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_box_size"></span> **get_box_size**( ) 

Gets the size of the smallest box around all found voxels. It is 0 on each axis if there are none.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_channel"></span> **get_channel**( ) 

Gets the channel that was searched, which is one of [ChannelId](VoxelBuffer.md#enumerations).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_distance"></span> **get_distance**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) 

Gets the distance of one voxel. See [get_distances](VoxelConnectionResult.md#i_get_distances).

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_distances"></span> **get_distances**( ) 

Gets the distance of each voxel from the start: the smallest number of steps from voxel to voxel, going only through connected voxels. It is 0 for the start.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_id"></span> **get_id**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) 

Gets the ID of one voxel. See [get_ids](VoxelConnectionResult.md#i_get_ids).

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_ids"></span> **get_ids**( ) 

Gets the ID that each voxel had when it was found.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_position"></span> **get_position**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) 

Gets the position of one voxel. It is exact everywhere.

### [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)<span id="i_get_positions"></span> **get_positions**( ) 

Gets the position of each voxel, in voxels of the terrain. These are the lowest corners of the voxels, so they are whole numbers. This makes a new array at each call.

Coordinates above 16,777,216 are rounded, unless Godot was built with double precision. Use [get_position](VoxelConnectionResult.md#i_get_position) there.

### [Status](VoxelConnectionResult.md#enumerations)<span id="i_get_status"></span> **get_status**( ) 

Gets if the search was finished, and why not. If there is more than one reason, it is the one that was met first.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_voxel_count"></span> **get_voxel_count**( ) 

Gets how many voxels were found, including the start.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_finished"></span> **is_finished**( ) 

Tells if everything that hangs together was found. This is the same as comparing [get_status](VoxelConnectionResult.md#i_get_status) with [STATUS_FINISHED](VoxelConnectionResult.md#i_STATUS_FINISHED).

_Generated on Jan 01, 2027_
