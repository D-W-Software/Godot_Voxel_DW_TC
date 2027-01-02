# VoxelToolVolume

Inherits: [VoxelTool](VoxelTool.md)

Implementation of [VoxelTool](VoxelTool.md) specialized for uses on [VoxelVolume](VoxelVolume.md).

## Description: 

It's not a class to instantiate alone, you may get it from [VoxelVolume](VoxelVolume.md) using the `get_voxel_tool()` method. All functions are those of [VoxelTool](VoxelTool.md). If the volume was freed, they print an error and do nothing.

Limit of the size: an edit that would make the volume larger than [VoxelVolume.max_size](VoxelVolume.md#i_max_size) prints an error and changes nothing. This is checked before anything is written, with the box around what the edit adds:

- An edit that removes voxels on one side and adds some on the other can be refused, although the result would fit. Remove first, then add.

- [VoxelTool.do_path](VoxelTool.md#i_do_path) is checked with the box around the whole path, which can be a bit larger than its voxels.

- [VoxelTool.paste_masked_writable_list](VoxelTool.md#i_paste_masked_writable_list) is checked as if all voxels of the destination were writable.

- Volumes reach up to about 500 million voxels from the origin. Buffers that are pasted must be inside completely, even where they only have air.

- [VoxelTool.is_area_editable](VoxelTool.md#i_is_area_editable) returns `true` if all of the box could be filled.

Smooth voxels are not supported. These print an error and change nothing:

- [VoxelTool.set_voxel_f](VoxelTool.md#i_set_voxel_f), [VoxelTool.get_voxel_f](VoxelTool.md#i_get_voxel_f), [VoxelTool.do_mesh](VoxelTool.md#i_do_mesh), [VoxelTool.smooth_sphere](VoxelTool.md#i_smooth_sphere) and [VoxelTool.grow_sphere](VoxelTool.md#i_grow_sphere).

- All functions that use a channel, also [VoxelTool.get_voxel](VoxelTool.md#i_get_voxel), if it is [VoxelBuffer.CHANNEL_SDF](VoxelBuffer.md#i_CHANNEL_SDF).

- [VoxelTool.do_point](VoxelTool.md#i_do_point), [VoxelTool.do_box](VoxelTool.md#i_do_box), [VoxelTool.do_sphere](VoxelTool.md#i_do_sphere) and [VoxelTool.do_path](VoxelTool.md#i_do_path) with [VoxelTool.MODE_TEXTURE_PAINT](VoxelTool.md#i_MODE_TEXTURE_PAINT).

If a buffer is pasted with several channels, [VoxelBuffer.CHANNEL_SDF](VoxelBuffer.md#i_CHANNEL_SDF) is left out, without an error.

These work differently:

- [VoxelTool.raycast](VoxelTool.md#i_raycast) needs the mesher of the volume to be a [VoxelMesherBlocky](VoxelMesherBlocky.md) or a [VoxelMesherCubes](VoxelMesherCubes.md). Without one, it prints an error and returns `null`. Outside of the scene tree, it uses the transform of the volume without that of its parents. Like in a terrain, the voxel in which the ray starts is never hit. Voxels with the value 0 are air and are never hit, and parts of the ray outside of the used box cost nothing. To find the nearest hit in several volumes and terrains, use [VoxelRaycaster.cast_ray](VoxelRaycaster.md#i_cast_ray).

- [VoxelTool.do_sphere](VoxelTool.md#i_do_sphere) and [VoxelTool.do_path](VoxelTool.md#i_do_path) print an error and change nothing if a position or a radius is infinite or NaN.

- With [VoxelTool.MODE_REMOVE](VoxelTool.md#i_MODE_REMOVE), all shapes set [VoxelTool.eraser_value](VoxelTool.md#i_eraser_value). If it is not 0, they add voxels, so the limit of the size counts.

- No light is computed. [VoxelTool.get_voxel_light](VoxelTool.md#i_get_voxel_light) and [VoxelTool.get_voxel_light_color](VoxelTool.md#i_get_voxel_light_color) return what was written to the light channel.

_Generated on Jan 01, 2027_
