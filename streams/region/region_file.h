#ifndef REGION_FILE_H
#define REGION_FILE_H

#include "../../storage/voxel_buffer.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/file_access.h"
#include "../../util/math/color8.h"
#include "../../util/math/vector3i.h"
#include "../compressed_data.h"

namespace zylann::voxel {

struct RegionFormat {
	static const char *FILE_EXTENSION;
	static const uint32_t MAX_BLOCKS_ACROSS = 255;
	static const uint32_t CHANNEL_COUNT = 8;

	static_assert(CHANNEL_COUNT == VoxelBuffer::MAX_CHANNELS, "This format doesn't support variable channel count");

	// How many voxels in a cubic block, as power of two
	uint8_t block_size_po2 = 0;
	// How many blocks across all dimensions (stored as 3 bytes)
	Vector3i region_size;
	FixedArray<VoxelBuffer::Depth, CHANNEL_COUNT> channel_depths;
	// Blocks are stored at offsets multiple of that size
	uint32_t sector_size = 0;
	FixedArray<Color8, 256> palette;
	bool has_palette = false;

	bool validate() const;
	// Fork patch: how many sectors a block can take if it does not compress and has no metadata
	uint64_t get_max_sectors_per_block() const;
	bool verify_block(const VoxelBuffer &block) const;
};

struct RegionBlockInfo {
	static const unsigned int MAX_SECTOR_INDEX = 0xffffff;
	static const unsigned int MAX_SECTOR_COUNT = 0xff;

	// AAAB
	// A: 3 bytes for sector index
	// B: 1 byte for size of the block, in sectors
	uint32_t data = 0;

	inline uint32_t get_sector_index() const {
		return data >> 8;
	}

	inline void set_sector_index(uint32_t i) {
		CRASH_COND(i > MAX_SECTOR_INDEX);
		data = (i << 8) | (data & 0xff);
	}

	inline uint32_t get_sector_count() const {
		return data & 0xff;
	}

	inline void set_sector_count(uint32_t c) {
		CRASH_COND(c > 0xff);
		data = (c & 0xff) | (data & 0xffffff00);
	}
};

static_assert(sizeof(RegionBlockInfo) == 4, "Data in this struct must have a consistent size on all target platforms.");

// Archive file storing voxels in a fixed sparse grid data structure.
// The format is designed to be easily writable in chunks so it can be used for partial in-game loading and saving.
// Inspired by https://www.seedofandromeda.com/blogs/1-creating-a-region-file-system-for-a-voxel-game
// (if that link doesn't work, it can be found on Wayback Machine)
//
// This is a stream implementation, where the file handle remains in use for read and write and only keeps a fraction
// of data in memory.
// It isn't thread-safe.
//
class RegionFile {
public:
	RegionFile();
	~RegionFile();

	// Returns `ERR_FILE_NOT_FOUND` if there is no such file, or if creating it was not completed. All other errors mean
	// that there may be blocks in it, and the file is not changed then.
	Error open(const String &fpath, bool create_if_not_found);
	Error close();
	bool is_open() const;
	// Returns false if something could not be written. The next call tries it again.
	bool flush();

	bool set_format(const RegionFormat &format);
	const RegionFormat &get_format() const;

	Error load_block(const Vector3i position, VoxelBuffer &out_block);
	// If this fails, the file no longer has the block. If it returns `ERR_INVALID_DATA`, the block does not fit into
	// the file, which was not changed.
	Error save_block(
			const Vector3i position,
			const VoxelBuffer &block,
			const CompressedData::Compression compression_mode
	);

	unsigned int get_header_block_count() const;
	bool has_block(Vector3i position) const;
	bool has_block(unsigned int index) const;
	Vector3i get_block_position_from_index(uint32_t i) const;

	void debug_check();

	bool is_valid_block_position(const Vector3 position) const;

private:
	bool save_header(FileAccess &f);
	Error load_header(FileAccess &f);

	unsigned int get_block_index_in_header(const Vector3i &rpos) const;
	uint32_t get_sector_count_from_bytes(uint32_t size_in_bytes) const;
	bool has_room_for_block(size_t size_in_bytes, uint32_t replaced_sector_count) const;

	void pad_to_sector_size(FileAccess &f);
	bool remove_sectors_from_block(Vector3i block_pos, unsigned int p_sector_count);

	// Fork patch: failed writes.
	// After one, the handle keeps its error, sectors may be partially moved, or the data of a block may be unusable.
	// This brings the file back into a state where blocks can be saved. Returns false if it still can't be written.
	bool repair();
	bool reopen_after_error();
	bool continue_sector_removal();
	bool get_current_sector_index(const RegionBlockInfo &block_info, uint32_t &out_index) const;
	bool is_block_unusable(const Vector3i position) const;

	bool migrate_to_latest(FileAccess &f);
	bool migrate_from_v2_to_v3(FileAccess &f, RegionFormat &format);

	struct Header {
		uint8_t version = -1;
		RegionFormat format;
		// Location and size of blocks, indexed by flat position.
		// This table always has the same size,
		// and the same index always corresponds to the same 3D position.
		StdVector<RegionBlockInfo> blocks;
	};

	Ref<FileAccess> _file_access;
	bool _header_modified = false;

	Header _header;

	struct Vector3u16 {
		uint16_t x;
		uint16_t y;
		uint16_t z;

		Vector3u16(Vector3i p) : x(p.x), y(p.y), z(p.z) {}
	};

	// TODO Is it ever read?
	// List of sectors in the order they appear in the file,
	// and which position their block is. The same block can span multiple sectors.
	// This is essentially a reverse table of `Header::blocks`.
	StdVector<Vector3u16> _sectors;

	// Sectors being removed from a block. While `active`, sectors after that block are moved, and neither `_sectors`
	// nor the header are changed yet.
	struct SectorRemoval {
		bool active = false;
		Vector3i block_position;
		uint32_t sector_count = 0;
		// Next sector to move. It is still at its old place, those before it are at the new one.
		uint32_t next_sector = 0;
	};

	SectorRemoval _sector_removal;
	// Blocks that could not be written over their previous version. They have sectors, but count as missing.
	StdVector<Vector3i> _unusable_blocks;
	bool _handle_has_error = false;
	// Neither the old nor the new version of the format can be read, because converting it failed in the middle
	bool _migration_failed = false;

	uint32_t _blocks_begin_offset;
	String _file_path;
};

} // namespace zylann::voxel

#endif // REGION_FILE_H
