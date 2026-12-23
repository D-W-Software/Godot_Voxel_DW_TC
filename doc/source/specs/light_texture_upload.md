Uploading voxel light to a texture
====================================

Measured comparison of ways to keep a texture with the voxel light around the camera up to date, so that any shader can read it. It decides how the feature gets built; the feature itself does not exist yet.

The benchmark is `project/tests/light_texture_bench.gd`. It uses synthetic light in blocks of 16x16x16 voxels.

Recommendation
----------------

- **Way**: one 3D texture made with the main `RenderingDevice`. Each frame, the changed blocks go into one storage buffer, and one compute dispatch writes them into the texture (`rd_compute` below). Only this way has a cost that depends neither on the size of the area nor on the graphics API.
- **Format**: `R8G8B8A8_UNORM`, 4 bytes per voxel: sky light, block light, "light can pass" (1, or 0 if the voxel blocks light), and one free channel. See [Format](#format) for colored light.
- **Size**: a power of two on each axis, at most 256. 128x128x128 (8 MiB) is a good default, 256x128x256 takes 32 MiB.
- **Scrolling**: the texture wraps around. Voxel `p` is always stored at `p mod size`, so moving uploads only the blocks that enter the area. See [Scrolling](#scrolling).
- **Limit**: 16 blocks per frame, nearest first (256 KiB per frame). At 40 m/s, 128x128x128 needs 160 blocks per second and 256x128x256 needs 320, of 960 possible at 60 frames per second. Filling them completely, for example after teleporting, takes 32 and 128 frames.
- **Renderers**: Forward+ and Mobile, with Vulkan and Direct3D 12, with and without a separate rendering thread. Compatibility has no `RenderingDevice`. If it has to be supported, use a `Texture2DArray` with one layer per column of blocks there (`layer_columns`), hidden behind the same shader function.

Ways compared
---------------

| Name | What it does | Unit of upload | Compatibility |
|---|---|---|---|
| `full_3d` | `RenderingServer.texture_3d_update` | whole texture | yes |
| `column_3d` | a small 3D texture for each column of blocks, `texture_3d_update` | column | yes |
| `layer_planes` | `Texture2DArray`, one layer per plane of voxels, `texture_2d_update` | plane of the whole area | yes |
| `layer_blocks` | `Texture2DArray`, one layer per block | block | yes |
| `layer_columns` | `Texture2DArray`, one layer per column of blocks | column | yes |
| `rd_full` | `RenderingDevice.texture_update` | whole texture | no |
| `rd_copy` | `texture_update` of 16x16x16 textures, then `texture_copy` into the large one | block | no |
| `rd_compute` | `buffer_update`, then one compute dispatch | block | no |

A single 2D atlas was not measured: `texture_2d_update` replaces a whole image, so an atlas has the cost of `full_3d`.

Results
---------

Ryzen 7 5800X, Radeon RX 9060 XT, Godot 4.7.2, Windows, RGBA8, 3 runs of 240 frames. Times are microseconds per frame that uploads: the median of the medians of the runs, with the lowest and highest in parentheses. **Other programs were compiling during the measurements (4 to 12 compiler processes)**, so CPU times are higher than on an idle computer. The spread between runs is small enough not to change the order.

- *Fly*: 40 m/s at 60 frames per second along X, at most 16 blocks per frame.
- *Edit*: the light of 3x3x3 blocks changes in one frame.
- *Stand*: nothing changes, so nothing is uploaded and every way costs nothing.

Main thread time is the time of the upload calls. Preparing the data is not included, because the benchmark does it in script.

### Forward+, Vulkan, 128x96x128

| Way | Fly: main thread | Fly: GPU | Fly: KiB | Edit: main thread | Edit: GPU | Edit: KiB |
|---|---|---|---|---|---|---|
| `full_3d` | 2504 (2431-2535) | 286 (284-298) | 6144 | 2497 (2409-2501) | 288 (286-294) | 6144 |
| `column_3d` | 87 (85-92) | 16 (15-20) | 320 | 229 (226-230) | 40 (38-40) | 864 |
| `layer_planes` | 344 (325-389) | 204 (186-209) | 2560 | 316 (311-339) | 186 (183-189) | 2304 |
| `layer_blocks` | 71 (70-73) | 41 (41-41) | 256 | 121 (120-122) | 68 (68-68) | 432 |
| `layer_columns` | 51 (51-52) | 18 (18-19) | 320 | 143 (136-144) | 51 (51-53) | 864 |
| `rd_full` | 713 (692-829) | 295 (290-299) | 6144 | 727 (702-749) | 293 (287-312) | 6144 |
| `rd_copy` | 74 (71-75) | 39 (39-39) | 256 | 120 (117-123) | 65 (65-65) | 432 |
| **`rd_compute`** | **29 (28-30)** | **15 (14-15)** | 257 | **54 (50-55)** | **22 (22-23)** | 433 |

### Forward+, Vulkan, 256x128x256

| Way | Fly: main thread | Fly: GPU | Fly: KiB | Edit: main thread | Edit: GPU | Edit: KiB |
|---|---|---|---|---|---|---|
| `full_3d` | 14704 (14167-16055) | 1720 (1708-1721) | 32768 | 15665 (15235-15883) | 1681 (1658-1702) | 32768 |
| `column_3d` | 60 (59-61) | 14 (14-17) | 256 | 263 (263-270) | 63 (63-66) | 1152 |
| `layer_planes` | 867 (849-880) | 218 (217-218) | 4096 | 1309 (1246-1313) | 328 (327-330) | 6144 |
| `layer_blocks` | 63 (63-64) | 44 (44-44) | 256 | 110 (109-114) | 73 (73-73) | 432 |
| `layer_columns` | 39 (38-41) | 18 (18-19) | 256 | 178 (177-180) | 68 (68-69) | 1152 |
| `rd_full` | 6215 (6151-6220) | 1728 (1726-1733) | 32768 | 5937 (5514-6291) | 1684 (1678-1700) | 32768 |
| `rd_copy` | 61 (61-62) | 82 (82-82) | 256 | 108 (105-109) | 139 (139-139) | 432 |
| **`rd_compute`** | **20 (19-22)** | **14 (14-14)** | 257 | **44 (44-48)** | **21 (21-21)** | 433 |

With RG8, uploads are half as large. `full_3d` then takes about half the time, and an edit with `rd_compute` takes 22 to 26 µs on the main thread and 12 to 15 µs on the GPU.

The GPU time of `rd_copy` for the same edit was between 64 and 139 µs in different processes, steady within each. The reason was not looked into.

### Other renderers and drivers

Edit in 256x128x256 (128x96x128 is alike, except for `full_3d`):

| | `full_3d` main / GPU | `layer_columns` main / GPU | `rd_copy` main / GPU | `rd_compute` main / GPU |
|---|---|---|---|---|
| Forward+, Vulkan | 15665 / 1681 | 178 / 68 | 108 / 139 | 44 / 21 |
| Mobile, Vulkan | 15168 / 1653 | 164 / 67 | 104 / 85 | 34 / 23 |
| Forward+, Direct3D 12 | 13587 / 4506 | 169 / 608 | 113 / 697 | 35 / 25 |
| Forward+, Vulkan, separate rendering thread | 30 / 1716 | 9 / 68 | 2 / 139 | 2 / 30 |
| Compatibility, OpenGL | 4983 / - | 177 / - | not available | not available |

- With a separate rendering thread, the work moves there: 15.1 ms (`full_3d`), 166 µs (`layer_columns`), 109 µs (`rd_copy`) and 74 µs (`rd_compute`).
- In Direct3D 12, copies into textures are several times slower on the GPU, which leaves `rd_compute` far ahead.
- "Mobile" is the Mobile renderer on the same desktop GPU. No phone was measured.
- GPU time comes from `RenderingDevice.capture_timestamp` right before and after the upload. Compatibility has no such timestamps. There, repeating the same edit each frame made frames longer than frames without uploads by about 5340 µs for `full_3d` and 80 µs for `layer_columns`, CPU time included. For `layer_columns` this is less than its main thread time in that test (173 µs), so frame times are too coarse to give a GPU time for it.
- All of this was run with Godot 4.7.2. The functions used were compared in the source of 4.8 and do not differ in what matters here, but nothing was run with 4.8.

### Reading the texture

GPU time in µs for smooth light at each pixel of a 1920x1080 image, in Forward+ (Compatibility in parentheses):

| Texture | 128x96x128 | 256x128x256 |
|---|---|---|
| No texture | 25 (53) | 26 (53) |
| 3D, one filtered sample | 28 (58) | 28 (58) |
| 3D, 8 fetches | 119 (135) | 50 (67) |
| `layer_columns`, 8 fetches | 159 (174) | 88 (104) |
| `layer_blocks`, 8 fetches | 170 (186) | 98 (114) |

- Arrays cannot be filtered between voxels that are not next to each other in a layer, so they need 8 fetches. With a 3D texture, the sampler filters and wraps around for nearly nothing.
- Sizes that are not powers of two (96 here) make fetches slower: they need a modulo instead of a bit mask.

Why the others were not chosen
--------------------------------

- `full_3d`, `rd_full`: every change uploads everything. `texture_3d_update` also converts, joins and copies all images on the CPU before it calls `RenderingDevice.texture_update`, which has no offset or region either.
- `column_3d`: uploads are cheap, but a material can only read the columns it was given. Every column needs its own material, and smooth light at the borders needs the neighbor columns or padding.
- `layer_planes`: an edit replaces whole planes of the area, and so does moving.
- `layer_blocks`: needs 384 or 2048 layers for these areas. Vulkan and OpenGL ES 3.0 only guarantee 256.
- `layer_columns`: the best way without `RenderingDevice`, but it sends whole columns and is slower to read. It fits what OpenGL ES 3.0 guarantees up to 256x128x256: 256 layers of 16x2048.
- `rd_copy`: works, and needs no shader. But it needs one small texture per block, because `texture_update` always replaces a whole texture, and the copies wait for each other on the GPU.

Format
--------

RGBA8 is recommended over RG8, although RG8 halves memory and upload:

- Storage images in `rgba8` are always supported by Vulkan, those in `rg8` are optional.
- Godot shows an `R8G8_UNORM` texture made with `RenderingDevice` to materials as luminance and alpha: the second channel is in `.a`, not in `.g`. A texture made with `Image.FORMAT_RG8` has it in `.g`.
- There is room for the "light can pass" channel, which makes smooth light without leaks possible with a single filtered sample: store 0 in all channels of voxels that block light, sample with linear filtering, and divide the light by the third channel. This is the average of the voxels that light can pass, like the smooth light of `VoxelMesherBlocky`. If the third channel is 0, there is no light information and the shader uses a default. This was not tested here.

Colored light has five values per voxel (sky, red, green, blue, "light can pass"), one too many for a filtered RGBA8 texture. Use a second RGBA8 texture for the color, written by the same dispatch and only created when light is colored. This doubles memory and upload. An alternative is one RGBA8 texture with sky and color where a special value marks blocking voxels, but then the sampler cannot filter, and each read needs 8 fetches.

Vulkan and OpenGL ES 3.0 guarantee 3D textures of up to 256 voxels per axis.

Scrolling
-----------

- `texel = p mod size`, which is `p & (size - 1)` for powers of two, also for negative positions. With `repeat_enable`, `texture(light_texture, position / size)` wraps by itself. For positions far from the origin, wrap on the CPU or subtract a multiple of the size first, to keep precision.
- The area moves in steps of one block. Blocks that stay in the area keep their place, and entering blocks take the places of those that left on the other side.
- A place still holds the light of the block that left until the new one is uploaded. So clear the places of all entering blocks in the frame in which the area moves. Zeros mean "no information", so the compute shader can write them without uploading voxels, only 16 bytes for the position of each block. Blocks that are not loaded stay cleared.
- The shader has to check that a position is inside the area, otherwise the light repeats. Within half a voxel of the border, filtering mixes in the opposite side, so the usable area is a voxel smaller, or fades out.

Notes for the implementation
------------------------------

- `RenderingDevice` functions must be called on the render thread: use `RenderingServer.call_on_render_thread`. This includes `RenderingServer.texture_rd_create` and setting `Texture3DRD.texture_rd_rid`, which fail elsewhere if the rendering thread is separate.
- The texture has to be made with the main `RenderingDevice` (`RenderingServer.get_rendering_device`). Textures of a local device cannot be used in materials.
- Usage flags: `SAMPLING`, `STORAGE`, and `CAN_COPY_FROM` for tests that read it back. Textures made with `RenderingServer.texture_3d_create` lack `STORAGE` and `CAN_COPY_TO`, so they can neither be written by a compute shader nor be the destination of `texture_copy`.
- Data passed to the render thread must not change afterwards. Give each upload its own array.
