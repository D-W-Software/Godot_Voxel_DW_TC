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

#### Addon

- **If you have another build of the addon in your project:** close the editor, and replace the folder `addons/zylann.voxel` as a whole, so no old files stay.
- **If you export to macOS or iOS:** the addon has no libraries for them. Build them yourself, and add them to `voxel.gdextension`.

#### Saving And Loading

- **If you wait until `VoxelEngine.get_stats()` shows no more streaming tasks, and then flush the stream:** this still works, but is not needed anymore. Call `save_modified_blocks`, wait until `is_complete` of its tracker returns `true`, then check `has_failed`. The tracker now also waits for saves that were pending before the call, and for one flush of the stream, even if nothing was modified.
- **If you check `VoxelSaveCompletionTracker.is_aborted`:** trackers of `save_modified_blocks` now always return `false` there. Check `has_failed` instead.
- **If you show progress with `get_total_tasks`:** it now also counts saves that were waiting already, and the flush. Don't compare it with your own number of blocks.
- **If you save while the world loads:** loading pauses until the saves a tracker waits for are done. Before, saving could wait for as long as blocks were loading. With 2048 modified blocks, loading paused for 0.13 s in total, and for 17 ms at once (medians, Windows, Ryzen 7 5800X, SQLite). There is nothing to change. How long it takes depends on the number of modified blocks.
- **If you wrote a `VoxelStreamScript`:** `_load_voxel_block` must return `RESULT_BLOCK_FOUND` or `RESULT_BLOCK_NOT_FOUND`, unless there was an error. `RESULT_ERROR` has the value 0, as before, so a function that returns 0 or `false` tells of an error. Such a block now stays unloaded and is read again after 0.5 to 5 seconds. Before, it was loaded as an empty block. If the script has no such function, no block is found, and terrains use their generator.
- **If blocks of a save can't be read** (damaged, or locked by another program): they now stay missing, can't be edited and are not saved over. Before, they were loaded empty. Look at `unreadable_blocks` in `get_statistics` of the terrain if you want to tell the player.
- **If you use `VoxelLodTerrain.full_load_mode_enabled`:** if the stream can't read its blocks, the terrain stays empty and can't be edited. Before, it generated blocks that had been saved. To try again, set the stream to `null` and then to the same stream.
- **If you use `VoxelStreamRegionFiles` with unusual settings:** `region_size_po2` can be 1 to 7, `block_size_po2` 1 to 6, and `sector_size` 256 to 65535. Other values, and combinations whose blocks could be too large, are refused with an error. Before, they crashed or wrote files that could not be read. Choose other settings. Large blocks need larger sectors, see the class reference.

#### Box Movement

- **If you use `VoxelBoxMover` with step climbing:** boxes now climb at any speed, also steps under overhangs if they fit. Before, slow boxes stopped at steps. They no longer climb in the air, or when they move at less than about 3 degrees to a wall. Make gravity part of the motion, so that a box in the air is not taken for a walking one. Remove code that helped slow boxes over steps.
- **If you compare positions or motions of `VoxelBoxMover` exactly:** a climb can go up to 0.0015 voxels farther than asked, and other motions can end up to 0.001 earlier. Allow for this difference. It is larger more than 16384 units from the origin.

#### VoxelLodTerrain

- **If you use it with octree streaming (the default) and without a stream:** edits in the last LOD are now lost when viewers leave them, as in the other LODs. This matters most with `lod_count` 1. It also happens if there is no viewer for a single update. To keep edits, use a stream (`VoxelStreamMemory` keeps them in memory) or full load mode.
- **If you make `voxel_bounds` smaller while it runs:** blocks outside are now unloaded. Before, they could stay loaded and visible. Their edits go to the stream, and are lost without one. Use a stream if you need them. In full load mode, only the meshes outside are removed.
- **If you set `voxel_bounds`, and change `lod_count` or `mesh_block_size`:** the bounds you set are now rounded again each time, so they can grow, and shrink again. Before, a new `lod_count` left them as they were. Read `voxel_bounds` after such a change, not before.

#### Instances

- **If you use `VoxelInstancer` with `VoxelMesherBlocky` or `VoxelMesherCubes`:** an edit now removes only multimesh instances that lost their ground. Before, it removed all of them in its box. To remove everything in an area, use `remove_instances_in_sphere`.
- **If you use `VoxelInstanceLibrarySceneItem`:** an edit now removes scenes that lost their ground everywhere, with each of the meshers named above and in smooth terrains. Before, this only worked in smooth terrains, near the origin of the terrain. It includes scenes that a script moved into the air. Place scenes that need no ground yourself, not with the instancer.
- **If an edit is made in a terrain with `mesh_block_size` 32:** the instances of the whole mesh block are now saved, not only those of the edited part. If you change the generator of an item later, these blocks keep the old instances. Items that you add with a new ID are still generated there.
- **If you add items to the library while the game runs, or change their `lod_index`:** their saved instances are now loaded, so they appear some frames later. An item with the ID of a removed one gets the saved instances of that one. Use new IDs for new items, and call `save_modified_blocks` before you remove an item.
- **If a server without a renderer (`--headless`) edited and saved a world with multimesh instances:** they were saved at the origin of their block. New saves are right, but this is not repaired in old ones. `remove_instances_in_sphere` can remove these instances.
- **If the database can't be opened at all:** no instances appear, not even generated ones. Before, generated ones did. Check the path and its folder.
- **If a block has more than 255 items, or more than 65535 instances of one item:** saving it now fails with an error. Before, the block could not be read anymore. Use fewer, or smaller blocks.

