# Release Notes

What changes for projects that use this fork, for each version. `doc/source/changelog.md` is the changelog of upstream.
The part of a version is added to the text of its release (see "Releases" in `FORK.md`), so each part needs this format:

- A heading with only the version, like `## v1.2.3`. No other headings of this level.
- In it, exactly one heading `### What Projects Must Change` with text below it: what can break a project, who is
  affected, how it was, how it is now, and what to do. If there is nothing, say so.
- Other headings (`###`) as needed, for example for new options and fixes.
- One line for each paragraph and each entry, however long: GitHub shows every line break in the text of a release.

## v0.2.1

This release has a finished addon to download: `voxel-tools-dw-0.2.1.zip`, to be unpacked in the root of a project. The file that ends in `.sha256` is its checksum. The addon has libraries for Windows (x86_64), Linux (x86_64, arm64) and Android (arm64, x86_64).

### What Projects Must Change

This list is not complete yet.

- **If you have another build of the addon in your project:** close the editor, and replace the folder `addons/zylann.voxel` as a whole, so no old files stay.
- **If you export to macOS or iOS:** the addon has no libraries for them. Build them yourself, and add them to `voxel.gdextension`.

## v0.2.0

What changes since v0.1.0. Everything in "New Options" is off until you turn it on.

### What Projects Must Change

This list is not complete yet.

#### Addon And Export

- **If you use the GDExtension with Godot 4.5 or older:** update to Godot 4.6 or newer. `voxel.gdextension-release` named 4.4.1 as the oldest version, but the extension does not load in anything older than 4.6.
- **If you build the addon yourself and export to Android (arm64):** debug exports now load the library of the target `template_debug`. Before, they loaded the one of the editor. Build this target too, and use the new `voxel.gdextension-release`.

#### Saving

- **If you change the stream of a terrain while it runs:** call `save_modified_blocks` first and wait for its tracker. Voxels and instances that are not saved are lost when another stream is assigned. Before, unsaved instances could end up in the new stream.
- **If you change `VoxelStreamSQLite.database_path` to open another world:** assign a new `VoxelStreamSQLite` to the terrain instead. Blocks that can't be written to the previous database before the path changes are dropped with an error, and the terrain can keep others for the new path.
- **If you use `VoxelStreamSQLite` without a path:** saving now prints an error for each block. Before, it did nothing without a message. Set `database_path` before anything is saved, or use no stream.
- **If you turn off `VoxelTerrain.automatic_loading_enabled` and have a stream:** edited blocks are now saved when they unload. Before, they stayed in memory and were not saved. If you don't want to save them, use no stream.
- **If you use `VoxelTerrainMultiplayerSynchronizer` and a client edits its own terrain:** the client now discards its edited blocks when they unload, because the server owns them. Make edits on the server. To keep those of a client, call `save_modified_blocks` while they are loaded. Before the same terrain is used for a local world, assign its stream again (`null`, then the stream).

#### Buffers And Metadata

- **If you set block metadata of a `VoxelBuffer` and then call `create`, `clear`, `VoxelFormat.configure_buffer` or `VoxelTool.copy` on it:** set the metadata afterwards. These calls now clear it in the buffer they write to. Before, metadata of the previous content stayed.
- **If you compare buffers with `VoxelBuffer.equals`:** it now returns `false` if voxel metadata has different values at the same positions. Before, such buffers counted as equal. Check code that relies on the result.
- **If you turn or mirror buffers that are not cubes** (`VoxelBuffer.rotate_90` and `mirror`): the size, the voxels and the positions of metadata are right now. Remove code that corrected them. Some models in `.vox` files that are turned around all three axes are imported differently too, so look at them again.

#### Raycasts

- **If you use `VoxelTool.raycast` on a scaled terrain:** `VoxelRaycastResult.distance` is now in world units, and `normal` has length 1. Remove code that converted them.
- **If you use it with `VoxelMesherBlocky`:** the nearest collision box of a model is hit, and `distance` is measured to that box. Before, it was the first box in the list. If a model has several boxes, check what depends on their order.
- **If you use it with `VoxelMesherCubes`:** `normal` now points away from the surface. Before, it pointed into the voxel. Remove code that turned it round.

#### Signals And Callbacks

- **If you use `VoxelTerrain.try_set_block_data`:** it now emits `block_loaded` if the block was not loaded before. If you prepare such blocks yourself after the call, and also in a handler of `block_loaded`, remove one of both.
- **If you count blocks with `block_loaded` and `block_unloaded`:** when a block comes back before its `block_unloaded` was emitted, that signal now comes first. Remove code that corrected the order.
- **If you wait for `block_light_changed` after an edit:** it is not emitted if the light is the same as before. Don't wait for it. Read the light with `VoxelTool.get_voxel_light` instead.
- **If instances run a script when they are removed** (for example `VoxelInstanceLibraryMultiMeshItem._on_instance_removed`): it now runs after all instances of the operation are gone. Before, it ran in between. Don't look for the other removed instances in it. It may now edit the terrain and remove more instances.

#### Look Of Blocks And Light

