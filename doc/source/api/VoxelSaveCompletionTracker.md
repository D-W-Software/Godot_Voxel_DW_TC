# VoxelSaveCompletionTracker

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Object returned by some asynchronous functions to track progress and completion.

## Description: 

Returned by [VoxelStreamSQLite.copy_database](VoxelStreamSQLite.md#i_copy_database), where it tracks one task that makes the copy, and by [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks), which the rest of this page is about. There, it tracks all blocks of the terrain and instances of its [VoxelInstancer](VoxelInstancer.md) that had to be saved at the time of the call, including those of blocks that unloaded before and were still waiting to be saved. After them, it tracks one flush of the stream (see [VoxelStream.flush](VoxelStream.md#i_flush)), which happens even if nothing was modified. To know if everything is written, for example before quitting, stop editing the terrain, call the method, wait for the tracker, then check [has_failed](VoxelSaveCompletionTracker.md#i_has_failed):

```
func save_world(terrain: VoxelNode) -> bool:
	var tracker := terrain.save_modified_blocks()
	while not tracker.is_complete():
		await get_tree().process_frame
	return not tracker.has_failed()
```
Projects that also wait until `VoxelEngine.get_stats().tasks.streaming` is 0 and then call [VoxelStream.try_flush](VoxelStream.md#i_try_flush), which was necessary before, keep working.

There is no need to stop viewers or loading: saves that a tracker waits for run before blocks are loaded.

If several terrains use the same stream, do this for each of them: a tracker only waits for the saves of its own terrain.

If the stream of the terrain changes meanwhile, or the terrain restarts or is removed, the tracker still completes, and tells about the stream the terrain had when the method was called.

What is written then is safe if the game crashes or its process gets killed. If the computer itself crashes or loses power, [VoxelStreamSQLite](VoxelStreamSQLite.md) still has it, as far as the disk keeps what it reported as written, but [VoxelStreamRegionFiles](VoxelStreamRegionFiles.md) can lose it, because the operating system may not have written it to the disk yet. Other streams decide themselves what they do when saving, see [VoxelStream.flush](VoxelStream.md#i_flush).

If this returns `false`, some changes are not written, so the game can tell the player instead of quitting. What calling it again can do depends on what failed:

- Data that the stream accepted but could not flush, for example because another program locks the file, stays in the cache of the stream. Calling it again tries to write it again.

- Voxels of the terrain and instances of its [VoxelInstancer](VoxelInstancer.md) that the stream did not accept are kept in memory, also if their block unloads. Calling it again tries to save them again, which works once the cause is gone, for example when there is space on the disk again.

The cause may never go away, so don't repeat it until it works: let the player choose to quit anyway.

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

Returns how many of the tracked tasks did not complete yet. See [get_total_tasks](VoxelSaveCompletionTracker.md#i_get_total_tasks).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_total_tasks"></span> **get_total_tasks**( ) 

Returns the number of tracked tasks: one for each save, including those that were already waiting when [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) was called, and one for the flush of the stream. The same block can have several saves. Returns 0 if the terrain has no stream.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_has_failed"></span> **has_failed**( ) 

Returns `true` if some of the tracked blocks could not be saved, if the stream could not be flushed after saving them, or if the terrain has no stream. Check it once [is_complete](VoxelSaveCompletionTracker.md#i_is_complete) returns `true`. A block that could not be saved doesn't count if a newer version of it, tracked too, was saved.

Also returns `true` as long as any other block of the terrain is not saved because its last save failed, for example when it was unloaded earlier. This ends when the block is saved again, which each call of [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) tries. Saves in progress don't count as failures, and neither does output of the generator that could not be saved (see [VoxelStream.save_generator_output](VoxelStream.md#i_save_generator_output)), because it can be generated again. Assigning another stream to the terrain starts over, while trackers created before still tell about the previous stream.

Not all streams can tell that a block was not saved: [VoxelStreamSQLite](VoxelStreamSQLite.md) and [VoxelStreamRegionFiles](VoxelStreamRegionFiles.md) do, for example when the disk is full, and [VoxelStreamScript](VoxelStreamScript.md) does not. If the stream does not support instances, those of a [VoxelInstancer](VoxelInstancer.md) are not saved, but this is not reported as a failure.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_aborted"></span> **is_aborted**( ) 

Always returns `false` for trackers of [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks): they complete even if something could not be saved, see [has_failed](VoxelSaveCompletionTracker.md#i_has_failed). The same goes for [VoxelStreamSQLite.copy_database](VoxelStreamSQLite.md#i_copy_database), unless the engine shuts down before the copy begins.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_complete"></span> **is_complete**( ) 

Returns `true` when all the tracked saves and the flush of the stream have run, even if some could not write their data. See [has_failed](VoxelSaveCompletionTracker.md#i_has_failed).

_Generated on Dec 31, 2026_
