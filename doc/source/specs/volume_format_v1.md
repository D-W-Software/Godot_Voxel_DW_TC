Voxel volume format v1
======================

Version: 1

This page describes the bytes that [VoxelVolume](../api/VoxelVolume.md) returns from `save_to_bytes` and takes in `load_from_bytes`.


Specification
----------------

### Endianness

Little-endian.

### Volume

```
VolumeData
- marker: uint8_t[4]
- version: uint8_t
- channel_depths: uint8_t[8]
- origin_x: int32_t
- origin_y: int32_t
- origin_z: int32_t
- block_count: uint32_t
- blocks*
- checksum: uint32_t
```

- `marker`: the characters `VXVO`.
- `version`: `1`.
- `channel_depths`: depth of each channel, with the values of the `VoxelBuffer::Depth` enum: 0 (8-bit), 1 (16-bit), 2 (32-bit) or 3 (64-bit). `CHANNEL_DATA5` (at index 5) is always written as 0, see below.
- `origin`: a position in voxels that the project can set. It has no meaning for the volume, and can have any value.
- `block_count`: how many blocks the volume has. Blocks are only stored if they have a voxel that is not air (0 in both the `TYPE` and `COLOR` channels), or metadata.
- `blocks`: a [compressed container](compressed_container.md) with all blocks. Its compression is always LZ4 (`2`). It is missing if `block_count` is 0.
- `checksum`: CRC-32 of all bytes before it, as in PNG and ZIP files: polynomial `0xedb88320` (reflected), initial value `0xffffffff`, inverted at the end. It finds data that was damaged by accident. It doesn't protect against changes made on purpose.

### Blocks

After decompression, blocks follow each other without anything in between:

```
Block
- position_x: int32_t
- position_y: int32_t
- position_z: int32_t
- size: uint32_t
- data: uint8_t[size]
```

- `position`: in blocks of 16x16x16 voxels. The first voxel of the block is at 16 times this position. Blocks are sorted by X, then Y, then Z, and no position is there twice.
- `data`: `BlockData` of the [block format v4](block_format_v4.md), without a compressed container of its own. The size is always 16x16x16, and the depth of each channel is the one in `channel_depths`.

There are more rules than in the block format, so that the same voxels always give the same bytes:

- A channel whose voxels all have the same value is written as uniform.
- Metadata of voxels is sorted by X, then Y, then Z, and no position is there twice. Entries of dictionaries keep their order.
- The block itself has no metadata (type `0`).
- There are no bytes after the epilogue.

The compressed bytes can differ between versions of the LZ4 library.

### Light

`CHANNEL_DATA5` is where terrains store computed light. It is written as uniform, 8-bit, with the value 0, whatever was in it and whatever depth it has in the volume. When loading, its value is ignored.

### Metadata

Metadata must not have objects, callables, signals or RIDs, also not inside of arrays and dictionaries, and no arrays or dictionaries that are typed for objects. Null objects are fine. At most 100 arrays and dictionaries can be inside of each other.

### Limits

Loading refuses data that exceeds these limits before it reserves memory for it. Saving fails if a volume exceeds them.

- `block_count` is at most `(1 + (max_size + 14) / 16)³`, rounded down inside of the outer brackets, where `max_size` is the one of the volume that loads the data. The box around all voxels that are not air or have metadata can't be larger than `max_size` on any side.
- The encoded metadata of all blocks together takes at most 16 MiB (16777216 bytes). Once decoded, it can take about 20 times as much memory in the worst case, which is an array with many empty dictionaries.
- The decompressed size of the blocks is at most `block_count` times the size of a block in which no channel is uniform (80 bytes are added for everything else in a block), plus 16 MiB for metadata, and never more than 2113929216 bytes, the most that LZ4 can compress at once.
