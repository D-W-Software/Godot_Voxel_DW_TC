# VoxelSaveCompletionTracker

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Object returned by some asynchronous functions to track progress and completion.

## Description: 

Returned by [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks). To know if everything is written before quitting, stop editing the terrain, wait for the tracker, then flush the stream:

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
If this returns `false`, some changes are not written, so the game can tell the player instead of quitting. What calling it again can do depends on what failed:

- Data that the stream accepted but could not flush, for example because another program locks the file, stays in the cache of the stream. Calling it again tries to write it again.

- Voxels of a [VoxelTerrain](VoxelTerrain.md) and instances of a [VoxelInstancer](VoxelInstancer.md) that the stream did not accept are kept in memory. Calling it again tries to save them again, which works once the cause is gone, for example when there is space on the disk again.

- Voxels of a [VoxelLodTerrain](VoxelLodTerrain.md) that the stream did not accept are not saved again until they are modified again. Calling it again does not help, and keeps returning `false`.

So don't repeat it until it works: let the player choose to quit anyway.

This does not tell about instances of a [VoxelInstancer](VoxelInstancer.md) that are still loading, or that the stream can't read at the moment. If the terrain was edited around them, the stream keeps the ones it has, also those that lost their ground.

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

Returns `true` if some of the tracked blocks could not be saved, if the stream could not be flushed after saving them, if the terrain has no stream, or if saving was aborted. Check it once [is_complete](VoxelSaveCompletionTracker.md#i_is_complete) or [is_aborted](VoxelSaveCompletionTracker.md#i_is_aborted) returns `true`.

Also returns `true` as long as any other block of the terrain is not saved because its last save failed, for example when it was unloaded earlier. This ends when the block is saved again: [VoxelTerrain](VoxelTerrain.md) does it for voxels and [VoxelInstancer](VoxelInstancer.md) for instances each time [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) is called, while voxels of a [VoxelLodTerrain](VoxelLodTerrain.md) have to be modified again first. Saves in progress don't count as failures, and neither does output of the generator that could not be saved (see [VoxelStream.save_generator_output](VoxelStream.md#i_save_generator_output)), because it can be generated again. Assigning another stream to the terrain starts over, while trackers created before still tell about the previous stream.

Not all streams can tell that a block was not saved: [VoxelStreamSQLite](VoxelStreamSQLite.md) and [VoxelStreamRegionFiles](VoxelStreamRegionFiles.md) do, [VoxelStreamScript](VoxelStreamScript.md) does not. If the stream does not support instances, those of a [VoxelInstancer](VoxelInstancer.md) are not saved, but this is not reported as a failure.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_aborted"></span> **is_aborted**( ) 

Returns `true` if a tracked task was aborted because of an internal error. In this case [is_complete](VoxelSaveCompletionTracker.md#i_is_complete) may never return `true`.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_complete"></span> **is_complete**( ) 

Returns `true` when all the tracked tasks have run, even if some could not save their block. See [has_failed](VoxelSaveCompletionTracker.md#i_has_failed).

_Generated on Dec 30, 2026_
