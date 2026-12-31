# VoxelStreamRegionFiles

Inherits: [VoxelStream](VoxelStream.md)

Loads and saves blocks to region files indexed by world position, under a directory.

## Description: 

Loads and saves blocks to the filesystem, in multiple region files indexed by world position, under a directory. Regions pack many blocks together, so it reduces file switching and improves performance. Inspired by [Seed of Andromeda](https://www.seedofandromeda.com/blogs/1-creating-a-region-file-system-for-a-voxel-game) and Minecraft.

Region files are not thread-safe. Because of this, internal mutexing may often constrain the use by one thread only.

If a block could not be written, saving it fails, and the terrain keeps it in memory, see [VoxelSaveCompletionTracker.has_failed](VoxelSaveCompletionTracker.md#i_has_failed). If that block was saved before, its previous version can be lost, because it is overwritten in place. So let the player free some space and save again before quitting. Other blocks are not affected.

A file that exists but can't be opened or is damaged is never replaced. Loading and saving its blocks fails with an error.

## Properties: 


Type                                                                        | Name                                   | Default 
--------------------------------------------------------------------------- | -------------------------------------- | --------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)        | [block_size_po2](#i_block_size_po2)    | 4       
[String](https://docs.godotengine.org/en/stable/classes/class_string.html)  | [directory](#i_directory)              | ""      
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)        | [region_size_po2](#i_region_size_po2)  | 4       
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)        | [sector_size](#i_sector_size)          | 512     
<p></p>

## Methods: 


Return                                                                        | Signature                                                                                                                              
----------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                     | [convert_files](#i_convert_files) ( [Dictionary](https://docs.godotengine.org/en/stable/classes/class_dictionary.html) new_settings )  
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)  | [get_region_size](#i_get_region_size) ( ) const                                                                                        
<p></p>

## Property Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_block_size_po2"></span> **block_size_po2** = 4

Size of blocks in voxels, as a power of two: 4 means 16x16x16 voxels. It can be from 1 to 6. It must be the same as the block size of the terrain. If the directory already has a save, use [convert_files](VoxelStreamRegionFiles.md#i_convert_files) to change it.

A block can take at most 255 sectors, also if its voxels can't be compressed. If it could take more, the first block that is saved in a new directory is refused with an error. So larger blocks need larger sectors: with the default depths of channels, blocks of 32 voxels need a [sector_size](VoxelStreamRegionFiles.md#i_sector_size) of 1549 or more. Deeper channels need more.

### [String](https://docs.godotengine.org/en/stable/classes/class_string.html)<span id="i_directory"></span> **directory** = ""

Directory under which the data is saved.

After the directory changes, terrains using the stream can still keep blocks that could not be saved in the previous one, also after they restart. They use them when these blocks load again, and save them into the new directory the next time [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) is called. To open another world, assign a new stream to the terrain instead of changing the directory.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_region_size_po2"></span> **region_size_po2** = 4

Size of regions in blocks, as a power of two: 4 means that each file has up to 16x16x16 blocks. It can be from 1 to 7. If the directory already has a save, use [convert_files](VoxelStreamRegionFiles.md#i_convert_files) to change it.

All blocks of a region together can take at most 16777215 sectors. If they could take more, the first block that is saved in a new directory is refused with an error. This matters for regions of 64 or 128 blocks: with the default depths of channels and blocks of 16 voxels, regions of 64 blocks need a [sector_size](VoxelStreamRegionFiles.md#i_sector_size) of 784 or more.

A region file can't be larger than 4 GB. Saving a block that would need more fails with an error.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_sector_size"></span> **sector_size** = 512

Files are divided into sectors of this size in bytes, and each block takes one or more whole sectors. It can be from 256 to 65535. Small sectors waste less space, large ones allow larger blocks and regions, see [block_size_po2](VoxelStreamRegionFiles.md#i_block_size_po2) and [region_size_po2](VoxelStreamRegionFiles.md#i_region_size_po2). If the directory already has a save, use [convert_files](VoxelStreamRegionFiles.md#i_convert_files) to change it.

Metadata of voxels and blocks counts too. A block with so much metadata that it takes more than 255 sectors can't be saved, and saving it fails with an error.

## Method Descriptions

### [void](#)<span id="i_convert_files"></span> **convert_files**( [Dictionary](https://docs.godotengine.org/en/stable/classes/class_dictionary.html) new_settings ) 

Changes settings of a save that already has blocks, by writing all of them into new files. This can take a long time. Don't use it while a terrain uses the stream.

`new_settings` must contain `block_size_po2`, `region_size_po2` and `sector_size`, see the properties with these names. Settings that region files don't support are refused with an error, and no file is changed.

If the size of blocks changes, voxels and their metadata are kept, but metadata of whole blocks ([VoxelBuffer.set_block_metadata](VoxelBuffer.md#i_set_block_metadata)) is lost. If blocks become larger, the parts of a new block for which nothing was saved get the default values of the channels. They count as saved, so a generator does not fill them.

If the directory can't be renamed, nothing changes, and the stream can still be used. If the new files can't be created after that, the directory gets its name back.

The files from before are not deleted: their directory is renamed by adding `_old` (and a number, if that exists already).

Blocks that can't be read are left out of the new files, so they count as never saved. Blocks that can't be saved are left out too. An error is then printed with the numbers of region files and blocks that could not be read, and of blocks that could not be saved. In this case, keep the old directory.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_get_region_size"></span> **get_region_size**( ) 

*(This method has no documentation)*

_Generated on Dec 31, 2026_