#### Generators

- **If a `VoxelGeneratorGraph` has a `Powi` node, or `^` in an `Expression` node, with a constant power of 3 or more:** it now gives the right result, so the terrain changes. Before, `x^3` gave `x^4`. Saved blocks keep their voxels, so there can be steps beside them. To keep the old terrain, set the power to what was calculated: 4 instead of 3, 8 instead of 4, 16 instead of 5.

#### Editing Tools

- **If you erase blocky voxels with `VoxelTool` in `MODE_REMOVE`:** every shape now writes `eraser_value`, 0 (air) by default. Before, spheres, hemispheres, paths and meshes wrote `value` instead, and so did boxes in a `VoxelLodTerrain`. If you set `value` to what should be left after erasing, set `eraser_value` to it, or use `MODE_SET`.
- **If you use `VoxelTool.paste_masked_writable_list` with metadata or with several channels:** they are now replaced together with the voxels. Before, they often stayed as they were, for example if only air could be replaced. Remove code that set the metadata again after a paste.

#### Blocky Libraries

- **If a library has 256 different fluids:** the last one now gives an error. Before, it was invisible without an error. Use 255 or fewer.

### New Options

- **Copy a database while it is used:** `VoxelStreamSQLite.copy_database` writes a copy into another file, for example as a backup, and returns a tracker. To have all edits in it, save first, as the class reference shows. It took about 0.3 s for 100 MB on an NVMe SSD, and 1.9 to 4.7 s in one run on the same computer. Loading and saving wait meanwhile, but frames go on.
- **Know what a box touched:** `VoxelBoxMover.move_box` fills a `VoxelBoxMoveResult`: ground and its voxel, blocked sides, climbed height, and if all voxels were loaded. It took 2 to 6% longer than `get_motion`.
- **Move many boxes:** `VoxelBoxMover.move_boxes` moves them in one call and fills a `VoxelBoxMoveBatch`. 200 boxes took 19% less time than with `get_motion` in a loop.
- **Step onto edges while falling:** `VoxelBoxMover.set_falling_step_climbing_enabled`, off by default.
- **Path search:** the new node `VoxelPathfinder` finds ways through a `VoxelTerrain` with `VoxelMesherBlocky` or `VoxelMesherCubes`, for agents of different sizes. `find_path` returns a result at once, `request_path` searches in threads and answers with the signal `path_completed`. `VoxelPathAgent` describes the agent, `VoxelPathTable` what each voxel means, and `VoxelPathResult` has the way. `VoxelLodTerrain` is not supported. See `doc/source/navigation.md` and the demo in `project/examples/path_search/`. `VoxelAStarGrid3D` stays as it is.
- **What path search costs:** one search took 0.8 to 2.2 ms in a world of 48 x 24 x 48 voxels, for agents 1 and 2 voxels wide. With 50 requests in one frame, the main thread needed at most 0.2 ms in any frame, and all were answered after about 0.12 s. (Medians, except for the 0.2 ms. Windows, Ryzen 7 5800X, Godot 4.7.2, release build, without rendering.)
- **Find the top voxel of each column:** `VoxelToolTerrain.get_top_voxels` gives the height and the value of the highest matching voxel in each column of an area, for example for maps, weather, or placing things on the ground. It tells when a voxel that is not loaded was in the way, and never calls the generator. For ground or everything solid in 64 x 64 columns of 256 voxels, it took 0.1 to 0.2 ms, 11 to 20 times less than the fastest script we found. For many rare values it was only 2 to 5 times faster. (Medians, Windows, Ryzen 7 5800X, Godot 4.7.2, release build.)
- **Blocks that can't be read:** `get_statistics` of both terrains has `unreadable_blocks`.

### Other Fixes

#### Saving

- Voxels of a `VoxelLodTerrain` and instances that could not be saved are saved again by the next `save_modified_blocks`. Before, this needed another edit.
- `VoxelStreamRegionFiles` tells when a block could not be written, for example because the disk is full. It does not replace files that can't be opened. Saving took about 6 to 8 microseconds longer per block. If overwriting a block fails, its previous version can be lost, so save again before quitting.
- `VoxelStreamRegionFiles.convert_files` works, also for smaller blocks. Before, the blocks were not saved in the new files, whatever the settings were, and only the backup of the old files had them. It also keeps the metadata of voxels when the size of blocks changes, and leaves out blocks it can't read, with an error.
- A `VoxelLodTerrain` keeps edits that are not saved yet when it restarts with the same stream.
- The GDExtension build loads metadata with vectors that was saved by a build with the other floating-point precision. Before, it gave an error.
- Errors while opening a database no longer add a second row of settings to it, after which it could not be opened.

