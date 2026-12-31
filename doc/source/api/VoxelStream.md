# VoxelStream

Inherits: [Resource](https://docs.godotengine.org/en/stable/classes/class_resource.html)

Inherited by: [VoxelStreamMemory](VoxelStreamMemory.md), [VoxelStreamRegionFiles](VoxelStreamRegionFiles.md), [VoxelStreamSQLite](VoxelStreamSQLite.md), [VoxelStreamScript](VoxelStreamScript.md)

Implements loading and saving voxel blocks, mainly using files.

## Properties: 


Type                                                                    | Name                                               | Default             
----------------------------------------------------------------------- | -------------------------------------------------- | --------------------
[Compression](VoxelBlockSerializer.md#enumerations)                     | [compression_mode](#i_compression_mode)            | COMPRESSION_LZ4 (1) 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [save_generator_output](#i_save_generator_output)  | false               
<p></p>

## Methods: 


Return                                                                        | Signature                                                                                                                                                                                                                                                            
----------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                     | [flush](#i_flush) ( )                                                                                                                                                                                                                                                
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)  | [get_block_size](#i_get_block_size) ( ) const                                                                                                                                                                                                                        
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)          | [get_used_channels_mask](#i_get_used_channels_mask) ( ) const                                                                                                                                                                                                        
[ResultCode](VoxelStream.md#enumerations)                                     | [load_voxel_block](#i_load_voxel_block) ( [VoxelBuffer](VoxelBuffer.md) out_buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_position, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod_index )  
[void](#)                                                                     | [save_voxel_block](#i_save_voxel_block) ( [VoxelBuffer](VoxelBuffer.md) buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_position, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod_index )      
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)        | [try_flush](#i_try_flush) ( )                                                                                                                                                                                                                                        
<p></p>

## Enumerations: 

enum **ResultCode**: 

- <span id="i_RESULT_ERROR"></span>**RESULT_ERROR** = **0** --- An error occurred when loading the block, so it is not known what the stream has. Terrains keep the block unloaded, so it can't be edited and saved over the one of the stream, and read it again after a while. See [VoxelTerrain.get_statistics](VoxelTerrain.md#i_get_statistics) and [VoxelLodTerrain.get_statistics](VoxelLodTerrain.md#i_get_statistics).
- <span id="i_RESULT_BLOCK_FOUND"></span>**RESULT_BLOCK_FOUND** = **2** --- The block was found.
- <span id="i_RESULT_BLOCK_NOT_FOUND"></span>**RESULT_BLOCK_NOT_FOUND** = **1** --- The block was never saved. The requester may fallback on using the generator, if any. It must not be used for errors: the generated block can be edited, and then replaces the one of the stream.


## Property Descriptions

### [Compression](VoxelBlockSerializer.md#enumerations)<span id="i_compression_mode"></span> **compression_mode** = COMPRESSION_LZ4 (1)

Specifies which compression algorithm is used when saving blocks. This can reduce the size of save files at the cost of save/load performance.

Existing blocks that formerly used a different compression mode can still be loaded, and will use the new mode if saved again.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_save_generator_output"></span> **save_generator_output** = false

When this is enabled, if a block cannot be found in the stream and it gets generated, then the generated block will immediately be saved into the stream. This can be used if the generator is too expensive to run on the fly (like Minecraft does), but it will require more disk usage (amount of I/Os and space) and increase network traffic. If this setting is off, only modified blocks will be saved.

Generated blocks never replace blocks that are already in the stream. To be sure of it, the stream is asked to load the block once more before saving it.

## Method Descriptions

### [void](#)<span id="i_flush"></span> **flush**( ) 

Forces cached data to be saved to the filesystem. Some streams might use a cache to improve performance of frequent I/Os.

Terrains do this after saving when [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) is called, so there is usually no need to call it. The tracker it returns tells when it is done and if it worked.

This should not be called frequently if performance is a concern. May be used if you require all data to be written now. Note that implementations should already do this automatically when the resource is destroyed or their configuration changes. Some implementations may do nothing if they have no cache.

Note that terrains save asynchronously, so flushing might not always fulfill your goal if saving tasks are still queued and haven't called into [VoxelStream](VoxelStream.md) yet. See [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks).

What is flushed is safe if the process gets killed. [VoxelStreamSQLite](VoxelStreamSQLite.md) commits it as a transaction and waits until the operating system tells that it is on the disk. [VoxelStreamRegionFiles](VoxelStreamRegionFiles.md) only hands it to the operating system, so it can still be lost if the computer crashes or loses power.

Use [try_flush](VoxelStream.md#i_try_flush) to know if it worked.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_get_block_size"></span> **get_block_size**( ) 

*(This method has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_used_channels_mask"></span> **get_used_channels_mask**( ) 

*(This method has no documentation)*

### [ResultCode](VoxelStream.md#enumerations)<span id="i_load_voxel_block"></span> **load_voxel_block**( [VoxelBuffer](VoxelBuffer.md) out_buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_position, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod_index ) 

`out_buffer`: Block of voxels to load. Must be a pre-created instance (not null).

`block_position`: Position of the block in block coordinates within the specified LOD.

Check the result before using `out_buffer`: only with [RESULT_BLOCK_FOUND](VoxelStream.md#i_RESULT_BLOCK_FOUND) it contains the block.

### [void](#)<span id="i_save_voxel_block"></span> **save_voxel_block**( [VoxelBuffer](VoxelBuffer.md) buffer, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_position, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) lod_index ) 

`buffer`: Block of voxels to save. It is strongly recommended to not keep a reference to that data afterward, because streams are allowed to cache it, and saved data must represent either snapshots (copies) or last references to the data after the volume they belonged to is destroyed.

`block_position`: Position of the block in block coordinates within the specified LOD.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_try_flush"></span> **try_flush**( ) 

Same as [flush](VoxelStream.md#i_flush), but returns `false` if some data could not be written, for example because another program locks the file. An error is printed too. Data that was not written stays in the cache, so this can be called again.

Returns `true` if there was nothing to write, which is always the case of streams that have no cache. It does not tell if earlier saves failed, see [VoxelSaveCompletionTracker.has_failed](VoxelSaveCompletionTracker.md#i_has_failed).

[VoxelStreamRegionFiles](VoxelStreamRegionFiles.md) writes blocks when they are saved, and here only where they are in the files. If this returns `false`, blocks saved since the last successful call can still be loaded from this stream, but they can be missing or damaged for another one, or after a restart.

_Generated on Dec 31, 2026_
