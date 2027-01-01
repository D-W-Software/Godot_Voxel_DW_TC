# VoxelStreamSQLite

Inherits: [VoxelStream](VoxelStream.md)

Saves voxel data into a single SQLite database file.

## Description: 

Saved blocks are first kept in memory, and written to the database in groups or when [VoxelStream.flush](VoxelStream.md#i_flush) is called. Blocks that cannot be written (for example because the disk is full) stay in memory, where they can still be loaded, and the next flush tries to write them again.

## Properties: 


Type                                                                        | Name                                                           | Default                          
--------------------------------------------------------------------------- | -------------------------------------------------------------- | ---------------------------------
[String](https://docs.godotengine.org/en/stable/classes/class_string.html)  | [database_path](#i_database_path)                              | ""                               
[CoordinateFormat](VoxelStreamSQLite.md#enumerations)                       | [preferred_coordinate_format](#i_preferred_coordinate_format)  | COORDINATE_FORMAT_STRING_CSD (2) 
<p></p>

## Methods: 


Return                                                                  | Signature                                                                                                                             
----------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------
[VoxelSaveCompletionTracker](VoxelSaveCompletionTracker.md)             | [copy_database](#i_copy_database) ( [String](https://docs.godotengine.org/en/stable/classes/class_string.html) path )                 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [is_key_cache_enabled](#i_is_key_cache_enabled) ( ) const                                                                             
[void](#)                                                               | [set_key_cache_enabled](#i_set_key_cache_enabled) ( [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled )  
<p></p>

## Enumerations: 

enum **CoordinateFormat**: 

- <span id="i_COORDINATE_FORMAT_INT64_X16_Y16_Z16_L16"></span>**COORDINATE_FORMAT_INT64_X16_Y16_Z16_L16** = **0** --- Coordinates are stored in a 64-bit integer key, where X, Y, Z and LOD are 16-bit signed integers.
- <span id="i_COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7"></span>**COORDINATE_FORMAT_INT64_X19_Y19_Z19_L7** = **1** --- Coordinates are stored in a 64-bit integer key, where X, Y and Z are 19-bit signed integers, and LOD is a 7-bit unsigned integer.
- <span id="i_COORDINATE_FORMAT_STRING_CSD"></span>**COORDINATE_FORMAT_STRING_CSD** = **2** --- Coordinates are stored in strings of comma-separated base 10 numbers "X,Y,Z,LOD".
- <span id="i_COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5"></span>**COORDINATE_FORMAT_BLOB80_X25_Y25_Z25_L5** = **3** --- Coordinates are stored in 80-bit blobs, where X, Y and Z are 25-bit signed integers and LOD is a 5-bit unsigned integer.
- <span id="i_COORDINATE_FORMAT_COUNT"></span>**COORDINATE_FORMAT_COUNT** = **4**


## Property Descriptions

### [String](https://docs.godotengine.org/en/stable/classes/class_string.html)<span id="i_database_path"></span> **database_path** = ""

Path to the database file. `res://` and `user://` should work, however `res://` will not work after export (see [ why here](https://docs.godotengine.org/en/stable/tutorials/io/data_paths.html#accessing-persistent-user-data-user)). The path can be relative to the game's executable. Directories in the path must exist. If the file does not exist, it will be created.

Saving a block when no path is set is an error, and the block is not saved.

Before the path changes, blocks waiting in memory are written to the previous database. Those that cannot be written are lost, and an error is printed. Terrains using the stream can still keep blocks that could not be saved, also after they restart. They use them when these blocks load again, and save them into the new database the next time [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) is called. To open another world, assign a new stream to the terrain instead of changing the path.

### [CoordinateFormat](VoxelStreamSQLite.md#enumerations)<span id="i_preferred_coordinate_format"></span> **preferred_coordinate_format** = COORDINATE_FORMAT_STRING_CSD (2)

Sets which block coordinate format will be used when creating new databases. This affects the range of supported coordinates and how quickly SQLite can execute queries (to a minor extent). When opening existing databases, this setting will be ignored, and the format of the database will be used instead. Changing the format of an existing database is currently not possible, and may require using a script to load individual blocks from one stream and save them to a new one.

## Method Descriptions

### [VoxelSaveCompletionTracker](VoxelSaveCompletionTracker.md)<span id="i_copy_database"></span> **copy_database**( [String](https://docs.godotengine.org/en/stable/classes/class_string.html) path ) 

Writes a copy of the database into another file, for example as a backup, while the terrain keeps running. Returns at once: a task does the work, and the tracker tells when it is complete and if it failed. The tracker always has one task, and is never `null`. The copy is a normal database that another [VoxelStreamSQLite](VoxelStreamSQLite.md) can use.

The copy has everything the stream got before it is made, also blocks that are still in its cache. The terrain only gives edited blocks to the stream when they unload or when it saves them, so to have all edits in the copy, save them first:

```
func back_up_world(terrain: VoxelNode, path: String) -> bool:
	var save_tracker := terrain.save_modified_blocks()
	while not save_tracker.is_complete():
		await get_tree().process_frame
	if save_tracker.has_failed():
		return false
	var stream: VoxelStreamSQLite = terrain.stream
	var copy_tracker := stream.copy_database(path)
	while not copy_tracker.is_complete():
		await get_tree().process_frame
	return not copy_tracker.has_failed()
```
`path` can begin with `user://` or `res://`. Its directory must exist. If there is a file already, it is replaced once the new copy is complete. Until then, the copy is in a temporary file beside it, with a name ending in `.tmp`, so there must be enough space for both. That file only stays if the game ends before the copy is complete, and can be deleted then.

If copying fails, an error is printed, [VoxelSaveCompletionTracker.has_failed](VoxelSaveCompletionTracker.md#i_has_failed) returns `true`, and an earlier copy at `path` is still there, unchanged. This happens if:

- `path` is empty, is a directory, is in a directory that does not exist, or is the database itself, even if it is written differently.

- The stream has no database, or its path changes before the task runs.

- The database is locked by another program for more than about a second, or blocks of the cache can't be written into it.

- The copy can't be written, for example because the disk is full.

- An earlier copy at `path` is in use, or was not closed properly, so there is a file with the same name and `-journal` or `-wal` at the end. Systems other than Windows do not always notice that the earlier copy is in use, so close it first.

Once the cause is gone, call this method again.

Loading and saving wait while the copy is made, but frames go on. It takes longer the larger the database is: roughly 0.3 seconds for 100 MB on an NVMe SSD, but it can be several seconds if the drive is slow or busy. If blocks of the cache have to be written first, reading or changing [database_path](VoxelStreamSQLite.md#i_database_path) can wait for that. Don't call [VoxelStream.flush](VoxelStream.md#i_flush) or [VoxelStream.try_flush](VoxelStream.md#i_try_flush) meanwhile: they may have to wait too, and can fail, but no block is lost. The database is copied as it is, so if it is damaged, the copy is too.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_key_cache_enabled"></span> **is_key_cache_enabled**( ) 

*(This method has no documentation)*

### [void](#)<span id="i_set_key_cache_enabled"></span> **set_key_cache_enabled**( [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled ) 

Enables caching keys of the database to speed up loading queries in terrains that only save sparse edited blocks. This won't provide any benefit if your terrain saves all its blocks (for example if the output of the generator is saved).

This must be called before any call to `load_voxel_block` (before the terrain starts using it), otherwise it won't work properly. You may use a script to do this.

_Generated on Dec 31, 2026_
