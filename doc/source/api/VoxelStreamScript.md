# VoxelStreamScript

Inherits: [VoxelStream](VoxelStream.md)

Base class for custom streams defined with a script.

## Methods: 


Return                                                                | Signature                                                                                                                                                                                                                                                                   
--------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [_get_used_channels_mask](#i__get_used_channels_mask) ( ) virtual const                                                                                                                                                                                                     
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [_load_voxel_block](#i__load_voxel_block) ( [VoxelBuffer](VoxelBuffer.md) out_buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position_in_blocks, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod ) virtual 
[void](#)                                                             | [_save_voxel_block](#i__save_voxel_block) ( [VoxelBuffer](VoxelBuffer.md) buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position_in_blocks, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod ) virtual     
<p></p>

## Method Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i__get_used_channels_mask"></span> **_get_used_channels_mask**( ) 

Tells which channels in [VoxelBuffer](VoxelBuffer.md) are supported to save voxel data, in case the stream only saves specific ones.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i__load_voxel_block"></span> **_load_voxel_block**( [VoxelBuffer](VoxelBuffer.md) out_buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position_in_blocks, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod ) 

Called when a block of voxels needs to be loaded. Assumes `out_buffer` always has the same size. Returns [ResultCode](VoxelStream.md#enumerations):

- [VoxelStream.RESULT_BLOCK_FOUND](VoxelStream.md#i_RESULT_BLOCK_FOUND) if `out_buffer` contains the saved block.

- [VoxelStream.RESULT_BLOCK_NOT_FOUND](VoxelStream.md#i_RESULT_BLOCK_NOT_FOUND) if the block was never saved. Terrains then use their generator.

- [VoxelStream.RESULT_ERROR](VoxelStream.md#i_RESULT_ERROR) if the block could not be read. Terrains keep it unloaded, and call this function again after a while (0.5 to 5 seconds).

Any other result, and a script error in this function, count as [VoxelStream.RESULT_ERROR](VoxelStream.md#i_RESULT_ERROR). If the script does not have this function, no block is ever found.

### [void](#)<span id="i__save_voxel_block"></span> **_save_voxel_block**( [VoxelBuffer](VoxelBuffer.md) buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position_in_blocks, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod ) 

Called when a block of voxels needs to be saved. Assumes `out_buffer` always has the same size.

_Generated on Dec 31, 2026_
