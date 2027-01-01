# VoxelVolume

Inherits: [VoxelNode](VoxelNode.md)

A finite set of blocky voxels that grows and shrinks with edits.

## Description: 

Holds the voxels of an object that is not part of a terrain, for example something that is built from voxels and moves. All of its voxels are always in memory. It needs no [VoxelViewer](VoxelViewer.md), has no stream and no generator, and can be used outside of the scene tree.

It only stores voxels for now: nothing is drawn, and it has no colliders. Voxels are not saved with scenes, only the properties are. Use [save_to_bytes](VoxelVolume.md#i_save_to_bytes) to store them in your own files.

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


Type                                                                            | Name                         | Default           
------------------------------------------------------------------------------- | ---------------------------- | ------------------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [chunk_size](#i_chunk_size)  | 16                
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [max_size](#i_max_size)      | 256               
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)  | [origin](#i_origin)          | Vector3i(0, 0, 0) 
<p></p>

## Methods: 


Return                                                                                        | Signature                                                                                                                                     
--------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                                     | [clear](#i_clear) ( )                                                                                                                         
[AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)                        | [get_used_box](#i_get_used_box) ( ) const                                                                                                     
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                          | [get_voxel_count](#i_get_voxel_count) ( ) const                                                                                               
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                        | [is_empty](#i_is_empty) ( ) const                                                                                                             
[Error](https://docs.godotengine.org/en/stable/classes/class_error.html)                      | [load_from_bytes](#i_load_from_bytes) ( [PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html) bytes )  
[PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html)  | [save_to_bytes](#i_save_to_bytes) ( ) const                                                                                                   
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

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_origin"></span> **origin** = Vector3i(0, 0, 0)

A position in voxels that you can use as you like, for example for where the object was in a terrain. It changes nothing in the volume. It is stored with scenes and by [save_to_bytes](VoxelVolume.md#i_save_to_bytes), and [load_from_bytes](VoxelVolume.md#i_load_from_bytes) replaces it.

## Method Descriptions

### [void](#)<span id="i_clear"></span> **clear**( ) 

Removes all voxels and metadata. [origin](VoxelVolume.md#i_origin) stays as it is.

### [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)<span id="i_get_used_box"></span> **get_used_box**( ) 

Returns the smallest box with all voxels that are not air or have metadata. If there are none, position and size are zero. This is fast, because the result is updated by each edit.

Coordinates above 16 million are rounded, because [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) uses numbers with limited precision.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_voxel_count"></span> **get_voxel_count**( ) 

Returns how many voxels are not air. This is fast, because the result is updated by each edit.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_empty"></span> **is_empty**( ) 

Returns `true` if all voxels are air. There can still be metadata, which [get_used_box](VoxelVolume.md#i_get_used_box) includes.

### [Error](https://docs.godotengine.org/en/stable/classes/class_error.html)<span id="i_load_from_bytes"></span> **load_from_bytes**( [PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html) bytes ) 

Replaces all voxels, metadata and [origin](VoxelVolume.md#i_origin) with those that [save_to_bytes](VoxelVolume.md#i_save_to_bytes) returned. Other properties are not in the data and stay as they are. The signals are the same as after an edit: [VoxelVolume.changed](VoxelVolume.md#signals) has a box around everything that was there before and that is there now.

Returns [OK](VoxelVolume.md#i_OK) if it worked. Otherwise it prints an error, and the volume stays as it was:

- [ERR_FILE_UNRECOGNIZED](VoxelVolume.md#i_ERR_FILE_UNRECOGNIZED): the data is not a volume, or has a version that is not supported.

- [ERR_FILE_CORRUPT](VoxelVolume.md#i_ERR_FILE_CORRUPT): the data is damaged or not complete. A checksum finds changes that happened by accident.

- [ERR_INVALID_PARAMETER](VoxelVolume.md#i_ERR_INVALID_PARAMETER): [VoxelNode.format](VoxelNode.md#i_format) has other depths than the volume that was saved. Voxels are never converted, so set the same format before loading. The depth of [VoxelBuffer.CHANNEL_DATA5](VoxelBuffer.md#i_CHANNEL_DATA5) doesn't matter.

- [ERR_PARAMETER_RANGE_ERROR](VoxelVolume.md#i_ERR_PARAMETER_RANGE_ERROR): the saved volume is larger than [max_size](VoxelVolume.md#i_max_size).

- [ERR_UNAUTHORIZED](VoxelVolume.md#i_ERR_UNAUTHORIZED): metadata has something that [save_to_bytes](VoxelVolume.md#i_save_to_bytes) would refuse. Objects are never created from the data, so it can't run code.

The data can come from somebody else: sizes are checked before memory is reserved for them. Metadata is limited to 16 MiB, but can take about 20 times as much memory once it is loaded, and loading can take several seconds if one block has thousands of entries and some of them are very large. If that matters, limit the size of [param bytes] and how often you load.

### [PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html)<span id="i_save_to_bytes"></span> **save_to_bytes**( ) 

Returns all voxels, their metadata and [origin](VoxelVolume.md#i_origin) as bytes, which [load_from_bytes](VoxelVolume.md#i_load_from_bytes) can load again. This also works if the volume is empty. They are always compressed with LZ4, whatever the project settings say. The same voxels and metadata always give the same bytes, whatever the order of edits was, as long as the version of this library is the same. Dictionaries are only the same if their keys have the same order.

Values in [VoxelBuffer.CHANNEL_DATA5](VoxelBuffer.md#i_CHANNEL_DATA5) are [b]not[/b] saved, and are 0 after loading. Terrains store computed light there, and a volume can't tell if it is used for something else. If you need to save values of your own, use [VoxelBuffer.CHANNEL_DATA6](VoxelBuffer.md#i_CHANNEL_DATA6), [VoxelBuffer.CHANNEL_DATA7](VoxelBuffer.md#i_CHANNEL_DATA7) or metadata.

Prints an error and returns an empty array if the volume can't be saved:

- Metadata has objects, callables, signals or RIDs, or arrays or dictionaries that are typed for objects. Objects that are `null` are fine.

- Metadata has more than 100 arrays and dictionaries inside of each other.

- The encoded metadata of all voxels takes more than 16 MiB, or all blocks together take more than about 2 GB before compression.

```
var file := FileAccess.open("user://ship.bin", FileAccess.WRITE)
file.store_buffer(volume.save_to_bytes())
file.close()

var error := other_volume.load_from_bytes(FileAccess.get_file_as_bytes("user://ship.bin"))
if error != OK:
	print("The volume could not be loaded: ", error_string(error))
```
The format is described in the page "Voxel volume format v1" of the documentation.

_Generated on Jan 01, 2027_
