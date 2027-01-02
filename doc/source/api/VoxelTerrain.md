# VoxelTerrain

Inherits: [VoxelNode](VoxelNode.md)

Voxel volume using constant level of detail.

## Properties: 


Type                                                                            | Name                                                                                 | Default                                                                      
------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------ | -----------------------------------------------------------------------------
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [area_edit_notification_enabled](#i_area_edit_notification_enabled)                  | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [automatic_loading_enabled](#i_automatic_loading_enabled)                            | true                                                                         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [block_enter_notification_enabled](#i_block_enter_notification_enabled)              | false                                                                        
[AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)          | [bounds](#i_bounds)                                                                  | AABB(-536870900, -536870900, -536870900, 1073741800, 1073741800, 1073741800) 
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [collision_layer](#i_collision_layer)                                                | 1                                                                            
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)        | [collision_margin](#i_collision_margin)                                              | 0.04                                                                         
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [collision_mask](#i_collision_mask)                                                  | 1                                                                            
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [colored_light_enabled](#i_colored_light_enabled)                                    | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [debug_draw_enabled](#i_debug_draw_enabled)                                          | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [debug_draw_shadow_occluders](#i_debug_draw_shadow_occluders)                        | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [debug_draw_visual_and_collision_blocks](#i_debug_draw_visual_and_collision_blocks)  | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [debug_draw_volume_bounds](#i_debug_draw_volume_bounds)                              | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [debug_draw_voxel_metadata](#i_debug_draw_voxel_metadata)                            | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [generate_collisions](#i_generate_collisions)                                        | true                                                                         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [light_enabled](#i_light_enabled)                                                    | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [light_surface_heights_enabled](#i_light_surface_heights_enabled)                    | true                                                                         
[Material](https://docs.godotengine.org/en/stable/classes/class_material.html)  | [material_override](#i_material_override)                                            |                                                                              
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [max_view_distance](#i_max_view_distance)                                            | 128                                                                          
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [mesh_block_size](#i_mesh_block_size)                                                | 16                                                                           
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)            | [mesh_visibility_range](#i_mesh_visibility_range)                                    | 0                                                                            
[NodePath](https://docs.godotengine.org/en/stable/classes/class_nodepath.html)  | [occlusion_culling_camera_path](#i_occlusion_culling_camera_path)                    | NodePath("")                                                                 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [occlusion_culling_enabled](#i_occlusion_culling_enabled)                            | false                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [occlusion_culling_keep_shadows](#i_occlusion_culling_keep_shadows)                  | true                                                                         
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [use_gpu_generation](#i_use_gpu_generation)                                          | false                                                                        
<p></p>

## Methods: 


Return                                                                                          | Signature                                                                                                                                                                                                                                                                    
----------------------------------------------------------------------------------------------- | -----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                                       | [_on_area_edited](#i__on_area_edited) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_origin, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_size ) virtual                                       
[void](#)                                                                                       | [_on_data_block_entered](#i__on_data_block_entered) ( [VoxelDataBlockEnterInfo](VoxelDataBlockEnterInfo.md) info ) virtual                                                                                                                                                   
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                  | [data_block_to_voxel](#i_data_block_to_voxel) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_pos ) const                                                                                                                             
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                          | [debug_get_draw_flag](#i_debug_get_draw_flag) ( [DebugDrawFlag](VoxelTerrain.md#enumerations) flag_index ) const                                                                                                                                                             
[void](#)                                                                                       | [debug_set_draw_flag](#i_debug_set_draw_flag) ( [DebugDrawFlag](VoxelTerrain.md#enumerations) flag_index, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled )                                                                                   
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                            | [get_data_block_size](#i_get_data_block_size) ( ) const                                                                                                                                                                                                                      
[Dictionary](https://docs.godotengine.org/en/stable/classes/class_dictionary.html)              | [get_statistics](#i_get_statistics) ( ) const                                                                                                                                                                                                                                
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)  | [get_viewer_network_peer_ids_in_area](#i_get_viewer_network_peer_ids_in_area) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_origin, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_size ) const 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                          | [has_data_block](#i_has_data_block) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_position ) const                                                                                                                                  
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                          | [is_area_meshed](#i_is_area_meshed) ( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) area_in_voxels ) const                                                                                                                                          
[void](#)                                                                                       | [save_block](#i_save_block) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position )                                                                                                                                                      
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                          | [try_set_block_data](#i_try_set_block_data) ( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [VoxelBuffer](VoxelBuffer.md) voxels )                                                                                                
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)                  | [voxel_to_data_block](#i_voxel_to_data_block) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) voxel_pos ) const                                                                                                                               
<p></p>

## Signals: 

### block_light_changed( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position ) 

Emitted when the light of a data block was computed or changed, once per block each time a lighting pass finishes, if [light_enabled](VoxelTerrain.md#i_light_enabled) is on. Signals are emitted over the following frames, within a sixteenth of [VoxelEngine.get_main_thread_time_budget_usec](VoxelEngine.md#i_get_main_thread_time_budget_usec) per frame, and only if something is connected. [param position] is in data block coordinates (multiply by [get_data_block_size](VoxelTerrain.md#i_get_data_block_size) to get voxel coordinates). It is emitted after a block is loaded and lit for the first time, and for every block whose light changed after an edit, including blocks around and below it. A block can be notified several times while blocks around it load, as each lighting pass refines its light. Read the light with [VoxelTool.get_voxel_light](VoxelTool.md#i_get_voxel_light).

### block_loaded( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position ) 

Emitted when a new data block is loaded from stream, or added with [try_set_block_data](VoxelTerrain.md#i_try_set_block_data) (such as blocks a client receives from the server). [try_set_block_data](VoxelTerrain.md#i_try_set_block_data) does not emit it when it replaces the voxels of a loaded block. This can happen before the mesh or collider becomes available.

### block_unloaded( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position ) 

Emitted when a data block is unloaded due to being outside view distance.

Unloads caused by viewers moving are signalled a little at a time under the main-thread time budget, so this can come a few frames after the block left the view distance. A block loaded again before that gets this signal first, then [VoxelTerrain.block_loaded](VoxelTerrain.md#signals).

### mesh_block_entered( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position ) 

Emitted when a mesh block receives its first update since it was added in the range of viewers. This is regardless of the mesh being empty or not. It tracks changes of the same state obtained with [is_area_meshed](VoxelTerrain.md#i_is_area_meshed).

### mesh_block_exited( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position ) 

Emitted when a mesh block that received [VoxelTerrain.mesh_block_entered](VoxelTerrain.md#signals) is no longer needed by any viewer. It is the counterpart of [VoxelTerrain.mesh_block_entered](VoxelTerrain.md#signals).

This is emitted in the same frame as the terrain finds that the last viewer left. From then on, the block is hidden, its collision is disabled, its instances (see [VoxelInstancer](VoxelInstancer.md)) are removed and [is_area_meshed](VoxelTerrain.md#i_is_area_meshed) returns `false`. Its memory is freed a little at a time over the following frames. A block that comes back into view, even before it is freed, gets a new [VoxelTerrain.mesh_block_entered](VoxelTerrain.md#signals) once it is meshed again.

## Enumerations: 

enum **DebugDrawFlag**: 

- <span id="i_DEBUG_DRAW_VOLUME_BOUNDS"></span>**DEBUG_DRAW_VOLUME_BOUNDS** = **0**
- <span id="i_DEBUG_DRAW_VISUAL_AND_COLLISION_BLOCKS"></span>**DEBUG_DRAW_VISUAL_AND_COLLISION_BLOCKS** = **1**
- <span id="i_DEBUG_DRAW_VOXEL_METADATA"></span>**DEBUG_DRAW_VOXEL_METADATA** = **2**
- <span id="i_DEBUG_DRAW_FLAGS_COUNT"></span>**DEBUG_DRAW_FLAGS_COUNT** = **3**


## Property Descriptions

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_area_edit_notification_enabled"></span> **area_edit_notification_enabled** = false

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_automatic_loading_enabled"></span> **automatic_loading_enabled** = true

If turned off, the terrain will no longer automatically load blocks around viewers locally. This may be used in multiplayer scenarios, when the terrain is client-side, because blocks will be sent by the server instead.

If a [VoxelNode.stream](VoxelNode.md#i_stream) is set, edited blocks are still saved to it when they unload, except on multiplayer clients that use a [VoxelTerrainMultiplayerSynchronizer](VoxelTerrainMultiplayerSynchronizer.md): the server owns the blocks, so clients discard them. [save_block](VoxelTerrain.md#i_save_block) and [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) still save the edited blocks a client has loaded, but not those it already unloaded.

The role comes from the multiplayer peer: the terrain is a client once its [MultiplayerPeer](https://docs.godotengine.org/en/stable/classes/class_multiplayerpeer.html) is connected with another ID than 1. It keeps its last role when the peer is closed, loses its connection or is set to `null`: a server still saves its edits, and a client still discards them.

When the terrain becomes a client, blocks edited before are saved if there is a stream. When a client goes offline ([OfflineMultiplayerPeer](https://docs.godotengine.org/en/stable/classes/class_offlinemultiplayerpeer.html)), hosts, or its synchronizer is removed, edits made as client are no longer saved, even on request, but the next ones are. Edits made before the terrain processes this change still count as made by the client. To keep the client's edits, call [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) before the change.

The voxels of the server stay loaded after that, and a new edit saves its whole block. Before playing a local world, reload the terrain by assigning another [VoxelNode.stream](VoxelNode.md#i_stream), or `null` and then the same one.

Edits a client discards are not failed saves for [VoxelSaveCompletionTracker.has_failed](VoxelSaveCompletionTracker.md#i_has_failed). However, a save that failed before the role changed is still reported, and tried again by the next [VoxelNode.save_modified_blocks](VoxelNode.md#i_save_modified_blocks) whatever the new role is, because it was requested before. This ends when the block is saved or another stream is assigned.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_block_enter_notification_enabled"></span> **block_enter_notification_enabled** = false

*(This property has no documentation)*

### [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)<span id="i_bounds"></span> **bounds** = AABB(-536870900, -536870900, -536870900, 1073741800, 1073741800, 1073741800)

Defines the bounds within which the terrain is allowed to have voxels. If an infinite world generator is used, blocks will only generate within this region. Everything outside will be left empty.

If any dimension of the new bounds is larger than 512 and [max_view_distance](VoxelTerrain.md#i_max_view_distance) is larger than 512, then [max_view_distance](VoxelTerrain.md#i_max_view_distance) will be clamped to 512. This measure is to avoid crashing due to a potential huge amount of chunks that would load.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_layer"></span> **collision_layer** = 1

*(This property has no documentation)*

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_collision_margin"></span> **collision_margin** = 0.04

*(This property has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_mask"></span> **collision_mask** = 1

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_colored_light_enabled"></span> **colored_light_enabled** = false

If enabled together with [light_enabled](VoxelTerrain.md#i_light_enabled), block light has a color, given by [VoxelBlockyModel.light_color](VoxelBlockyModel.md#i_light_color). Red, green and blue light spread separately, each like block light without color, so light of different colors mixes.

The light channel then has 16 bits per voxel instead of 8: from the high to the low bits, 4 bits each for sky light, red, green and blue, all from 0 to 15. This takes twice the memory, and lighting takes longer. Read it with [VoxelTool.get_voxel_light](VoxelTool.md#i_get_voxel_light) and [VoxelTool.get_voxel_light_color](VoxelTool.md#i_get_voxel_light_color), which handle both formats.

This can be changed at any time: every loaded block is then lit again, and keeps its previous light, in the previous format, until its turn comes. After colored light was computed once, the light channel stays out of saves, multiplayer messages and pastes for the life of the terrain, even if [light_enabled](VoxelTerrain.md#i_light_enabled) is turned off. [VoxelMesherBlocky](VoxelMesherBlocky.md) writes the colors into meshes if [VoxelMesherBlocky.colored_light_enabled](VoxelMesherBlocky.md#i_colored_light_enabled) is on too, otherwise the strongest of the three as block light. The terrain prints a warning once if only one of the two options is on.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_debug_draw_enabled"></span> **debug_draw_enabled** = false

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_debug_draw_shadow_occluders"></span> **debug_draw_shadow_occluders** = false

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_debug_draw_visual_and_collision_blocks"></span> **debug_draw_visual_and_collision_blocks** = false

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_debug_draw_volume_bounds"></span> **debug_draw_volume_bounds** = false

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_debug_draw_voxel_metadata"></span> **debug_draw_voxel_metadata** = false

*(This property has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_generate_collisions"></span> **generate_collisions** = true

Enables the generation of collision shapes using the classic physics engine. Use this feature if you need realistic or non-trivial collisions or physics.

Note 1: you also need [VoxelViewer](VoxelViewer.md) to request collisions, otherwise they won't generate.

Note 2: If you need simple Minecraft/AABB physics, you can use [VoxelBoxMover](VoxelBoxMover.md) which may perform better in blocky worlds.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_light_enabled"></span> **light_enabled** = false

If enabled, block light and sky light are computed for every loaded block, on voxel threads, and stored in [VoxelBuffer.CHANNEL_DATA5](VoxelBuffer.md#i_CHANNEL_DATA5): sky light in the high 4 bits and block light in the low 4 bits of each voxel, both from 0 to 15. With [colored_light_enabled](VoxelTerrain.md#i_colored_light_enabled), the format is different.

Block light comes from voxels whose model has a [VoxelBlockyModel.light_emission](VoxelBlockyModel.md#i_light_emission). Sky light comes from unloaded space above loaded blocks (the open sky), and goes straight down at full strength through voxels of [VoxelBlockyModel.light_opacity](VoxelBlockyModel.md#i_light_opacity) 0. Both spread to neighbor voxels, losing levels according to [VoxelBlockyModel.light_opacity](VoxelBlockyModel.md#i_light_opacity). Emission and opacity come from the library of the [VoxelMesherBlocky](VoxelMesherBlocky.md) used by the terrain.

A block is lit after it is loaded and before it is meshed. Edits relight only the area they can affect (including blocks below, for sky light), and the blocks whose light changed are meshed again if the mesher shows light (see [VoxelMesherBlocky.light_enabled](VoxelMesherBlocky.md#i_light_enabled)). Voxel metadata does not affect light. Light is not saved: blocks are saved without it and lit again when loaded. For the same reason, the paste methods of the [VoxelToolTerrain](VoxelToolTerrain.md) of this terrain skip the light channel.

Lighting runs as several tasks at once, over columns of blocks far enough apart not to affect each other, nearest to the viewers first. Blocks that were edited usually go before blocks that were loaded, but blocks that had to wait for edits several times go first, so that many edits do not hold them up forever. A block waits for the block above it if that one is still loading or waiting for light, so columns are lit from the top down. Relighting works on copies of the blocks it touches, so it holds no lock while light spreads and main-thread reads of voxels do not wait for it.

An edit is meshed when its light is computed, usually a frame or two later, or after 100 milliseconds if lighting is busy. If the library is baked again, or the mesher replaced, with other emissions, colors or opacities, every loaded block is lit again. [VoxelTerrainMultiplayerSynchronizer](VoxelTerrainMultiplayerSynchronizer.md) does not send light: turn this on for each peer that needs it.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_light_surface_heights_enabled"></span> **light_surface_heights_enabled** = true

If enabled together with [light_enabled](VoxelTerrain.md#i_light_enabled), unloaded space above a voxel that is below the surface of the generated ground does not count as open sky, so caves are dark even when the ground above them is not loaded. This works with generators that give surface heights: [VoxelGeneratorFlat](VoxelGeneratorFlat.md) and those based on [VoxelGeneratorHeightmap](VoxelGeneratorHeightmap.md) if they generate [VoxelBuffer.CHANNEL_TYPE](VoxelBuffer.md#i_CHANNEL_TYPE), and scripts with [VoxelGeneratorScript._get_surface_heights](VoxelGeneratorScript.md#i__get_surface_heights). With other generators, or if disabled, all unloaded space above loaded blocks counts as open sky.

Surface heights are those of the generator. They do not know about edits, streams or [bounds](VoxelTerrain.md#i_bounds). Turn this off if places that should be under the open sky are dark, which happens in these cases:

- The terrain is lower than the ground of the generator, because it comes from a stream or because of large edits. It is dark until the blocks up to the generated surface are loaded, and stays dark if the view distance does not reach them.

- [bounds](VoxelTerrain.md#i_bounds) end below the generated surface, so the blocks above are never loaded.

- An open pit is edited while the blocks at its top are not loaded.

This can be changed at any time: every loaded block is then lit again.

### [Material](https://docs.godotengine.org/en/stable/classes/class_material.html)<span id="i_material_override"></span> **material_override**

*(This property has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_view_distance"></span> **max_view_distance** = 128

Sets the maximum distance this terrain can support. If a [VoxelViewer](VoxelViewer.md) requests more, it will be clamped.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_mesh_block_size"></span> **mesh_block_size** = 16

Sets how many voxels across meshes of the terrain span.

Voxel chunks are stored in cubic chunks of 16x16x16 voxels, and by default meshes of the terrain match that size. But you can set this to 32 so meshes will span 2x2x2 voxel chunks. This is a performance tradeoff. Higher mesh size may speed up rendering, at the cost of slower mesh updates.

Values other than 16 and 32 are not supported.

Note: this setting also affects [VoxelInstancer](VoxelInstancer.md) chunks.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_mesh_visibility_range"></span> **mesh_visibility_range** = 0

Mesh blocks further than this many mesh blocks ([mesh_block_size](VoxelTerrain.md#i_mesh_block_size) voxels each) from the camera are not drawn, so the terrain can load and mesh further than it draws (for example on phones). 0 draws every loaded block.

Blocks beyond the range are hidden by the renderer, not unloaded: they stay in memory, keep their collisions, and reappear as soon as the camera comes closer. The distance is measured from the camera to the center of the block, in the terrain's local units (the terrain's scale is not taken into account), and is applied with [GeometryInstance3D.visibility_range_end](https://docs.godotengine.org/en/stable/classes/class_geometryinstance3d.html#class-geometryinstance3d-property-visibility-range-end) on each block's mesh instance, without fading.

### [NodePath](https://docs.godotengine.org/en/stable/classes/class_nodepath.html)<span id="i_occlusion_culling_camera_path"></span> **occlusion_culling_camera_path** = NodePath("")

The [Camera3D](https://docs.godotengine.org/en/stable/classes/class_camera3d.html) used by [occlusion_culling_enabled](VoxelTerrain.md#i_occlusion_culling_enabled). If empty, the current camera of the terrain's viewport is used. If the path does not lead to a [Camera3D](https://docs.godotengine.org/en/stable/classes/class_camera3d.html), every block is shown.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_occlusion_culling_enabled"></span> **occlusion_culling_enabled** = false

If enabled, mesh blocks the camera cannot see through open space are hidden (for example caves below the ground), without freeing their meshes. This uses the face-to-face connectivity of each mesh block, computed when it is meshed; only [VoxelMesherBlocky](VoxelMesherBlocky.md) computes it (other meshers count every block as open, so nothing is hidden).

A breadth-first search starts from the blocks around the camera and goes from block to block through faces that are connected inside each block, only moving away from the camera along each axis. It goes through places without a mesh block, and through mesh blocks that are not drawn (such as those of viewers that only need collisions), as if they were open, but stays within the box around the areas of all viewers. Blocks it does not reach are hidden. It runs again when the camera enters another mesh block, or when the box around the viewers changes. Mesh blocks that are removed or gain connections are applied right away; blocks that are added or lose connections (which can only hide more blocks) are applied by a new search a little later (at most 0.25 seconds), so that streaming does not search every frame. It runs on the main thread at the end of the terrain's process; its cost is reported by [get_statistics](VoxelTerrain.md#i_get_statistics).

The blocks around the camera include a margin as large as the camera's last movement, so a block the camera moves into is already shown. Blocks farther than [max_view_distance](VoxelTerrain.md#i_max_view_distance) (or [mesh_visibility_range](VoxelTerrain.md#i_mesh_visibility_range), if smaller) from the camera are not hidden. Hiding a block does not change collisions. If there is no camera, if the camera is not inside a loaded mesh block, or in the editor, every block is shown.

The search assumes that everything is seen from one point, the camera's position including [Camera3D.h_offset](https://docs.godotengine.org/en/stable/classes/class_camera3d.html#class-camera3d-property-h-offset) and [Camera3D.v_offset](https://docs.godotengine.org/en/stable/classes/class_camera3d.html#class-camera3d-property-v-offset). This is not true for orthogonal cameras ([Camera3D.PROJECTION_ORTHOGONAL](https://docs.godotengine.org/en/stable/classes/class_camera3d.html#class-camera3d-constant-PROJECTION-ORTHOGONAL)), so nothing is hidden with them.

Culling follows one camera only (see [occlusion_culling_camera_path](VoxelTerrain.md#i_occlusion_culling_camera_path)). Other cameras that render the same world, for example in a split screen, a mirror or a minimap, can see holes where blocks are hidden from that camera.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_occlusion_culling_keep_shadows"></span> **occlusion_culling_keep_shadows** = true

If enabled, mesh blocks hidden by [occlusion_culling_enabled](VoxelTerrain.md#i_occlusion_culling_enabled) still cast shadows (unless [VoxelNode.cast_shadow](VoxelNode.md#i_cast_shadow) is off), because the camera can see the shadow of a block it cannot see. They are then only drawn in shadow maps, so this costs nothing without lights that cast shadows. If disabled, sunlight can leak where a hidden block should cast its shadow, for fewer draw calls.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_use_gpu_generation"></span> **use_gpu_generation** = false

Enables GPU block generation, which can speed it up. This is only valid for generators that support it. Vulkan is required.

## Method Descriptions

### [void](#)<span id="i__on_area_edited"></span> **_on_area_edited**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_origin, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_size ) 

*(This method has no documentation)*

### [void](#)<span id="i__on_data_block_entered"></span> **_on_data_block_entered**( [VoxelDataBlockEnterInfo](VoxelDataBlockEnterInfo.md) info ) 

*(This method has no documentation)*

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_data_block_to_voxel"></span> **data_block_to_voxel**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_pos ) 

Converts data block coordinates into voxel coordinates. Voxel coordinates of a block correspond to its lowest corner.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_debug_get_draw_flag"></span> **debug_get_draw_flag**( [DebugDrawFlag](VoxelTerrain.md#enumerations) flag_index ) 

*(This method has no documentation)*

### [void](#)<span id="i_debug_set_draw_flag"></span> **debug_set_draw_flag**( [DebugDrawFlag](VoxelTerrain.md#enumerations) flag_index, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled ) 

*(This method has no documentation)*

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_data_block_size"></span> **get_data_block_size**( ) 

*(This method has no documentation)*

### [Dictionary](https://docs.godotengine.org/en/stable/classes/class_dictionary.html)<span id="i_get_statistics"></span> **get_statistics**( ) 

Gets debug information about how much time is spent processing the terrain.

The returned dictionary has the following structure:

```
{
	"time_detect_required_blocks": int,
	"time_request_blocks_to_load": int,
	"time_process_load_responses": int,
	"time_request_blocks_to_update": int,
	"time_process_update_responses": int,
	"remaining_main_thread_blocks": int,
	"dropped_block_loads": int,
	"dropped_block_meshs": int,
	"updated_blocks": int,
	"time_occlusion_culling": int,
	"occlusion_culling_cells": int,
	"occlusion_culled_blocks": int,
	"time_process_light": int,
	"light_tasks": int,
	"light_task_usec_total": int,
	"light_task_usec_max": int,
	"light_blocks_lit": int,
	"light_queued_blocks": int,
	"light_unlit_blocks": int,
	"light_tasks_running": int,
	"meshed_blocks": int,
	"unreadable_blocks": int
}
```
`unreadable_blocks` is how many blocks viewers currently need, but the stream failed to read. If it stays above 0, the save is locked for a long time or damaged.

If the stream can't read a block ([VoxelStream.RESULT_ERROR](VoxelStream.md#i_RESULT_ERROR)), for example because another program locks the file, the block stays unloaded. It is not generated, can't be edited and is not saved, so what the stream has is not replaced. The terrain reads it again after 0.5 seconds, and waits longer after each failure, up to 5 seconds. It stops when no viewer needs the block anymore. An error with the number of blocks that can't be read is printed at most every 5 seconds, and only if there are new ones. Streams can print their own error at each attempt.

A damaged block stays unreadable, so it never loads. Everything else keeps loading and saving. Meshes are made from a block and all blocks around it, so there is no new mesh (and no collision) in a cube of 3x3x3 blocks with the damaged one in the middle (or in the nearest 2x2x2 mesh blocks, if [mesh_block_size](VoxelTerrain.md#i_mesh_block_size) is 32). The light of blocks below is computed as if nothing was missing.

`time_occlusion_culling` is the time spent by [occlusion_culling_enabled](VoxelTerrain.md#i_occlusion_culling_enabled) in the last process call, in microseconds, `occlusion_culling_cells` the size of the area it covers, in mesh blocks (with or without a mesh), and `occlusion_culled_blocks` how many mesh blocks with a mesh it hides (counted by this call); `occlusion_culled_shadow_blocks` is how many of those still cast shadows (see [occlusion_culling_keep_shadows](VoxelTerrain.md#i_occlusion_culling_keep_shadows)).

With [light_enabled](VoxelTerrain.md#i_light_enabled): `time_process_light` is the main-thread time of lighting in the last process call (microseconds); `light_tasks`, `light_task_usec_total`, `light_task_usec_max` and `light_blocks_lit` count the finished lighting tasks, their time on voxel threads and the blocks they lit since the terrain started; `light_queued_blocks` is how many blocks and edited boxes wait for a lighting task, `light_unlit_blocks` how many loaded blocks are not lit yet (they are not meshed until they are) and `light_tasks_running` how many lighting tasks are running. `meshed_blocks` is how many mesh blocks have a mesh (counted by this call).

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_viewer_network_peer_ids_in_area"></span> **get_viewer_network_peer_ids_in_area**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_origin, [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) area_size ) 

*(This method has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_has_data_block"></span> **has_data_block**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) block_position ) 

*(This method has no documentation)*

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_area_meshed"></span> **is_area_meshed**( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) area_in_voxels ) 

Returns true if the area has been processed by meshing. It does not mean the area actually contains a mesh.

Returns false if the area has not been processed by meshing (therefore it is unknown whethere there should be a mesh here or not).

When streaming terrain, this can be used to determine if an area has fully "loaded", in case the game relies meshes or mesh colliders.

Also returns false for mesh blocks that no viewer needs anymore, and for mesh blocks whose collision is not available yet because a viewer requiring collisions just came into range. The second case does not emit [VoxelTerrain.mesh_block_exited](VoxelTerrain.md#signals) or [VoxelTerrain.mesh_block_entered](VoxelTerrain.md#signals) if other viewers kept the block loaded.

### [void](#)<span id="i_save_block"></span> **save_block**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position ) 

Forces a specific block to be saved, if it was modified or if its last save failed.

Note 1: this will only have an effect if the stream setup on this terrain supports saving.

Note 2: saving is asynchronous and won't block the game. the save may complete only a short time after you call this method.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_try_set_block_data"></span> **try_set_block_data**( [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html) position, [VoxelBuffer](VoxelBuffer.md) voxels ) 

Sets the voxels of a whole data block, replacing them if the block is already loaded. If the block is loading, that is cancelled.

Returns `false` and does nothing if the block is not in the range of any viewer. Emits [VoxelTerrain.block_loaded](VoxelTerrain.md#signals) if the block was not loaded.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_voxel_to_data_block"></span> **voxel_to_data_block**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) voxel_pos ) 

*(This method has no documentation)*

_Generated on Jan 02, 2027_