- **If you use `VoxelTerrain.light_enabled` with a generator that makes blocky ground** (`VoxelGeneratorFlat`, or one based on `VoxelGeneratorHeightmap`, with `channel` set to `CHANNEL_TYPE`): caves are now dark also when the ground above them is not loaded. Before, they got sky light until it was loaded. Places that are lower than the generated ground, for example because of large edits, can be too dark. Turn off `VoxelTerrain.light_surface_heights_enabled` if you see that. It is on by default.
- **If you paste light into a terrain that computes light:** `VoxelTool.paste` and the other paste functions now skip the channel `CHANNEL_DATA5` there. Set the light with `VoxelBlockyModel.light_emission` instead.
- **If you use mesh models without tangents and a normal map:** tangents are now made from the UVs, so normal maps look different. Remove shader code that made up for wrong tangents. If you join or transform surfaces with `SurfaceTool.append_from`, generate tangents in the mesh itself.

#### Noise

- **If you call `ZN_SpotNoise.get_spot_positions_in_area_2d` or `get_spot_positions_in_area_3d` with very large areas:** areas that touch more than 4,194,304 cells now give an error and an empty array. Split them into smaller ones.

### New Options

- **Know if saving worked:** `VoxelSaveCompletionTracker.has_failed` tells if something could not be saved. `VoxelStream.try_flush` does the same as `flush` and returns `false` if something could not be written. The class reference of `VoxelSaveCompletionTracker` shows how to save before quitting. `VoxelStreamScript` can't report errors of saving.
- **Connected textures:** blocks such as glass can be drawn without borders between them. Give their models the same `VoxelBlockyModel.connect_group` (0 is none), and the positions of the joined tiles in `connect_uv_offsets`. Only sides that are a single quad over the whole face can connect, with UVs along its axes. If a side has several surfaces, this must be true for each. Fluids never connect.
- **What connected textures cost:** meshing 16x16x16 blocks of flat ground with a group took 1.17 to 1.26 times as long as without, with 18% more vertices. In the worst case, where each side needs its own corners, it took 3.4 to 4.9 times as long, with 4 times the vertices. Blocks without a group were as fast as before. (Windows, Ryzen 7 5800X, Godot 4.7.2, with an earlier version of the code.)
- **Block data for shaders:** `VoxelMesherBlocky.shader_data_enabled` writes `VoxelBlockyModel.shader_data` (a number from 0 to 65535 of your choice), ambient occlusion and light emission to `CUSTOM1`, and the way to the center of the voxel to `CUSTOM2`. So one material can draw many kinds of blocks. It adds 8 bytes per vertex. With `VoxelMesherBlocky.occlusion_in_color` off, vertex colors are not darkened by ambient occlusion (on by default).
- **Limit of block data for shaders:** the Compatibility renderer of Godot 4.7 and older gives shaders only the first of the four values. Use Forward+ or Mobile there. Godot 4.8 fixes this.
- **Example shaders for blocks:** a page of the manual (`doc/source/blocky_shaders.md`) and a demo (`project/demos/block_shaders/`) show light, wind, glowing and shiny blocks, and water.
- **Colored light:** `VoxelTerrain.colored_light_enabled` gives block light the color of `VoxelBlockyModel.light_color`. Scripts read it with `VoxelTool.get_voxel_light_color`. The light takes twice the memory. Lighting took 0.66 ms per block instead of 0.39 ms (448 generated blocks of 16x16x16 with lamps). Meshes only get the level of the strongest color for now.

### Other Fixes

#### Saving And Loading

- `VoxelTerrain` keeps voxels in memory if they could not be saved, and the next `save_modified_blocks` or `save_block` saves them again. Before, this only happened after another edit.
- The newest edit is kept if a block is saved twice, or loads again before its save is done. `VoxelInstancer` and `VoxelLodTerrain` also keep what is not saved yet.
- `VoxelStreamSQLite` keeps blocks in memory until they are written, and tries again at the next flush. They were lost if a flush failed.
- Saving only the voxels of a block in a `VoxelStreamSQLite` no longer removes its saved instances.
- Output of the generator (`VoxelStream.save_generator_output`) no longer replaces an edit.
- Blocks saved in the older formats 2 and 3 load again.
- Metadata that can't be read, and voxel data of the wrong size, give an error. What was read before the error is kept for metadata.

#### Terrain

- Blocks no longer stay missing or without a mesh after their task was dropped because it was too far from viewers.
- Edits no longer disappear when an older mesh is finished last.
- `VoxelLodTerrain` no longer crashes if its stream, generator or another main setting changes in the same frame as an edit. In full load mode, it shows all saved blocks after such a change.
- `VoxelTerrain.occlusion_culling_enabled` no longer hides blocks the camera can see behind places without blocks, and searches only the area around viewers.
- Edits get their light before blocks that are only loading, and blocks beside an area that is edited all the time get light too. Edits that don't change light no longer cause meshing because of it.
- Multiplayer clients get each block as it is when it is sent. Before, edits made shortly before could be missing. Sending to viewers that were just removed no longer crashes.

#### Other

- Invalid arguments of `VoxelBlockyModelCube.set_tile`, `VoxelFormat.set_channel_depth`, `VoxelBuffer.create_3d_texture_from_sdf_zxy` and others give an error instead of a crash.
- Huge, infinite or invalid positions and areas no longer cause endless loops or undefined results. Rays stop at the bounds of the terrain, and after about 10 million units.
- `VoxelGeneratorMultipassCB.debug_generate_test_column` no longer crashes with the largest number of passes.
- `VoxelInstanceGenerator` no longer takes other data in `CUSTOM1` for texture indices.
- `VoxelMesher.build_mesh` no longer prints an error for tall buffers with `VoxelMesherBlocky`.
- In the GDExtension, threads sometimes did not start, and the program hung when it was closed. Tasks could also wait without a thread.
