# VoxelTransferResult

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Tells if voxels were lifted or placed, and why not.

## Description: 

Returned by [VoxelToolTerrain.lift_connected_voxels](VoxelToolTerrain.md#i_lift_connected_voxels), [VoxelToolTerrain.place_voxels](VoxelToolTerrain.md#i_place_voxels) and [VoxelToolTerrain.check_place_voxels](VoxelToolTerrain.md#i_check_place_voxels). If [is_ok](VoxelTransferResult.md#i_is_ok) returns `false`, nothing was changed.

## Methods: 


Return                                                                                              | Signature                                                                                                                              
--------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                      | [get_box_position](#i_get_box_position) ( ) const                                                                                      
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                      | [get_box_size](#i_get_box_size) ( ) const                                                                                              
[VoxelBuffer](VoxelBuffer.md)                                                                       | [get_buffer](#i_get_buffer) ( ) const                                                                                                  
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [get_conflict_count](#i_get_conflict_count) ( ) const                                                                                  
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                      | [get_conflict_position](#i_get_conflict_position) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) const 
[PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)  | [get_conflict_positions](#i_get_conflict_positions) ( ) const                                                                          
[Status](VoxelTransferResult.md#enumerations)                                                       | [get_status](#i_get_status) ( ) const                                                                                                  
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                              | [is_ok](#i_is_ok) ( ) const                                                                                                            
<p></p>

## Enumerations: 

enum **Status**: 

- <span id="i_STATUS_OK"></span>**STATUS_OK** = **0** --- Everything was done. With any other status, nothing was changed.
- <span id="i_STATUS_SEARCH_NOT_FINISHED"></span>**STATUS_SEARCH_NOT_FINISHED** = **1** --- The search was stopped, for example by a limit, so there may be more voxels that hang together. See [VoxelConnectionResult.is_finished](VoxelConnectionResult.md#i_is_finished). Voxels that were left out because of `max_distance` don't count: such a search is finished.
- <span id="i_STATUS_VOXELS_CHANGED"></span>**STATUS_VOXELS_CHANGED** = **2** --- Some voxels don't have the ID anymore that the search has found. Search again.
- <span id="i_STATUS_OVERLAP"></span>**STATUS_OVERLAP** = **3** --- Some voxels would replace others that are not air, and not in the list of IDs that may be replaced.
- <span id="i_STATUS_NOT_LOADED"></span>**STATUS_NOT_LOADED** = **4** --- Some voxels are in a place that is not loaded, or not anymore.
- <span id="i_STATUS_OUT_OF_BOUNDS"></span>**STATUS_OUT_OF_BOUNDS** = **5** --- Some voxels are outside of [VoxelTerrain.bounds](VoxelTerrain.md#i_bounds).
- <span id="i_STATUS_TOO_LARGE"></span>**STATUS_TOO_LARGE** = **6** --- The box around the voxels, or the buffer, has more than 67,108,864 voxels, or is too long on an axis for a [VoxelBuffer](VoxelBuffer.md).
- <span id="i_STATUS_EMPTY"></span>**STATUS_EMPTY** = **7** --- There are no voxels to lift, or the buffer only has air.
- <span id="i_STATUS_CONTAINS_AIR"></span>**STATUS_CONTAINS_AIR** = **8** --- The search has found air, because its rules contain 0. Air can't be lifted.
- <span id="i_STATUS_FORMAT_DIFFERS"></span>**STATUS_FORMAT_DIFFERS** = **9** --- A channel has another depth than in the terrain, so values could get lost. See [VoxelFormat](VoxelFormat.md).


## Method Descriptions

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_box_position"></span> **get_box_position**( ) 

Gets the lowest corner of the box around the voxels in the terrain. After lifting, this is where [get_buffer](VoxelTransferResult.md#i_get_buffer) has to be placed to get the same terrain again. After placing, it can be higher than the given position, because air at the sides of the buffer doesn't count.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_box_size"></span> **get_box_size**( ) 

Gets the size of the box around the voxels. It is 0 on each axis if that is not known, for example if there was nothing to place.

### [VoxelBuffer](VoxelBuffer.md)<span id="i_get_buffer"></span> **get_buffer**( ) 

Gets the voxels that were lifted. This is always the same object. It is `null` if nothing was lifted, and after placing.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_conflict_count"></span> **get_conflict_count**( ) 

Gets how many voxels have changed ([STATUS_VOXELS_CHANGED](VoxelTransferResult.md#i_STATUS_VOXELS_CHANGED)) or are in the way ([STATUS_OVERLAP](VoxelTransferResult.md#i_STATUS_OVERLAP)). It is 0 with any other status.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_conflict_position"></span> **get_conflict_position**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) index ) 

Gets the position of one of the voxels that have changed or are in the way, in voxels of the terrain. It is exact everywhere.

### [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)<span id="i_get_conflict_positions"></span> **get_conflict_positions**( ) 

Gets the positions of all voxels that have changed or are in the way, for example to highlight them. This makes a new array at each call.

Coordinates above 16,777,216 are rounded, unless Godot was built with double precision. Use [get_conflict_position](VoxelTransferResult.md#i_get_conflict_position) there.

### [Status](VoxelTransferResult.md#enumerations)<span id="i_get_status"></span> **get_status**( ) 

Gets if everything was done, and why not.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_ok"></span> **is_ok**( ) 

Tells if everything was done, or could be done in case of [VoxelToolTerrain.check_place_voxels](VoxelToolTerrain.md#i_check_place_voxels). This is the same as comparing [get_status](VoxelTransferResult.md#i_get_status) with [STATUS_OK](VoxelTransferResult.md#i_STATUS_OK).

_Generated on Jan 01, 2027_
