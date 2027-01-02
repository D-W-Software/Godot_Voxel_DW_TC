# VoxelVolume

Inherits: [VoxelNode](VoxelNode.md)

A finite set of blocky voxels that grows and shrinks with edits.

## Description: 

Holds the voxels of an object that is not part of a terrain, for example something that is built from voxels and moves. All of its voxels are always in memory. It needs no [VoxelViewer](VoxelViewer.md), has no stream and no generator, and can be edited outside of the scene tree.

Rigid bodies and physics queries only notice it if [body_enabled](VoxelVolume.md#i_body_enabled) is on. Voxels are not saved with scenes, only the properties are. Use [save_to_bytes](VoxelVolume.md#i_save_to_bytes) to store them in your own files.

With a [VoxelMesherBlocky](VoxelMesherBlocky.md) or a [VoxelMesherCubes](VoxelMesherCubes.md) as [VoxelNode.mesher](VoxelNode.md#i_mesher), voxels are drawn with the same meshes as in a [VoxelTerrain](VoxelTerrain.md). Meshes are built by the threads of [VoxelEngine](VoxelEngine.md), and only those that an edit affects. All meshes of an edit appear in the same frame, so there are no gaps between them meanwhile. If edits follow each other faster than they can be meshed, some of the states between them are never shown, but each state that is shown is complete. See [is_meshed](VoxelVolume.md#i_is_meshed) and [VoxelVolume.meshed](VoxelVolume.md#signals). Voxels outside of the volume count as air. If the mesher uses light, the volume looks as in full daylight, because volumes have no light of their own yet.

Meshes are built again when another mesher or library is set, and when the library is baked. Changes of other settings of the mesher, such as [VoxelMesherBlocky.occlusion_enabled](VoxelMesherBlocky.md#i_occlusion_enabled), only show after calling [remesh_all_blocks](VoxelVolume.md#i_remesh_all_blocks).

Without a screen, for example on a dedicated server or with `--headless`, no meshes are built, because nobody would see them. Signals are the same, so [VoxelVolume.meshed](VoxelVolume.md#signals) still comes after each change. Enable [build_meshes_when_headless](VoxelVolume.md#i_build_meshes_when_headless) if you need meshes there.

Volumes can be created, moved to another parent or world, changed and freed at any time, also while their meshes are built. Outside of the scene tree they are meshed too. In handlers of their own signals, free them with [Node.queue_free](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-queue-free).

Moving a volume does not mesh anything. With [SceneTree.physics_interpolation](https://docs.godotengine.org/en/stable/classes/class_scenetree.html#class-scenetree-property-physics-interpolation), volumes that are moved in physics frames are drawn between their last two positions, like other nodes. The global transform is interpolated, so under a parent that turns, a volume can be drawn slightly off other children of this parent between two physics frames. Moves outside of physics frames show immediately. Call [Node.reset_physics_interpolation](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-reset-physics-interpolation) after moving a volume to a place where it should appear at once.

With [body_enabled](VoxelVolume.md#i_body_enabled), the volume has a body in the physics server that behaves like an [AnimatableBody3D](https://docs.godotengine.org/en/stable/classes/class_animatablebody3d.html): it pushes rigid bodies, and nothing moves it except you. Its shapes are the collision boxes of the voxels, merged into as few boxes as reasonable, and they change in the same frame as the meshes. They are built by the same threads, also without a screen, and an edit only builds those of the chunks in which voxels changed. With a [VoxelMesherBlocky](VoxelMesherBlocky.md), the boxes are [VoxelBlockyModel.collision_aabbs](VoxelBlockyModel.md#i_collision_aabbs), and with a [VoxelMesherCubes](VoxelMesherCubes.md), each voxel that has a color is a cube.

If you move the volume in physics frames, for example in [Node._physics_process](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-physics-process), what stands on it is carried along. Any other way to move it is a jump: the body is at the new place at once without having a velocity, and nothing is carried. That is the case for moves in [Node._process](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-process), and for [teleport](VoxelVolume.md#i_teleport), which you can use in physics frames. Each move wakes the rigid bodies around the volume, and so does each change of its shapes, because they would stay in the air otherwise.

If you scale a volume, its shapes are scaled, so the body still matches the voxels. Changing the scale is a jump. If a parent is scaled differently along its axes and the volume is turned in it, the body doesn't match, and a warning is printed.

When shapes near an [Area3D](https://docs.godotengine.org/en/stable/classes/class_area3d.html) or a rigid body with [RigidBody3D.contact_monitor](https://docs.godotengine.org/en/stable/classes/class_rigidbody3d.html#class-rigidbody3d-property-contact-monitor) are replaced, these can report that the volume left and entered again. With Jolt Physics, this can also happen far from the change if many shapes of a volume with many shapes change at once, because changing them one by one would take long.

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
[VoxelNode.stream](VoxelNode.md#i_stream) and [VoxelNode.generator](VoxelNode.md#i_generator) are always `null`: setting one prints an error and changes nothing. [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) is not supported and prints an error. [VoxelNode.convert_to_nodes](VoxelNode.md#i_convert_to_nodes) returns the meshes that are currently shown. Changing [VoxelNode.format](VoxelNode.md#i_format) to one with other depths removes all voxels.

## Properties: 


Type                                                                            | Name                                                         | Default           
------------------------------------------------------------------------------- | ------------------------------------------------------------ | ------------------
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [body_enabled](#i_body_enabled)                              | false             
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [build_meshes_when_headless](#i_build_meshes_when_headless)  | false             
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [chunk_size](#i_chunk_size)                                  | 16                
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [collision_layer](#i_collision_layer)                        | 1                 
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [collision_mask](#i_collision_mask)                          | 1                 
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [collision_voxel_mask](#i_collision_voxel_mask)              | 4294967295        
[Material](https://docs.godotengine.org/en/stable/classes/class_material.html)  | [material_override](#i_material_override)                    |                   
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [max_size](#i_max_size)                                      | 256               
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)  | [origin](#i_origin)                                          | Vector3i(0, 0, 0) 
<p></p>

## Methods: 


Return                                                                                        | Signature                                                                                                                                     
--------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                                     | [clear](#i_clear) ( )                                                                                                                         
[RID](https://docs.godotengine.org/en/stable/classes/class_rid.html)                          | [get_body_rid](#i_get_body_rid) ( ) const                                                                                                     
[AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)                        | [get_used_box](#i_get_used_box) ( ) const                                                                                                     
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                          | [get_voxel_count](#i_get_voxel_count) ( ) const                                                                                               
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                        | [is_empty](#i_is_empty) ( ) const                                                                                                             
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                        | [is_meshed](#i_is_meshed) ( ) const                                                                                                           
[Error](https://docs.godotengine.org/en/stable/classes/class_error.html)                      | [load_from_bytes](#i_load_from_bytes) ( [PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html) bytes )  
[void](#)                                                                                     | [remesh_all_blocks](#i_remesh_all_blocks) ( )                                                                                                 
[PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html)  | [save_to_bytes](#i_save_to_bytes) ( ) const                                                                                                   
[void](#)                                                                                     | [teleport](#i_teleport) ( [Transform3D](https://docs.godotengine.org/en/stable/classes/class_transform3d.html) global_transform )             
<p></p>

## Signals: 

### changed( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) box ) 

Emitted at the start of the next process frame after one or several edits, with a box around all of them. It can be larger than what really changed. Edits in a handler of this signal cause another one a frame later. This also works outside of the scene tree, but needs a [SceneTree](https://docs.godotengine.org/en/stable/classes/class_scenetree.html) as main loop.

### emptied( ) 

Emitted after [VoxelVolume.changed](VoxelVolume.md#signals) when the last voxel that is not air was removed. It is not emitted if the volume has been filled again since. Metadata can remain.

### meshed( ) 

Emitted when the meshes and the shapes of the body show the latest voxels, after one or several edits, and after everything had to be meshed again because of another mesher, library, [chunk_size](VoxelVolume.md#i_chunk_size), [collision_voxel_mask](VoxelVolume.md#i_collision_voxel_mask) or body, or [remesh_all_blocks](VoxelVolume.md#i_remesh_all_blocks). It comes at the start of the process frame after the one in which the meshes appear. After edits it always comes after [VoxelVolume.changed](VoxelVolume.md#signals), also if nothing visible changed or there is no mesher. While edits follow each other without a pause, it can take until they stop.

## Property Descriptions

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_body_enabled"></span> **body_enabled** = false

If `true`, the volume has a body for the physics engine, which physics queries return with the volume as `collider`. Its shapes are there once [VoxelVolume.meshed](VoxelVolume.md#signals) is emitted. If `false`, there is no body and no shapes are built. See the description of this class.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_build_meshes_when_headless"></span> **build_meshes_when_headless** = false

If `true`, meshes are also built when Godot runs without a screen, for example on a dedicated server or with `--headless`. Only needed if you use the meshes there, for example with [VoxelNode.convert_to_nodes](VoxelNode.md#i_convert_to_nodes): otherwise it returns a node without meshes, and prints a warning. With a screen, meshes are always built, and this changes nothing.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_chunk_size"></span> **chunk_size** = 16

How many voxels a mesh has on each side, 8 or 16. With 8, less has to be meshed after a small edit, but there are up to 8 times as many meshes to draw and to move. Changing this removes all meshes until the new ones are ready. Shapes of the body remain until then, so that nothing falls through. Shapes are merged within a chunk, so with 8 there are more of them.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_layer"></span> **collision_layer** = 1

The physics layers the body is in, see [CollisionObject3D.collision_layer](https://docs.godotengine.org/en/stable/classes/class_collisionobject3d.html#class-collisionobject3d-property-collision-layer).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_mask"></span> **collision_mask** = 1

The physics layers the body scans, see [CollisionObject3D.collision_mask](https://docs.godotengine.org/en/stable/classes/class_collisionobject3d.html#class-collisionobject3d-property-collision-mask).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_voxel_mask"></span> **collision_voxel_mask** = 4294967295

Only voxels of models that have a bit of this mask in [VoxelBlockyModel.collision_mask](VoxelBlockyModel.md#i_collision_mask) get shapes. This allows to leave out liquids, for example. It doesn't matter with a [VoxelMesherCubes](VoxelMesherCubes.md). This is not a physics layer. Changing it builds all shapes again.

### [Material](https://docs.godotengine.org/en/stable/classes/class_material.html)<span id="i_material_override"></span> **material_override**

Material for all meshes of the volume, instead of those of the models or the mesher.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_size"></span> **max_size** = 256

How large the box of [get_used_box](VoxelVolume.md#i_get_used_box) can be on each side, from 1 to 1024. An edit that would make it larger prints an error and changes nothing, see [VoxelToolVolume](VoxelToolVolume.md). This can't be set to less than what is already used.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_origin"></span> **origin** = Vector3i(0, 0, 0)

A position in voxels that you can use as you like, for example for where the object was in a terrain. It changes nothing in the volume. It is stored with scenes and by [save_to_bytes](VoxelVolume.md#i_save_to_bytes), and [load_from_bytes](VoxelVolume.md#i_load_from_bytes) replaces it.

## Method Descriptions

### [void](#)<span id="i_clear"></span> **clear**( ) 

Removes all voxels and metadata. [origin](VoxelVolume.md#i_origin) stays as it is.

### [RID](https://docs.godotengine.org/en/stable/classes/class_rid.html)<span id="i_get_body_rid"></span> **get_body_rid**( ) 

Returns the body of the volume in [PhysicsServer3D](https://docs.godotengine.org/en/stable/classes/class_physicsserver3d.html), for example to exclude it from queries. It is invalid while [body_enabled](VoxelVolume.md#i_body_enabled) is off, and another one each time it is turned on. Don't move this body or change its shapes yourself.

### [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)<span id="i_get_used_box"></span> **get_used_box**( ) 

Returns the smallest box with all voxels that are not air or have metadata. If there are none, position and size are zero. This is fast, because the result is updated by each edit.

Coordinates above 16 million are rounded, because [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) uses numbers with limited precision.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_voxel_count"></span> **get_voxel_count**( ) 

Returns how many voxels are not air. This is fast, because the result is updated by each edit.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_empty"></span> **is_empty**( ) 

Returns `true` if all voxels are air. There can still be metadata, which [get_used_box](VoxelVolume.md#i_get_used_box) includes.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_meshed"></span> **is_meshed**( ) 

Returns `true` if the meshes and the shapes of the body show the latest voxels and [VoxelVolume.meshed](VoxelVolume.md#signals) was emitted for them. It is `false` from an edit until then, even if the edit changes nothing that is visible or there is no mesher.

### [Error](https://docs.godotengine.org/en/stable/classes/class_error.html)<span id="i_load_from_bytes"></span> **load_from_bytes**( [PackedByteArray](https://docs.godotengine.org/en/stable/classes/class_packedbytearray.html) bytes ) 

Replaces all voxels, metadata and [origin](VoxelVolume.md#i_origin) with those that [save_to_bytes](VoxelVolume.md#i_save_to_bytes) returned. Other properties are not in the data and stay as they are. The signals are the same as after an edit: [VoxelVolume.changed](VoxelVolume.md#signals) has a box around everything that was there before and that is there now.

Returns `OK` if it worked. Otherwise it prints an error, and the volume stays as it was:

- `ERR_FILE_UNRECOGNIZED`: the data is not a volume, or has a version that is not supported.

- `ERR_FILE_CORRUPT`: the data is damaged or not complete. A checksum finds changes that happened by accident.

- `ERR_INVALID_PARAMETER`: [VoxelNode.format](VoxelNode.md#i_format) has other depths than the volume that was saved. Voxels are never converted, so set the same format before loading. The depth of [VoxelBuffer.CHANNEL_DATA5](VoxelBuffer.md#i_CHANNEL_DATA5) doesn't matter.

- `ERR_PARAMETER_RANGE_ERROR`: the saved volume is larger than [max_size](VoxelVolume.md#i_max_size).

- `ERR_UNAUTHORIZED`: metadata has something that [save_to_bytes](VoxelVolume.md#i_save_to_bytes) would refuse. Objects are never created from the data, so it can't run code.

The data can come from somebody else: sizes are checked before memory is reserved for them. Metadata is limited to 16 MiB, but can take about 20 times as much memory once it is loaded, and loading can take several seconds if one block has thousands of entries and some of them are very large. If that matters, limit the size of `bytes` and how often you load.

### [void](#)<span id="i_remesh_all_blocks"></span> **remesh_all_blocks**( ) 

Builds all meshes again, and the shapes of the body. Call this after changing settings of the mesher other than its library. The old meshes remain visible until the new ones are ready. Does nothing without a mesher.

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

### [void](#)<span id="i_teleport"></span> **teleport**( [Transform3D](https://docs.godotengine.org/en/stable/classes/class_transform3d.html) global_transform ) 

Moves the volume without carrying along what stands on it, also in physics frames. The body gets no velocity, and physics interpolation is reset. The volume must be in the scene tree.

_Generated on Jan 02, 2027_
