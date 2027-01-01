Uploading voxel light to a texture
====================================

Measured comparison of ways to keep a texture with the voxel light around the camera up to date, so that any shader can read it. It decides how the feature gets built; the feature itself does not exist yet.

The benchmark is `project/tests/light_texture_bench.gd`. It uses synthetic light in blocks of 16x16x16 voxels.

Recommendation
----------------

- **Way**: one 3D texture made with the main `RenderingDevice`. Each frame, the changed blocks go into one storage buffer, and one compute dispatch writes them into the texture (`rd_compute` below). Only this way has a cost that depends neither on the size of the area nor on the graphics API.
- **Format**: `R8G8B8A8_UNORM`, 4 bytes per voxel: sky light, block light, "light can pass" (1, or 0 if the voxel blocks light) and "loaded" (1, or 0 if there is no information). See [Format](#format) for colored light.
- **Size**: a power of two on each axis, at most 256. 128x128x128 (8 MiB) is a good default, 256x128x256 takes 32 MiB.
- **Scrolling**: the texture wraps around. Voxel `p` is always stored at `p mod size`, so moving uploads only the blocks that enter the area. See [Scrolling](#scrolling).
- **Limit**: upload 16 blocks per frame, nearest first (256 KiB per frame). At 40 m/s, 128x128x128 needs 160 blocks per second and 256x128x256 needs 320, of 960 possible at 60 frames per second. Filling them completely, for example after teleporting, takes 32 and 128 frames. Clearing places is not part of this limit, see [Scrolling](#scrolling).
- **Renderers**: Forward+ and Mobile, each run with Vulkan and Direct3D 12, and Forward+ with Vulkan also with a separate rendering thread. Compatibility has no `RenderingDevice`. If it has to be supported, use a `Texture2DArray` with one layer per column of blocks there (`layer_columns`), hidden behind the same shader function, or an atlas (`atlas_blit`) if larger areas are needed.

Ways compared
---------------

| Name | What it does | Unit of upload | Compatibility |
|---|---|---|---|
| `full_3d` | `RenderingServer.texture_3d_update` | whole texture | yes |
| `column_3d` | a small 3D texture for each column of blocks, `texture_3d_update` | column | yes |
| `layer_planes` | `Texture2DArray`, one layer per plane of voxels, `texture_2d_update` | plane of the whole area | yes |
| `layer_blocks` | `Texture2DArray`, one layer per block | block | yes |
| `layer_columns` | `Texture2DArray`, one layer per column of blocks | column | yes |
| `atlas_blit` | a drawable 2D texture with a tile per block, `texture_2d_update` of small textures, then `texture_drawable_blit_rect` (Godot 4.7) | block | yes |
| `rd_full` | `RenderingDevice.texture_update` | whole texture | no |
| `rd_copy` | `texture_update` of 16x16x16 textures, then `texture_copy` into the large one | block | no |
| `rd_compute` | `buffer_update`, then one compute dispatch | block | no |

A 2D atlas that is not a drawable texture was not measured: `texture_2d_update` replaces a whole image, so it has the cost of `full_3d`.

Results
---------

Ryzen 7 5800X, Radeon RX 9060 XT, Godot 4.7.2, Windows, RGBA8, 3 runs of 240 frames. Times are microseconds per frame that uploads: the median of the medians of the runs, with the lowest and highest in parentheses. **Other programs were compiling during most of the measurements (0 to 4 compiler processes)**, so some CPU times are higher than on an idle computer. CPU times differ by up to about half between processes, GPU times much less. The order of the ways is the same in all runs where it matters here.

- *Fly*: 40 m/s at 60 frames per second along X, at most 16 blocks per frame.
- *Edit*: the light of 3x3x3 blocks changes in one frame.
- *Stand*: nothing changes, so nothing is uploaded and every way costs nothing.

- *Main thread* is the time of the upload calls. Preparing the data is not included, because the benchmark does it in script.
- *Drawing* is the rest of the CPU cost. `RenderingDevice` only records commands when it is called, and submits them while the frame is drawn, which the time of the calls misses. The value is the median time from `frame_pre_draw` to `frame_post_draw` in frames with an edit, minus that of standing. It is an upper bound, because it may include waiting for the GPU, and it is only exact to some tens of microseconds, in some runs only to about 150: the time of standing alone varies that much.

### Forward+, Vulkan, 128x96x128

| Way | Fly: main thread | Fly: GPU | Fly: KiB | Edit: main thread | Edit: drawing | Edit: GPU | Edit: KiB |
|---|---|---|---|---|---|---|---|
| `full_3d` | 1813 (1774-1935) | 275 (273-276) | 6144 | 1730 (1608-1825) | 745 | 270 (270-276) | 6144 |
| `column_3d` | 61 (61-71) | 15 (15-20) | 320 | 154 (135-173) | 370 | 39 (39-39) | 864 |
| `layer_planes` | 274 (244-276) | 187 (187-191) | 2560 | 253 (212-274) | 324 | 187 (186-187) | 2304 |
| `layer_blocks` | 59 (57-67) | 43 (43-43) | 256 | 97 (63-97) | 170 | 72 (71-72) | 432 |
| `layer_columns` | 33 (32-35) | 18 (18-18) | 320 | 100 (81-109) | 271 | 52 (52-52) | 864 |
| `atlas_blit` | 117 (101-140) | 46 (46-47) | 256 | 134 (130-171) | 111 | 74 (74-74) | 432 |
| `rd_full` | 646 (644-652) | 273 (273-278) | 6144 | 636 (635-656) | 902 | 272 (272-273) | 6144 |
| `rd_copy` | 54 (52-60) | 50 (50-51) | 256 | 97 (97-101) | 588 | 85 (85-85) | 432 |
| `rd_compute` | 21 (18-21) | 14 (14-14) | 257 | 40 (36-43) | 9 | 21 (21-21) | 433 |

### Forward+, Vulkan, 256x128x256

| Way | Fly: main thread | Fly: GPU | Fly: KiB | Edit: main thread | Edit: drawing | Edit: GPU | Edit: KiB |
|---|---|---|---|---|---|---|---|
| `full_3d` | 10454 (9978-10978) | 1639 (1630-1647) | 32768 | 10606 (10516-12001) | 1781 | 1600 (1596-1634) | 32768 |
| `column_3d` | 33 (33-33) | 13 (13-16) | 256 | 148 (148-151) | 217 | 49 (49-58) | 1152 |
| `layer_planes` | 525 (510-550) | 215 (215-235) | 4096 | 856 (790-899) | 329 | 324 (322-324) | 6144 |
| `layer_blocks` | 38 (35-42) | 53 (53-53) | 256 | 57 (56-57) | 78 | 88 (88-88) | 432 |
| `layer_columns` | 20 (20-20) | 14 (14-14) | 256 | 92 (89-106) | 258 | 64 (64-64) | 1152 |
| `atlas_blit` | 106 (91-119) | 46 (46-46) | 256 | 169 (151-195) | 218 | 75 (75-76) | 432 |
| `rd_full` | 5302 (4065-5733) | 1712 (1691-1769) | 32768 | 5192 (5184-5823) | 2863 | 1684 (1675-1745) | 32768 |
| `rd_copy` | 61 (60-61) | 51 (50-51) | 256 | 108 (107-108) | 694 | 86 (85-86) | 432 |
| `rd_compute` | 21 (21-22) | 14 (14-14) | 257 | 34 (34-36) | 4 | 21 (21-21) | 433 |

With RG8, uploads are half as large. `full_3d` then takes about half the time, and an edit with `rd_compute` takes 20 to 25 µs on the main thread and 13 µs on the GPU.

The GPU time of `rd_copy` for the same edit varies between about 64 and 139 µs, also within one process. It does not depend on the area. The cause is not known.

### Other renderers and drivers

Edit in 256x128x256 (128x96x128 is alike, except for `full_3d`), main thread / drawing / GPU:

| | `full_3d` | `layer_columns` | `atlas_blit` | `rd_copy` | `rd_compute` |
|---|---|---|---|---|---|
| Forward+, Vulkan | 10606 / 1781 / 1600 | 92 / 258 / 64 | 169 / 218 / 75 | 108 / 694 / 86 | 34 / 4 / 21 |
| Mobile, Vulkan | 12447 / 2714 / 1615 | 159 / 442 / 65 | 136 / 117 / 75 | 100 / 529 / 139 | 34 / 12 / 23 |
| Forward+, Direct3D 12 | 13431 / 6364 / 4470 | 148 / 852 / 607 | 198 / 402 / 240 | 90 / 1103 / 691 | 39 / 41 / 22 |
| Mobile, Direct3D 12 | 13057 / 6261 / 4507 | 153 / 823 / 606 | 174 / 343 / 239 | 96 / 1347 / 691 | 39 / 48 / 22 |
| Forward+, Vulkan, separate rendering thread | 27 / - / 1622 | 8 / - / 66 | 38 / - / 75 | 1 / - / 139 | 1 / - / 21 |
| Compatibility, OpenGL | 4373 / - / - | 139 / - / - | 158 / - / - | not available | not available |

- With a separate rendering thread, the upload and drawing move to that thread, where drawing cannot be measured this way.
- In Direct3D 12, copies into textures are several times slower on the GPU, which leaves `rd_compute` far ahead.
- "Mobile" is the Mobile renderer on the same desktop GPU. No phone was measured.
- GPU time comes from `RenderingDevice.capture_timestamp` right before and after the upload. Compatibility has no such timestamps, and its time for drawing was even lower with uploads than without, so neither can be given.
- All of this was run with Godot 4.7.2. The functions used, except those of drawable textures, were compared in the source of 4.8 and do not differ in what matters here, but nothing was run with 4.8.

### Reading the texture

GPU time in µs for smooth light at each pixel of a 1920x1080 image, in Forward+ (Compatibility in parentheses):

| Texture | 128x96x128 | 256x128x256 |
|---|---|---|
| No texture | 26 (54) | 26 (54) |
| 3D, one filtered sample | 28 (59) | 28 (59 to 93) |
| 3D, 8 fetches | 119 (135) | 51 (68) |
| `layer_columns`, 8 fetches | 159 (174) | 88 (103) |
| `layer_blocks`, 8 fetches | 170 (186) | 98 (114) |
| `atlas_blit`, 8 fetches | 188 (205) | 117 (135) |

- Arrays and atlases cannot be filtered between voxels that are not next to each other in a layer, so they need 8 fetches. With a 3D texture, the sampler filters and wraps around for nearly nothing.
- Sizes that are not powers of two (96 here) make fetches slower: they need a modulo instead of a bit mask.

Why the others were not chosen
--------------------------------

- `full_3d`, `rd_full`: every change uploads everything. `texture_3d_update` also converts, joins and copies all images on the CPU before it calls `RenderingDevice.texture_update`, which has no offset or region either.
- `column_3d`: uploads are cheap, but a material can only read the columns it was given. Every column needs its own material, and smooth light at the borders needs the neighbor columns or padding.
- `layer_planes`: an edit replaces whole planes of the area, and so does moving.
- `layer_blocks`: needs 384 or 2048 layers for these areas. Vulkan and OpenGL ES 3.0 only guarantee 256.
- `layer_columns`: the best way without `RenderingDevice`, but it sends whole columns and is slower to read. It fits what OpenGL ES 3.0 guarantees up to 256x128x256: 256 layers of 16x2048.
- `atlas_blit`: sends only the changed blocks and is not limited by layers, so it is an alternative for Compatibility. It needs Godot 4.7 and a draw call per block, is the slowest to read, and drawable textures have no RG8 format.
- `rd_copy`: works, and needs no shader. But it needs one small texture per block, because `texture_update` always replaces a whole texture, the copies wait for each other on the GPU, and submitting them costs the CPU much more than the calls show.

Format
--------

RGBA8 is recommended over RG8, although RG8 halves memory and upload:

- Storage images in `rgba8` are always supported by Vulkan, those in `rg8` are optional.
- Godot shows an `R8G8_UNORM` texture made with `RenderingDevice` to materials as luminance and alpha: the second channel is in `.a`, not in `.g`. A texture made with `Image.FORMAT_RG8` has it in `.g`.
- There is room for the "light can pass" channel, which allows cheap smooth light with a single filtered sample: store 0 as light and as "light can pass" in voxels that block light, sample with linear filtering, and divide the light by the third channel. This is the average of the voxels that light can pass, so light does not leak through flat walls. It does leak diagonally between two blocking voxels that touch at an edge. `VoxelMesherBlocky` prevents that by also skipping the diagonal voxel if both voxels next to it block light, which a filtered sample cannot do: this needs the 8 fetches, or another rule. Dividing by the third channel was not tested.
- There is room for the "loaded" channel. Without it, 0 would mean both "blocks light" and "not loaded yet". Where it is 0, the shader uses a default light.

Colored light has more values than fit: sky, red, green, blue, "light can pass" and "loaded". There are two ways to add them, both written by the same dispatch and only used when light is colored:

- RGBA8 with sky, red, green and blue, and an R8 texture for "light can pass": 5 bytes per voxel. "Loaded" needs another place, for example a small texture with one texel per block. Storage images in `r8` are optional in Vulkan, like `rg8`, so support has to be checked.
- A second RGBA8 texture for the color: 8 bytes per voxel, but supported everywhere.

One RGBA8 texture where a special value marks blocking voxels is smaller still, but then the sampler cannot filter, and each read needs 8 fetches.

Vulkan and OpenGL ES 3.0 guarantee 3D textures of up to 256 voxels per axis.

Scrolling
-----------

- `texel = p mod size`, which is `p & (size - 1)` for powers of two, also for negative positions. With `repeat_enable`, `texture(light_texture, position / size)` wraps by itself. For positions far from the origin, wrap on the CPU or subtract a multiple of the size first, to keep precision.
- The area moves in steps of one block. Blocks that stay in the area keep their place, and entering blocks take the places of those that left on the other side.
- A place still holds the light of the block that left until the new one is uploaded. So clear the places of all entering blocks (all channels 0, so "loaded" is 0) in the same frame in which the area moves. Blocks that are not loaded stay cleared.
- Clearing needs its own list, not limited to 16 blocks per frame: a step of one block brings in 64 blocks (128x128x128) or 128 (256x128x256), more when moving diagonally, and a teleport replaces all. The compute shader can write zeros with only 16 bytes per block for the position (not tested). `RenderingDevice.texture_clear` clears a whole texture, which fits a teleport, and needs `CAN_COPY_TO`.
- Never clear and upload the same block in one dispatch, the order would be undefined. Leave blocks that are uploaded in this frame out of the clear list, or use two dispatches with a barrier between them.
- The shader has to check that a position is inside the area, otherwise the light repeats. Within half a voxel of the border, filtering mixes in the opposite side, so the usable area is a voxel smaller, or fades out. The benchmark checks filtering across the border of the texture (where it wraps around) on all three axes.

Notes for the implementation
------------------------------

- `RenderingDevice` functions must be called on the render thread: use `RenderingServer.call_on_render_thread`. `RenderingServer.texture_rd_create` also fails elsewhere if the rendering thread is separate. `Texture3DRD.texture_rd_rid` can be set from any thread: it queues itself, and the texture is valid once the render thread has run.
- The texture has to be made with the main `RenderingDevice` (`RenderingServer.get_rendering_device`). Textures of a local device cannot be used in materials.
- Usage flags: `SAMPLING`, `STORAGE`, `CAN_COPY_TO` for `texture_clear`, and `CAN_COPY_FROM` for tests that read it back. Textures made with `RenderingServer.texture_3d_create` lack `STORAGE` and `CAN_COPY_TO`, so they can neither be written by a compute shader nor be the destination of `texture_copy`.
- Data passed to the render thread must not change afterwards. Give each upload its own array.
