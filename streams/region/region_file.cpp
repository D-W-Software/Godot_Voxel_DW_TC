#include "region_file.h"
#include "../../streams/voxel_block_serializer.h"
#include "../../util/godot/classes/directory.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/string.h"
#include "../../util/io/log.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "file_utils.h"
#include <algorithm>
#include <cstring>

namespace zylann::voxel {

namespace {
const uint8_t FORMAT_VERSION = 3;

// Version 2 is like 3, but does not include any format information
const uint8_t FORMAT_VERSION_LEGACY_2 = 2;
// const uint8_t FORMAT_VERSION_LEGACY_1 = 1;

const char *FORMAT_REGION_MAGIC = "VXR_";
const uint32_t MAGIC_AND_VERSION_SIZE = 4 + 1;
const uint32_t FIXED_HEADER_DATA_SIZE = 7 + RegionFormat::CHANNEL_COUNT;
const uint32_t PALETTE_SIZE_IN_BYTES = 256 * 4;
} // namespace

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

const char *RegionFormat::FILE_EXTENSION = "vxr";

bool RegionFormat::validate() const {
	ERR_FAIL_COND_V(region_size.x < 0 || region_size.x >= static_cast<int>(MAX_BLOCKS_ACROSS), false);
	ERR_FAIL_COND_V(region_size.y < 0 || region_size.y >= static_cast<int>(MAX_BLOCKS_ACROSS), false);
	ERR_FAIL_COND_V(region_size.z < 0 || region_size.z >= static_cast<int>(MAX_BLOCKS_ACROSS), false);
	ERR_FAIL_COND_V(block_size_po2 <= 0, false);
	// Fork patch: it is stored in 2 bytes
	ERR_FAIL_COND_V(sector_size < 1 || sector_size > 0xffff, false);

	// Test worst case limits (this does not include arbitrary metadata, so it can't be 100% accurrate...)
	size_t bytes_per_block = 0;
	for (unsigned int i = 0; i < channel_depths.size(); ++i) {
		bytes_per_block += VoxelBuffer::get_depth_bit_count(channel_depths[i]) / 8;
	}
	bytes_per_block *= Vector3iUtil::get_volume_u64(Vector3iUtil::create(1 << block_size_po2));
	const size_t sectors_per_block = (bytes_per_block - 1) / sector_size + 1;
	ERR_FAIL_COND_V(sectors_per_block > RegionBlockInfo::MAX_SECTOR_COUNT, false);
	const size_t max_potential_sectors = Vector3iUtil::get_volume_u64(region_size) * sectors_per_block;
	ERR_FAIL_COND_V(max_potential_sectors > RegionBlockInfo::MAX_SECTOR_INDEX, false);

	return true;
}

uint64_t RegionFormat::get_max_sectors_per_block() const {
	uint64_t voxel_size = 0;
	for (unsigned int i = 0; i < channel_depths.size(); ++i) {
		voxel_size += VoxelBuffer::get_depth_byte_count(channel_depths[i]);
	}
	// `BlockSerializer` adds the version, the size, the format of each channel and a number at the end
	const uint64_t data_size = 1 + 3 * 2 + CHANNEL_COUNT + 4 +
			voxel_size * Vector3iUtil::get_volume_u64(Vector3iUtil::create(1 << block_size_po2));
	// The most LZ4 can give (`LZ4_COMPRESSBOUND`). Before it are the size, the type of compression, and the size again.
	const uint64_t max_size = 4 + 1 + 4 + data_size + data_size / 255 + 16;
	return (max_size - 1) / sector_size + 1;
}

bool RegionFormat::verify_block(const VoxelBuffer &block) const {
	ERR_FAIL_COND_V(block.get_size() != Vector3iUtil::create(1 << block_size_po2), false);
	for (unsigned int i = 0; i < VoxelBuffer::MAX_CHANNELS; ++i) {
		ERR_FAIL_COND_V(block.get_channel_depth(i) != channel_depths[i], false);
	}
	return true;
}

namespace {

uint32_t get_header_size_v3(const RegionFormat &format) {
	// Which file offset blocks data is starting
	// magic + version + blockinfos
	return MAGIC_AND_VERSION_SIZE + FIXED_HEADER_DATA_SIZE + (format.has_palette ? PALETTE_SIZE_IN_BYTES : 0) +
			Vector3iUtil::get_volume_u64(format.region_size) * sizeof(RegionBlockInfo);
}

bool save_header(
		FileAccess &f,
		uint8_t version,
		const RegionFormat &format,
		const StdVector<RegionBlockInfo> &block_infos
) {
	// `f` could be anywhere in the file, we seek to ensure we start at the beginning
	f.seek(0);

	zylann::godot::store_buffer(f, Span<const uint8_t>(reinterpret_cast<const uint8_t *>(FORMAT_REGION_MAGIC), 4));
	f.store_8(version);

	f.store_8(format.block_size_po2);

	f.store_8(format.region_size.x);
	f.store_8(format.region_size.y);
	f.store_8(format.region_size.z);

	for (unsigned int i = 0; i < format.channel_depths.size(); ++i) {
		f.store_8(format.channel_depths[i]);
	}

	f.store_16(format.sector_size);

	if (format.has_palette) {
		f.store_8(0xff);
		for (unsigned int i = 0; i < format.palette.size(); ++i) {
			const Color8 c = format.palette[i];
			f.store_8(c.r);
			f.store_8(c.g);
			f.store_8(c.b);
			f.store_8(c.a);
		}
	} else {
		f.store_8(0x00);
	}

	// TODO Deal with endianness, this should be little-endian
	zylann::godot::store_buffer(
			f,
			Span<const uint8_t>(
					reinterpret_cast<const uint8_t *>(block_infos.data()), block_infos.size() * sizeof(RegionBlockInfo)
			)
	);

	if (f.get_error() != OK) {
		return false;
	}

#ifdef DEBUG_ENABLED
	const size_t blocks_begin_offset = f.get_position();
	CRASH_COND(blocks_begin_offset != get_header_size_v3(format));
#endif

	return true;
}

// Tells if the file ends before the blocks begin. Only for the current version, and empty files.
bool is_header_incomplete(FileAccess &f) {
	const uint64_t length = f.get_length();
	if (length < MAGIC_AND_VERSION_SIZE) {
		return length == 0;
	}
	FixedArray<uint8_t, MAGIC_AND_VERSION_SIZE + FIXED_HEADER_DATA_SIZE> data;
	fill(data, uint8_t(0));
	f.seek(0);
	const uint64_t read_size = zylann::godot::get_buffer(f, to_span(data));
	f.seek(0);
	if (memcmp(data.data(), FORMAT_REGION_MAGIC, 4) != 0 || data[4] != FORMAT_VERSION) {
		return false;
	}
	if (length < data.size()) {
		return true;
	}
	if (read_size != data.size()) {
		// Could not be read
		return false;
	}
	RegionFormat format;
	format.region_size = Vector3i(data[6], data[7], data[8]);
	format.has_palette = data[data.size() - 1] == 0xff;
	return length < get_header_size_v3(format);
}

bool load_header(
		FileAccess &f,
		uint8_t &out_version,
		RegionFormat &out_format,
		StdVector<RegionBlockInfo> &out_block_infos
) {
	ERR_FAIL_COND_V(f.get_position() != 0, false);
	ERR_FAIL_COND_V(f.get_length() < MAGIC_AND_VERSION_SIZE, false);

	FixedArray<char, 5> magic;
	fill(magic, '\0');
	ERR_FAIL_COND_V(
			zylann::godot::get_buffer(f, Span<uint8_t>(reinterpret_cast<uint8_t *>(magic.data()), 4)) != 4, false
	);
	ERR_FAIL_COND_V(strcmp(magic.data(), FORMAT_REGION_MAGIC) != 0, false);

	const uint8_t version = f.get_8();
	// Fork patch: otherwise blocks would be looked up at wrong places, and count as missing
	ERR_FAIL_COND_V_MSG(version > FORMAT_VERSION, false, "Region file has a newer version");

	if (version == FORMAT_VERSION) {
		out_format.block_size_po2 = f.get_8();

		out_format.region_size.x = f.get_8();
		out_format.region_size.y = f.get_8();
		out_format.region_size.z = f.get_8();

		for (unsigned int i = 0; i < out_format.channel_depths.size(); ++i) {
			const uint8_t d = f.get_8();
			ERR_FAIL_COND_V(d >= VoxelBuffer::DEPTH_COUNT, false);
			out_format.channel_depths[i] = static_cast<VoxelBuffer::Depth>(d);
		}

		out_format.sector_size = f.get_16();

		const uint8_t palette_size = f.get_8();
		if (palette_size == 0xff) {
			out_format.has_palette = true;
			for (unsigned int i = 0; i < out_format.palette.size(); ++i) {
				Color8 c;
				c.r = f.get_8();
				c.g = f.get_8();
				c.b = f.get_8();
				c.a = f.get_8();
				out_format.palette[i] = c;
			}

		} else if (palette_size == 0x00) {
			out_format.has_palette = false;

		} else {
			ZN_PRINT_ERROR(format("Unexpected palette value: {}", int(palette_size)));
			return false;
		}
	}

	out_version = version;
	out_block_infos.resize(Vector3iUtil::get_volume_u64(out_format.region_size));

	// TODO Deal with endianness
	const size_t blocks_len = out_block_infos.size() * sizeof(RegionBlockInfo);
	const size_t read_size = zylann::godot::get_buffer(f, Span<uint8_t>((uint8_t *)out_block_infos.data(), blocks_len));
	ERR_FAIL_COND_V(read_size != blocks_len, false);

	return true;
}

} // namespace

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

RegionFile::RegionFile() {
	// Defaults
	_header.format.block_size_po2 = 4;
	_header.format.region_size = Vector3i(16, 16, 16);
	fill(_header.format.channel_depths, VoxelBuffer::DEPTH_8_BIT);
	_header.format.sector_size = 512;
}

RegionFile::~RegionFile() {
	close();
}

Error RegionFile::open(const String &fpath, bool create_if_not_found) {
	close();

	_file_path = fpath;

	Error file_error;
	// Open existing file for read and write permissions. This should not create the file if it doesn't exist.
	// Note, there is no read-only mode supported, because there was no need for it yet.
	Ref<FileAccess> f = zylann::godot::open_file(fpath, FileAccess::READ_WRITE, file_error);
	// Fork patch: creating a file erases what it contains, so only do it if there can't be blocks. A file that could
	// not be opened may only be in use by another program for a moment.
	if (file_error == OK) {
		if (is_header_incomplete(**f)) {
			// Creating this file failed in the middle
			f.unref();
			file_error = ERR_FILE_NOT_FOUND;
		}
	} else if (zylann::godot::file_exists(fpath)) {
		return file_error;
	} else {
		file_error = ERR_FILE_NOT_FOUND;
	}
	if (file_error != OK) {
		if (create_if_not_found) {
			CRASH_COND(f.is_valid());

			// Checking folders, needed for region "forests"
			const String fpath_base_dir = fpath.get_base_dir();
			const Error dir_err = check_directory_created_with_file_locker(fpath_base_dir);

			if (dir_err != OK) {
				return ERR_CANT_CREATE;
			}

			// This time, we attempt to create the file
			f = zylann::godot::open_file(fpath, FileAccess::WRITE_READ, file_error);
			if (file_error != OK) {
				ERR_PRINT(String("Failed to create file {0}").format(varray(fpath)));
				return file_error;
			}

			_header.version = FORMAT_VERSION;
			if (!save_header(**f)) {
				// An incomplete file would look like a damaged one
				f.unref();
				DirAccess::remove_absolute(fpath);
				ZN_PRINT_ERROR(format("Could not write the header of new region file {}", fpath));
				return ERR_FILE_CANT_WRITE;
			}

		} else {
			return file_error;
		}
	} else {
		CRASH_COND(f.is_null());
		const Error header_error = load_header(**f);
		if (header_error != OK) {
			return header_error;
		}
	}

	_file_access = f;

	// Precalculate location of sectors and which block they contain.
	// This will be useful to know when sectors get moved on insertion and removal

	struct BlockInfoAndIndex {
		RegionBlockInfo b;
		unsigned int i;
	};

	// Filter only present blocks and keep the index around because it represents the 3D position of the block
	StdVector<BlockInfoAndIndex> blocks_sorted_by_offset;
	for (unsigned int i = 0; i < _header.blocks.size(); ++i) {
		const RegionBlockInfo b = _header.blocks[i];
		if (b.data != 0) {
			BlockInfoAndIndex p;
			p.b = b;
			p.i = i;
			blocks_sorted_by_offset.push_back(p);
		}
	}

	std::sort(
			blocks_sorted_by_offset.begin(),
			blocks_sorted_by_offset.end(),
			[](const BlockInfoAndIndex &a, const BlockInfoAndIndex &b) {
				return a.b.get_sector_index() < b.b.get_sector_index();
			}
	);

	CRASH_COND(_sectors.size() != 0);
	for (unsigned int i = 0; i < blocks_sorted_by_offset.size(); ++i) {
		const BlockInfoAndIndex b = blocks_sorted_by_offset[i];
		Vector3i bpos = get_block_position_from_index(b.i);
		for (unsigned int j = 0; j < b.b.get_sector_count(); ++j) {
			_sectors.push_back(bpos);
		}
	}

#ifdef DEBUG_ENABLED
	debug_check();
#endif
	_handle_has_error = _file_access->get_error() != OK;

	return OK;
}

Error RegionFile::close() {
	ZN_PROFILE_SCOPE();
	Error err = OK;
	if (_file_access.is_valid()) {
		if (!flush()) {
			// TODO Need to do a big pass on these errors codes so we can return meaningful ones...
			// Godot codes are quite limited
			err = ERR_FILE_CANT_WRITE;
		}
		_file_access.unref();
	}
	_sectors.clear();
	_header_modified = false;
	_handle_has_error = false;
	_migration_failed = false;
	_sector_removal = SectorRemoval();
	_unusable_blocks.clear();
	return err;
}

bool RegionFile::is_open() const {
	return _file_access.is_valid();
}

bool RegionFile::flush() {
	if (!_file_access.is_valid()) {
		return true;
	}
	// Blocks were already flushed when they were saved
	if (!repair() || (_header_modified && !save_header(**_file_access))) {
		ZN_PRINT_ERROR(format("Could not write region file {}", _file_path));
		return false;
	}
	return true;
}

bool RegionFile::repair() {
	if (_migration_failed) {
		return false;
	}
	if (!reopen_after_error()) {
		return false;
	}
	if (_sector_removal.active && !continue_sector_removal()) {
		return false;
	}
	while (_unusable_blocks.size() > 0) {
		const Vector3i position = _unusable_blocks.back();
		const RegionBlockInfo block_info = _header.blocks[get_block_index_in_header(position)];
		// It is already 0 if the removal was started before
		if (block_info.data != 0 && !remove_sectors_from_block(position, block_info.get_sector_count())) {
			return false;
		}
		_unusable_blocks.pop_back();
	}
	return true;
}

bool RegionFile::reopen_after_error() {
	if (!_handle_has_error) {
		return true;
	}
	Error file_error;
	Ref<FileAccess> f = zylann::godot::open_file(_file_path, FileAccess::READ_WRITE, file_error);
	if (file_error != OK) {
		return false;
	}
	// Closing the previous one can write what it still has in memory. That is only data of sectors that are not in use,
	// or that are written again.
	_file_access = f;
	_handle_has_error = false;
	return true;
}

bool RegionFile::is_block_unusable(const Vector3i position) const {
	for (const Vector3i unusable_position : _unusable_blocks) {
		if (unusable_position == position) {
			return true;
		}
	}
	return false;
}

bool RegionFile::set_format(const RegionFormat &format) {
	ERR_FAIL_COND_V_MSG(_file_access.is_valid(), false, "Can't set format when the file already exists");
	ERR_FAIL_COND_V(!format.validate(), false);

	// This will be the format used to create the next file if not found on open()
	_header.format = format;
	_header.blocks.resize(Vector3iUtil::get_volume_u64(format.region_size));

	return true;
}

const RegionFormat &RegionFile::get_format() const {
	return _header.format;
}

bool RegionFile::is_valid_block_position(const Vector3 position) const {
	return position.x >= 0 && //
			position.y >= 0 && //
			position.z >= 0 && //
			position.x < _header.format.region_size.x && //
			position.y < _header.format.region_size.y && //
			position.z < _header.format.region_size.z;
}

Error RegionFile::load_block(const Vector3i position, VoxelBuffer &out_block) {
	ERR_FAIL_COND_V(_file_access.is_null(), ERR_FILE_CANT_READ);
	ERR_FAIL_COND_V(_migration_failed || !reopen_after_error(), ERR_FILE_CANT_READ);
	FileAccess &f = **_file_access;

	ERR_FAIL_COND_V(!is_valid_block_position(position), ERR_INVALID_PARAMETER);
	const unsigned int lut_index = get_block_index_in_header(position);
	ERR_FAIL_COND_V(lut_index >= _header.blocks.size(), ERR_INVALID_PARAMETER);
	const RegionBlockInfo &block_info = _header.blocks[lut_index];

	if (block_info.data == 0 || is_block_unusable(position)) {
		return ERR_DOES_NOT_EXIST;
	}

	ERR_FAIL_COND_V(out_block.get_size() != out_block.get_size(), ERR_INVALID_PARAMETER);
	// Configure block format
	for (unsigned int channel_index = 0; channel_index < _header.format.channel_depths.size(); ++channel_index) {
		out_block.set_channel_depth(channel_index, _header.format.channel_depths[channel_index]);
	}

	uint32_t sector_index;
	ERR_FAIL_COND_V(!get_current_sector_index(block_info, sector_index), ERR_FILE_CANT_READ);
	const unsigned int block_begin = _blocks_begin_offset + sector_index * _header.format.sector_size;

	f.seek(block_begin);

	unsigned int block_data_size = f.get_32();
	const bool has_block_data = f.get_error() == OK;
	const bool success = has_block_data && BlockSerializer::decompress_and_deserialize(f, block_data_size, out_block);
	// Otherwise the next save would fail because of this error
	_handle_has_error = f.get_error() != OK;
	ERR_FAIL_COND_V_MSG(!success, ERR_PARSE_ERROR, String("Failed to read block {0}").format(varray(position)));

	return OK;
}

Error RegionFile::save_block(
		const Vector3i position,
		const VoxelBuffer &block,
		const CompressedData::Compression compression_mode
) {
	ERR_FAIL_COND_V(_header.format.verify_block(block) == false, ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V(!is_valid_block_position(position), ERR_INVALID_PARAMETER);

	ERR_FAIL_COND_V(_file_access.is_null(), ERR_FILE_CANT_WRITE);
	ERR_FAIL_COND_V(!repair(), ERR_FILE_CANT_WRITE);
	FileAccess &f = **_file_access;

	// We should be allowed to migrate before write operations
	if (_header.version != FORMAT_VERSION) {
		ERR_FAIL_COND_V(migrate_to_latest(f) == false, ERR_UNAVAILABLE);
	}

	const unsigned int lut_index = get_block_index_in_header(position);
	ERR_FAIL_COND_V(lut_index >= _header.blocks.size(), ERR_INVALID_PARAMETER);
	RegionBlockInfo &block_info = _header.blocks[lut_index];

	if (block_info.data == 0) {
		// The block isn't in the file yet, append at the end

		const unsigned int end_offset = _blocks_begin_offset + _sectors.size() * _header.format.sector_size;
		f.seek(end_offset);
		const unsigned int block_offset = f.get_position();
		// Check position matches the sectors rule
		CRASH_COND((block_offset - _blocks_begin_offset) % _header.format.sector_size != 0);

		BlockSerializer::SerializeResult res = BlockSerializer::serialize_and_compress(block, compression_mode);
		ERR_FAIL_COND_V(!res.success, ERR_INVALID_PARAMETER);
		ERR_FAIL_COND_V(!has_room_for_block(sizeof(uint32_t) + res.data.size(), 0), ERR_INVALID_DATA);
		f.store_32(res.data.size());
		const unsigned int written_size = sizeof(uint32_t) + res.data.size();
		zylann::godot::store_buffer(f, to_span(res.data));
		if (f.get_error() != OK) {
			_handle_has_error = true;
			return ERR_FILE_CANT_WRITE;
		}

		const unsigned int end_pos = f.get_position();
		CRASH_COND_MSG(
				written_size != (end_pos - block_offset),
				String("written_size: {0}, block_offset: {1}, end_pos: {2}")
						.format(varray(written_size, block_offset, end_pos))
		);
		pad_to_sector_size(f);
		if (!zylann::godot::flush_and_check(
					f, block_offset + get_sector_count_from_bytes(written_size) * _header.format.sector_size
			)) {
			_handle_has_error = true;
			return ERR_FILE_CANT_WRITE;
		}

		block_info.set_sector_index((block_offset - _blocks_begin_offset) / _header.format.sector_size);
		block_info.set_sector_count(get_sector_count_from_bytes(written_size));

		for (unsigned int i = 0; i < block_info.get_sector_count(); ++i) {
			_sectors.push_back(position);
		}

		_header_modified = true;

	} else {
		// The block is already in the file

		CRASH_COND(_sectors.size() == 0);

		const int old_sector_index = block_info.get_sector_index();
		const int old_sector_count = block_info.get_sector_count();
		CRASH_COND(old_sector_count < 1);

		BlockSerializer::SerializeResult res = BlockSerializer::serialize_and_compress(block, compression_mode);
		ERR_FAIL_COND_V(!res.success, ERR_INVALID_PARAMETER);
		const StdVector<uint8_t> &data = res.data;
		const size_t written_size = sizeof(uint32_t) + data.size();
		ERR_FAIL_COND_V(!has_room_for_block(written_size, old_sector_count), ERR_INVALID_DATA);

		const int new_sector_count = get_sector_count_from_bytes(written_size);
		CRASH_COND(new_sector_count < 1);

		if (new_sector_count <= old_sector_count) {
			// We can write the block at the same spot

			if (new_sector_count < old_sector_count) {
				// The block now uses less sectors, we can compact others.
				if (!remove_sectors_from_block(position, old_sector_count - new_sector_count)) {
					_unusable_blocks.push_back(position);
					return ERR_FILE_CANT_WRITE;
				}
			}

			const size_t block_offset = _blocks_begin_offset + old_sector_index * _header.format.sector_size;
			f.seek(block_offset);

			f.store_32(data.size());
			zylann::godot::store_buffer(f, to_span(data));

			if (f.get_error() != OK || !zylann::godot::flush_and_check(f, block_offset + written_size)) {
				_handle_has_error = true;
				_unusable_blocks.push_back(position);
				return ERR_FILE_CANT_WRITE;
			}

		} else {
			// The block now uses more sectors, we have to move others.
			// Note: we could shift blocks forward, but we can also remove the block entirely and rewrite it at the end.
			// Need to investigate if it's worth implementing forward shift instead.
			// TODO Prefer doing an end swap kind of thing?

			// This also shifts the rest of the file so the freed sectors may get re-occupied.
			if (!remove_sectors_from_block(position, old_sector_count)) {
				_unusable_blocks.push_back(position);
				return ERR_FILE_CANT_WRITE;
			}

			const size_t block_offset = _blocks_begin_offset + _sectors.size() * _header.format.sector_size;
			f.seek(block_offset);

			f.store_32(data.size());
			zylann::godot::store_buffer(f, to_span(data));
			if (f.get_error() != OK) {
				_handle_has_error = true;
				return ERR_FILE_CANT_WRITE;
			}

			const size_t end_pos = f.get_position();
			CRASH_COND(written_size != (end_pos - block_offset));

			pad_to_sector_size(f);
			if (!zylann::godot::flush_and_check(f, block_offset + new_sector_count * _header.format.sector_size)) {
				_handle_has_error = true;
				return ERR_FILE_CANT_WRITE;
			}

			block_info.set_sector_index(_sectors.size());
			for (int i = 0; i < new_sector_count; ++i) {
				_sectors.push_back(Vector3u16(position));
			}

			_header_modified = true;
		}

		block_info.set_sector_count(new_sector_count);
	}

	return OK;
}

void RegionFile::pad_to_sector_size(FileAccess &f) {
	const int64_t rpos = f.get_position() - _blocks_begin_offset;
	if (rpos == 0) {
		return;
	}
	CRASH_COND(rpos < 0);
	const int64_t pad = int64_t(_header.format.sector_size) - (rpos - 1) % int64_t(_header.format.sector_size) - 1;
	CRASH_COND(pad < 0);
	for (int64_t i = 0; i < pad; ++i) {
		// Virtual function called many times, hmmmm...
		f.store_8(0);
	}
}

bool RegionFile::remove_sectors_from_block(Vector3i block_pos, unsigned int p_sector_count) {
	// Removes sectors from a block, starting from the last ones.
	// So if a block has 5 sectors and we remove 2, the first 3 will be preserved.
	// Then all following sectors are moved earlier in the file to fill the gap.

	CRASH_COND(_file_access.is_null());
	CRASH_COND(p_sector_count <= 0);
	CRASH_COND(_sector_removal.active);

	const RegionBlockInfo block_info = _header.blocks[get_block_index_in_header(block_pos)];

	_sector_removal.active = true;
	_sector_removal.block_position = block_pos;
	_sector_removal.sector_count = p_sector_count;
	_sector_removal.next_sector = block_info.get_sector_index() + block_info.get_sector_count();

	return continue_sector_removal();
}

// Where a block is while sectors are being moved. Returns false if only a part of it was moved.
bool RegionFile::get_current_sector_index(const RegionBlockInfo &block_info, uint32_t &out_index) const {
	const uint32_t sector_index = block_info.get_sector_index();
	out_index = sector_index;
	if (!_sector_removal.active || sector_index >= _sector_removal.next_sector) {
		return true;
	}
	const RegionBlockInfo removal_block_info =
			_header.blocks[get_block_index_in_header(_sector_removal.block_position)];
	if (sector_index <= removal_block_info.get_sector_index()) {
		return true;
	}
	out_index = sector_index - _sector_removal.sector_count;
	return sector_index + block_info.get_sector_count() <= _sector_removal.next_sector;
}

bool RegionFile::continue_sector_removal() {
	ZN_PROFILE_SCOPE();

	const Vector3i block_pos = _sector_removal.block_position;
	const unsigned int p_sector_count = _sector_removal.sector_count;

	FileAccess &f = **_file_access;
	const unsigned int sector_size = _header.format.sector_size;
	const unsigned int old_end_offset = _blocks_begin_offset + _sectors.size() * sector_size;

	const unsigned int block_index = get_block_index_in_header(block_pos);
	CRASH_COND(block_index >= _header.blocks.size());
	RegionBlockInfo &block_info = _header.blocks[block_index];

	const unsigned int begin_offset = _blocks_begin_offset + _sector_removal.next_sector * sector_size;
	unsigned int src_offset = begin_offset;

	unsigned int dst_offset = src_offset - p_sector_count * sector_size;

	CRASH_COND(_sectors.size() < p_sector_count);
	CRASH_COND(src_offset - sector_size < dst_offset);
	CRASH_COND(block_info.get_sector_index() + p_sector_count > _sectors.size());
	CRASH_COND(p_sector_count > block_info.get_sector_count());
	CRASH_COND(dst_offset < _blocks_begin_offset);

	StdVector<uint8_t> temp;
	temp.resize(sector_size);

	// TODO There might be a faster way to shrink a file
	// Erase sectors from file
	while (src_offset < old_end_offset) {
		f.seek(src_offset);
		const size_t read_bytes = zylann::godot::get_buffer(f, to_span(temp));
		if (read_bytes != sector_size && f.eof_reached()) {
			// The end of the file is missing, so there is nothing to lose
			std::fill(temp.begin() + read_bytes, temp.end(), 0);
			// Reaching the end hides other errors
			f.seek(0);
			f.get_8();
		}
		if (f.get_error() != OK) {
			// This can also be the error of the previous write. If it failed, its sector is still at the old place.
			if (src_offset != begin_offset) {
				--_sector_removal.next_sector;
			}
			_handle_has_error = true;
			return false;
		}

		f.seek(dst_offset);
		zylann::godot::store_buffer(f, to_span(temp));

		src_offset += sector_size;
		dst_offset += sector_size;
		++_sector_removal.next_sector;
	}

	if (src_offset != begin_offset && !zylann::godot::flush_and_check(f, dst_offset)) {
		--_sector_removal.next_sector;
		_handle_has_error = true;
		return false;
	}

	// TODO We need to truncate the end of the file since we effectively shortened it,
	// but FileAccess doesn't have any function to do that... so can't rely on EOF either

	// Erase sectors from cache
	_sectors.erase(
			_sectors.begin() + (block_info.get_sector_index() + block_info.get_sector_count() - p_sector_count),
			_sectors.begin() + (block_info.get_sector_index() + block_info.get_sector_count())
	);

	const unsigned int old_sector_index = block_info.get_sector_index();

	// Reduce sectors of current block in header.
	if (block_info.get_sector_count() > p_sector_count) {
		block_info.set_sector_count(block_info.get_sector_count() - p_sector_count);
	} else {
		// Block removed
		block_info.data = 0;
	}

	// Shift sector index of following blocks
	if (old_sector_index < _sectors.size()) {
		for (unsigned int i = 0; i < _header.blocks.size(); ++i) {
			RegionBlockInfo &b = _header.blocks[i];
			if (b.data != 0 && b.get_sector_index() > old_sector_index) {
				b.set_sector_index(b.get_sector_index() - p_sector_count);
			}
		}
	}

	_sector_removal.active = false;
	_header_modified = true;
	return true;
}

bool RegionFile::save_header(FileAccess &f) {
	// We should be allowed to migrate before write operations.
	if (_header.version != FORMAT_VERSION) {
		ERR_FAIL_COND_V(migrate_to_latest(f) == false, false);
	}
	const uint32_t header_size = get_header_size_v3(_header.format);
	if (!zylann::voxel::save_header(f, _header.version, _header.format, _header.blocks) ||
		!zylann::godot::flush_and_check(f, header_size)) {
		_handle_has_error = true;
		return false;
	}
	_blocks_begin_offset = header_size;
	_header_modified = false;
	return true;
}

bool RegionFile::migrate_from_v2_to_v3(FileAccess &f, RegionFormat &format) {
	ZN_PRINT_VERBOSE(zylann::format("Migrating region file {} from v2 to v3", _file_path));

	// We can migrate if we know in advance what format the file should contain.
	ERR_FAIL_COND_V_MSG(format.block_size_po2 == 0, false, "Cannot migrate without knowing the correct format");

	// Which file offset blocks data is starting
	// magic + version + blockinfos
	const unsigned int old_header_size = Vector3iUtil::get_volume_u64(format.region_size) * sizeof(uint32_t);

	const unsigned int new_header_size = get_header_size_v3(format) - MAGIC_AND_VERSION_SIZE;
	ERR_FAIL_COND_V_MSG(new_header_size < old_header_size, false, "New version is supposed to have larger header");

	const unsigned int extra_bytes_needed = new_header_size - old_header_size;

	f.seek(MAGIC_AND_VERSION_SIZE);
	const Error insert_error = zylann::godot::insert_bytes(f, extra_bytes_needed);
	if (insert_error != OK) {
		_handle_has_error = true;
		_migration_failed = insert_error != ERR_FILE_CANT_WRITE;
		return false;
	}

	// Set version because otherwise `save_header` will attempt to migrate again causing stack-overflow
	_header.version = FORMAT_VERSION;
	// If the header can't be written now, it must be later
	_blocks_begin_offset = get_header_size_v3(format);
	_header_modified = true;

	return save_header(f);
}

bool RegionFile::migrate_to_latest(FileAccess &f) {
	ERR_FAIL_COND_V(_file_path.is_empty(), false);

	uint8_t version = _header.version;

	// Make a backup?
	// {
	// 	DirAccessRef da = DirAccess::create_for_path(_file_path.get_base_dir());
	// 	ERR_FAIL_COND_V_MSG(!da, false, String("Can't make a backup before migrating {0}").format(varray(_file_path)));
	// 	da->copy(_file_path, _file_path + ".backup");
	// }

	if (version == FORMAT_VERSION_LEGACY_2) {
		ERR_FAIL_COND_V(!migrate_from_v2_to_v3(f, _header.format), false);
		version = FORMAT_VERSION;
	}

	if (version != FORMAT_VERSION) {
		ERR_PRINT(String("Invalid file version: {0}").format(varray(version)));
		return false;
	}

	_header.version = version;
	return true;
}

Error RegionFile::load_header(FileAccess &f) {
	ERR_FAIL_COND_V(!zylann::voxel::load_header(f, _header.version, _header.format, _header.blocks), ERR_PARSE_ERROR);
	_blocks_begin_offset = f.get_position();
	return OK;
}

unsigned int RegionFile::get_block_index_in_header(const Vector3i &rpos) const {
	return Vector3iUtil::get_zxy_index(rpos, _header.format.region_size);
}

Vector3i RegionFile::get_block_position_from_index(uint32_t i) const {
	return Vector3iUtil::from_zxy_index(i, _header.format.region_size);
}

uint32_t RegionFile::get_sector_count_from_bytes(uint32_t size_in_bytes) const {
	return (size_in_bytes - 1) / _header.format.sector_size + 1;
}

// Metadata can make blocks larger than `RegionFormat` expects. `replaced_sector_count` is how many sectors the block
// has in the file now, which are free again when it is saved.
bool RegionFile::has_room_for_block(size_t size_in_bytes, uint32_t replaced_sector_count) const {
	const uint64_t sector_count = (static_cast<uint64_t>(size_in_bytes) - 1) / _header.format.sector_size + 1;
	ERR_FAIL_COND_V_MSG(
			sector_count > RegionBlockInfo::MAX_SECTOR_COUNT,
			false,
			String("The block takes {0} bytes, which is more than {1} sectors of {2} bytes")
					.format(
							varray(static_cast<int64_t>(size_in_bytes),
								   static_cast<int64_t>(RegionBlockInfo::MAX_SECTOR_COUNT),
								   _header.format.sector_size)
					)
	);
	const uint64_t end_sector = _sectors.size() - replaced_sector_count + sector_count;
	// Offsets in the file have 32 bits. With sectors of less than 256 bytes, which files that were not made by
	// `VoxelStreamRegionFiles` can have, the largest index comes first.
	ERR_FAIL_COND_V_MSG(
			end_sector > RegionBlockInfo::MAX_SECTOR_INDEX ||
					_blocks_begin_offset + end_sector * _header.format.sector_size > 0xffffffff,
			false,
			String("Region file {0} is full").format(varray(_file_path))
	);
	return true;
}

unsigned int RegionFile::get_header_block_count() const {
	ERR_FAIL_COND_V(!is_open(), 0);
	return _header.blocks.size();
}

bool RegionFile::has_block(Vector3i position) const {
	ERR_FAIL_COND_V(!is_open(), false);
	ERR_FAIL_COND_V(!is_valid_block_position(position), false);
	const unsigned int bi = get_block_index_in_header(position);
	return _header.blocks[bi].data != 0 && !is_block_unusable(position);
}

bool RegionFile::has_block(unsigned int index) const {
	ERR_FAIL_COND_V(!is_open(), false);
	CRASH_COND(index >= _header.blocks.size());
	return _header.blocks[index].data != 0 && !is_block_unusable(get_block_position_from_index(index));
}

// Checks to detect some corruption signs in the file
void RegionFile::debug_check() {
	ERR_FAIL_COND(!is_open());
	ERR_FAIL_COND(_file_access.is_null());
	FileAccess &f = **_file_access;
	const size_t file_len = f.get_length();

	for (unsigned int lut_index = 0; lut_index < _header.blocks.size(); ++lut_index) {
		const RegionBlockInfo &block_info = _header.blocks[lut_index];
		const Vector3i position = get_block_position_from_index(lut_index);
		if (block_info.data == 0) {
			continue;
		}
		const unsigned int sector_index = block_info.get_sector_index();
		const unsigned int block_begin = _blocks_begin_offset + sector_index * _header.format.sector_size;
		if (block_begin >= file_len) {
			ZN_PRINT_ERROR(format(
					"LUT {} {}: offset {} is larger than file size {}", lut_index, position, block_begin, file_len
			));
			continue;
		}
		f.seek(block_begin);
		const size_t block_data_size = f.get_32();
		const size_t pos = f.get_position();
		const size_t remaining_size = file_len - pos;
		if (block_data_size > remaining_size) {
			ZN_PRINT_ERROR(
					format("LUT {} {}: block size {} at offset {} is larger than remaining size {}",
						   lut_index,
						   position,
						   block_data_size,
						   block_begin,
						   remaining_size)
			);
		}
	}
}

} // namespace zylann::voxel
