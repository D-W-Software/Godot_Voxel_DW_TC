# VoxelSaveCompletionTracker

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Object returned by some asynchronous functions to track progress and completion.

Returned by [VoxelTerrain.save_modified_blocks](VoxelTerrain.md#i_save_modified_blocks). To know if everything is written before quitting, stop editing the terrain, wait for the tracker, then flush the stream:

```
func save_world(terrain: VoxelNode) -> bool:
	var tracker := terrain.save_modified_blocks()
	while not (tracker.is_complete() or tracker.is_aborted()):
		await get_tree().process_frame
	# Blocks unloaded earlier can still be waiting to be saved, and are not tracked
	while VoxelEngine.get_stats().tasks.streaming > 0:
		await get_tree().process_frame
	# Also writes what the stream cached from earlier saves
	var flushed: bool = terrain.stream != null and terrain.stream.try_flush()
	return flushed and not tracker.has_failed()
```

If this returns `false`, some changes are not written, so the game can tell the player and try again instead of quitting. Data that could only not be flushed stays in the cache of the stream, and [VoxelStream.try_flush](VoxelStream.md#i_try_flush) tries to write it again. Blocks that the stream did not accept are not saved again until they are modified again. Failed saves of blocks that were unloaded earlier are only printed as errors.

## Methods: 


Return                                                                  | Signature                                               
----------------------------------------------------------------------- | --------------------------------------------------------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)    | [get_remaining_tasks](#i_get_remaining_tasks) ( ) const 
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)    | [get_total_tasks](#i_get_total_tasks) ( ) const         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [has_failed](#i_has_failed) ( ) const                   
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [is_aborted](#i_is_aborted) ( ) const                   
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [is_complete](#i_is_complete) ( ) const                 
<p></p>

## Method Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_remaining_tasks"></span> **get_remaining_tasks**( ) 

*(This method has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_total_tasks"></span> **get_total_tasks**( ) 

*(This method has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_has_failed"></span> **has_failed**( ) 

Returns `true` if some of the tracked blocks could not be saved, if the stream could not be flushed after saving them, if the terrain has no stream, or if saving was aborted. The result is final once [is_complete](#i_is_complete) or [is_aborted](#i_is_aborted) returns `true`.

Not all streams can tell that a block was not saved: [VoxelStreamSQLite](VoxelStreamSQLite.md) and [VoxelStreamRegionFiles](VoxelStreamRegionFiles.md) do, [VoxelStreamScript](VoxelStreamScript.md) does not.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_aborted"></span> **is_aborted**( ) 

Returns `true` if a tracked task was aborted because of an internal error. In this case [is_complete](#i_is_complete) may never return `true`.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_complete"></span> **is_complete**( ) 

Returns `true` when all the tracked tasks have run, even if some could not save their block. See [has_failed](#i_has_failed).

_Generated on Aug 20, 2026_