#### Terrain

- `VoxelLodTerrain`: `lod_count`, `mesh_block_size` and `voxel_bounds` can change while it runs. A new `lod_count` still loads all blocks again, and edits that were not saved are lost. All LODs load inside the bounds, also if these are not around the origin. Blocks left behind by viewers are unloaded.
- `VoxelLodTerrain` with octree streaming shows edits made while meshes load, and saved voxels at borders of meshes. Changing the mesher or updating meshes while blocks load no longer hides saved edits.
- `VoxelLodTerrain` with `threaded_update_enabled`: settings can change while an update waits, and blocks that arrive during one are neither kept forever nor unloaded too early.
- `VoxelTerrain` updates meshes, collision, light and instances at the edge when its bounds change, and shows mesh blocks of 32 voxels that start outside the bounds.
- The area nearest to each viewer is lit first.

#### Smooth Voxels

- Edits of smooth voxels with `strength` 1 always give the same result. Before, it depended a little on the previous voxels.
- `VoxelModifierMesh` no longer crashes with GPU generation, and is at the right place there.

#### Instances

- Removed instances no longer come back at LOD 1 and above, with `mesh_block_size` 32, or after the generator of their item changed.
- Saved instances are no longer replaced if an edit happens while they load, or where they are not loaded.
- Saved instances are kept if the stream can't read them for some time.
- `VoxelStreamMemory` gives back the instances it saved.

#### Other

- `VoxelBoxMover` is faster: 1.4 to 1.7 times for a box of 0.6 x 1.8 x 0.6, and about 6.7 times for one of 3 x 3 x 3, when reading voxels changed. Later changes took back a few percent.
- `VoxelAStarGrid3D` no longer reads the same voxels again and again in a search. Paths are the same.
- Baking a `VoxelBlockyLibrary` again no longer keeps properties of models that were removed or replaced, and fluids have the right height after their highest level was removed.
- Waiting for all tasks no longer ends while one still runs.

## v0.2.0

What changes since v0.1.0. What is in "New Options" changes nothing until you use it.

### What Projects Must Change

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
- **If you have C++ code that compares buffers with `VoxelBuffer::equals`** (scripts don't have it): it now returns `false` if voxel metadata has different values at the same positions. Before, such buffers counted as equal. Check code that relies on the result.
- **If you turn or mirror buffers that are not cubes** (`VoxelBuffer.rotate_90` and `mirror`): the size, the voxels and the positions of metadata are right now. Remove code that corrected them. Some models in `.vox` files that are turned around all three axes are imported differently too, so look at them again.

#### Raycasts

- **If you use `VoxelTool.raycast` on a scaled terrain:** `VoxelRaycastResult.distance` is now in world units, and `normal` has length 1. Remove code that converted them.
- **If you use it with `VoxelMesherBlocky`:** the nearest collision box of a model is hit, and `distance` is measured to that box. Before, it was the first box in the list. If a model has several boxes, check what depends on their order.
- **If you use it with `VoxelMesherCubes`:** `normal` now points away from the surface. Before, it pointed into the voxel. Remove code that turned it round.

#### Signals And Callbacks

- **If you use `VoxelTerrain.try_set_block_data`:** it now emits `block_loaded` if the block was not loaded before. If a `block_unloaded` of that block was still waiting, it is emitted first. If you prepare such blocks yourself after the call, and also in a handler of `block_loaded`, remove one of both.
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
- **Connected textures:** blocks such as glass can be drawn without borders between them. Give their models the same `VoxelBlockyModel.connect_group` (0 is none), and tell with `connect_uv_offsets` how far the joined tiles are from the regular one. Only sides that are a single quad over the whole face can connect, with UVs along its axes. If a side has several surfaces, this must be true for each. Fluids never connect.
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

- Invalid sides in `VoxelBlockyModelCube.set_tile` and invalid depths in `VoxelFormat.set_channel_depth` give an error instead of a crash. `VoxelBuffer.create_3d_texture_from_sdf_zxy` returns `null` for formats it does not support, instead of a texture without images.
- Huge, infinite or invalid positions and areas no longer cause endless loops or undefined results. Rays stop at the bounds of the terrain, and after about 10 million units.
- `VoxelGeneratorMultipassCB.debug_generate_test_column` no longer crashes with the largest number of passes.
- `VoxelInstanceGenerator` no longer takes other data in `CUSTOM1` for texture indices.
- `VoxelMesher.build_mesh` no longer prints an error for tall buffers with `VoxelMesherBlocky`.
- In the GDExtension, threads sometimes did not start, and the program hung when it was closed. Tasks could also wait without a thread.
