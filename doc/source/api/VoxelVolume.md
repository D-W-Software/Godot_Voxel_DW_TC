# VoxelVolume

Inherits: [VoxelNode](VoxelNode.md)

A finite set of blocky voxels that grows and shrinks with edits.

## Description: 

Holds the voxels of an object that is not part of a terrain, for example something that is built from voxels and moves. All of its voxels are always in memory. It needs no [VoxelViewer](VoxelViewer.md), has no stream and no generator, and can be used outside of the scene tree.

It only stores voxels for now: nothing is drawn, and it has no colliders. Voxels are not saved with scenes, only the properties are.

Voxels are edited with the tool that [VoxelNode.get_voxel_tool](VoxelNode.md#i_get_voxel_tool) returns, a [VoxelToolVolume](VoxelToolVolume.md). Coordinates are those of the node, in voxels, and can be negative.

Voxels are air if they have 0 in both [VoxelBuffer.CHANNEL_TYPE](VoxelBuffer.md#i_CHANNEL_TYPE) and [VoxelBuffer.CHANNEL_COLOR](VoxelBuffer.md#i_CHANNEL_COLOR). Voxels are stored in blocks of 16x16x16. A block that only has air and no metadata is removed, and values in its other channels are lost. Writing other channels where there is no block does nothing.

Edits, and everything else in this class, must happen on the main thread.

```
func _ready() -> void:
	var volume := VoxelVolume.new()
	volume.changed.connect(func(box: AABB) -> void: print("Changed: ", box))
	volume.emptied.connect(volume.queue_free)
	add_child(volume)

	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = 1
	tool.do_box(Vector3i(-2, 0, -2), Vector3i(2, 0, 2))
	print(volume.get_voxel_count()) # Prints 25
	print(volume.get_used_box()) # Prints [P: (-2.0, 0.0, -2.0), S: (5.0, 1.0, 5.0)]
```
[VoxelNode.stream](VoxelNode.md#i_stream) and [VoxelNode.generator](VoxelNode.md#i_generator) are always `null`: setting one prints an error and changes nothing. [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) and [VoxelNode.convert_to_nodes](VoxelNode.md#i_convert_to_nodes) are not supported and print errors. Changing [VoxelNode.format](VoxelNode.md#i_format) to one with other depths removes all voxels.

## Properties: 


Type                                                                  | Name                         | Default 
--------------------------------------------------------------------- | ---------------------------- | --------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [chunk_size](#i_chunk_size)  | 16      
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [max_size](#i_max_size)      | 256     
<p></p>

## Methods: 


Return                                                                  | Signature                                       
----------------------------------------------------------------------- | ------------------------------------------------
[void](#)                                                               | [clear](#i_clear) ( )                           
[AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)  | [get_used_box](#i_get_used_box) ( ) const       
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)    | [get_voxel_count](#i_get_voxel_count) ( ) const 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [is_empty](#i_is_empty) ( ) const               
<p></p>

## Signals: 

### changed( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) box ) 

Emitted at the start of the next process frame after one or several edits, with a box around all of them. It can be larger than what really changed. Edits in a handler of this signal cause another one a frame later. This also works outside of the scene tree, but needs a [SceneTree](https://docs.godotengine.org/en/stable/classes/class_scenetree.html) as main loop.

### emptied( ) 

Emitted after [VoxelVolume.changed](VoxelVolume.md#signals) when the last voxel that is not air was removed. It is not emitted if the volume has been filled again since. Metadata can remain.

## Property Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_chunk_size"></span> **chunk_size** = 16

How many voxels a mesh has on each side, 8 or 16. Volumes have no meshes yet, so this does nothing for now.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_size"></span> **max_size** = 256

How large the box of [get_used_box](VoxelVolume.md#i_get_used_box) can be on each side, from 1 to 1024. An edit that would make it larger prints an error and changes nothing, see [VoxelToolVolume](VoxelToolVolume.md). This can't be set to less than what is already used.

## Method Descriptions

### [void](#)<span id="i_clear"></span> **clear**( ) 

Removes all voxels and metadata.

### [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)<span id="i_get_used_box"></span> **get_used_box**( ) 

Returns the smallest box with all voxels that are not air or have metadata. If there are none, position and size are zero. This is fast, because the result is updated by each edit.

Coordinates above 16 million are rounded, because [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) uses numbers with limited precision.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_voxel_count"></span> **get_voxel_count**( ) 

Returns how many voxels are not air. This is fast, because the result is updated by each edit.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_empty"></span> **is_empty**( ) 

Returns `true` if all voxels are air. There can still be metadata, which [get_used_box](VoxelVolume.md#i_get_used_box) includes.

_Generated on Jan 01, 2027_
