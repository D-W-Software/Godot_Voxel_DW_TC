#include "voxel_stream_region_files.h"
#include "../../engine/voxel_engine.h"
#include "../../util/godot/classes/directory.h"
#include "../../util/godot/classes/json.h"
#include "../../util/godot/classes/time.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/string.h"
#include "../../util/io/log.h"
#include "../../util/math/box3i.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "file_utils.h"

#include <algorithm>

namespace zylann::voxel {

namespace {
const uint8_t FORMAT_VERSION = 3;

// Version 2 is the same as version 3, except region files use version 3 of their specification.
const uint8_t FORMAT_VERSION_LEGACY_2 = 2;

const uint8_t FORMAT_VERSION_LEGACY_1 = 1;
const char *META_FILE_NAME = "meta.vxrm";

// Fork patch: limits of new files. Blocks of 128 voxels take more than 255 sectors, 256 blocks across don't fit into
// the byte they are stored in, and the size of sectors is stored in 2 bytes.
const int MIN_BLOCK_SIZE_PO2 = 1;
const int MAX_BLOCK_SIZE_PO2 = 6;
const int MIN_REGION_SIZE_PO2 = 1;
const int MAX_REGION_SIZE_PO2 = 7;
const int MIN_SECTOR_SIZE = 256;
const int MAX_SECTOR_SIZE = 65535;

bool check_setting(const char *name, const double value, const int min_value, const int max_value) {
	ERR_FAIL_COND_V_MSG(
			// This way it is also false for NaN
			!(value >= min_value && value <= max_value),
			false,
			String("Region files need a {0} from {1} to {2}, not {3}")
					.format(varray(name, min_value, max_value, String::num(value).trim_suffix(".0")))
	);
	return true;
}

bool get_setting(const Dictionary &d, const char *name, const int min_value, const int max_value, int &out_value) {
	const Variant v = d.get(name, Variant());
	ERR_FAIL_COND_V_MSG(
			v.get_type() != Variant::INT && v.get_type() != Variant::FLOAT,
			false,
			String("The new settings need a number for {0}").format(varray(name))
	);
	const double n = v;
	if (!check_setting(name, n, min_value, max_value)) {
		return false;
	}
	out_value = static_cast<int>(n);
	return true;
}

} // namespace

// Sorts a sequence without modifying it, returning a sorted list of pointers
template <typename T, typename Comparer_T>
void get_sorted_indices(Span<T> sequence, Comparer_T comparer, StdVector<unsigned int> &out_sorted_indices) {
	struct Compare {
		Span<T> sequence;
		Comparer_T comparer;
		inline bool operator()(unsigned int ia, unsigned int ib) const {
			return comparer(sequence[ia], sequence[ib]);
		}
	};
	out_sorted_indices.resize(sequence.size());
	for (unsigned int i = 0; i < sequence.size(); ++i) {
		out_sorted_indices[i] = i;
	}
	SortArray<unsigned int, Compare> sort_array;
	sort_array.compare.sequence = sequence;
	sort_array.compare.comparer = comparer;
	sort_array.sort(out_sorted_indices.data(), out_sorted_indices.size());
}

VoxelStreamRegionFiles::VoxelStreamRegionFiles() {
	_meta.version = FORMAT_VERSION;
	_meta.block_size_po2 = 4;
	_meta.region_size_po2 = 4;
	_meta.sector_size = 512; // next_power_of_2(_meta.block_size.volume() / 10) // based on compression ratios
	// _meta.lod_count = 1;
	fill(_meta.channel_depths, VoxelBuffer::DEFAULT_CHANNEL_DEPTH);
	_meta.channel_depths[VoxelBuffer::CHANNEL_TYPE] = VoxelBuffer::DEFAULT_TYPE_CHANNEL_DEPTH;
	_meta.channel_depths[VoxelBuffer::CHANNEL_SDF] = VoxelBuffer::DEFAULT_SDF_CHANNEL_DEPTH;
	_meta.channel_depths[VoxelBuffer::CHANNEL_INDICES] = VoxelBuffer::DEFAULT_INDICES_CHANNEL_DEPTH;
	_meta.channel_depths[VoxelBuffer::CHANNEL_WEIGHTS] = VoxelBuffer::DEFAULT_WEIGHTS_CHANNEL_DEPTH;
}

VoxelStreamRegionFiles::~VoxelStreamRegionFiles() {
	close_all_regions();
}

void VoxelStreamRegionFiles::load_voxel_block(VoxelStream::VoxelQueryData &query) {
	load_voxel_blocks(Span<VoxelStream::VoxelQueryData>(&query, 1));
}

void VoxelStreamRegionFiles::save_voxel_block(VoxelStream::VoxelQueryData &query) {
	save_voxel_blocks(Span<VoxelStream::VoxelQueryData>(&query, 1));
}

void VoxelStreamRegionFiles::load_voxel_blocks(Span<VoxelStream::VoxelQueryData> p_blocks) {
	ZN_PROFILE_SCOPE();

	// In order to minimize opening/closing files, requests are grouped according to their region.

	// Had to copy input to sort it, as some areas in the module break if they get responses in different order
	StdVector<unsigned int> sorted_block_indices;
	BlockQueryComparator comparator;
	comparator.self = this;
	get_sorted_indices(p_blocks, comparator, sorted_block_indices);

	for (unsigned int i = 0; i < sorted_block_indices.size(); ++i) {
		const unsigned int bi = sorted_block_indices[i];
		VoxelStream::VoxelQueryData &q = p_blocks[bi];
		const EmergeResult result = _load_block(q.voxel_buffer, q.position_in_blocks, q.lod_index);
		switch (result) {
			case EMERGE_OK:
				q.result = RESULT_BLOCK_FOUND;
				break;
			case EMERGE_OK_FALLBACK:
				q.result = RESULT_BLOCK_NOT_FOUND;
				break;
			case EMERGE_FAILED:
				q.result = RESULT_ERROR;
				break;
			default:
				CRASH_NOW();
				break;
		}
	}
}

void VoxelStreamRegionFiles::save_voxel_blocks(Span<VoxelStream::VoxelQueryData> p_blocks) {
	ZN_PROFILE_SCOPE();

	// Had to copy input to sort it, as some areas in the module break if they get responses in different order
	StdVector<unsigned int> sorted_block_indices;
	BlockQueryComparator comparator;
	comparator.self = this;
	get_sorted_indices(p_blocks, comparator, sorted_block_indices);

	for (unsigned int i = 0; i < sorted_block_indices.size(); ++i) {
		const unsigned int bi = sorted_block_indices[i];
		VoxelStream::VoxelQueryData &q = p_blocks[bi];
		const bool saved = _save_block(q.voxel_buffer, q.position_in_blocks, q.lod_index);
		q.result = saved ? RESULT_BLOCK_FOUND : RESULT_ERROR;
	}
}

int VoxelStreamRegionFiles::get_used_channels_mask() const {
	// Assuming all, since that stream can store anything.
	return VoxelBuffer::ALL_CHANNELS_MASK;
}

VoxelStreamRegionFiles::EmergeResult VoxelStreamRegionFiles::_load_block(
		VoxelBuffer &out_buffer,
		const Vector3i block_pos,
		const uint8_t lod
) {
	ZN_PROFILE_SCOPE();

	MutexLock lock(_mutex);

	if (_directory_path.is_empty()) {
		return EMERGE_OK_FALLBACK;
	}

	if (!_meta_loaded) {
		// TODO This is sub-optimal when loading a terrain from scratch when there hasn't been anything saved yet.
		// It pretty much tries to open the file for every chunk, fails and then returns "OK_FALLBACK", but the
		// repeated IO is wasting time
		const zylann::godot::FileResult load_res = load_meta();
		if (load_res == zylann::godot::FILE_DOES_NOT_EXIST) {
			// No block was ever saved
			return EMERGE_OK_FALLBACK;
		}
		// Fork patch: there can be blocks, so they must not count as missing
		ERR_FAIL_COND_V_MSG(
				load_res != zylann::godot::FILE_OK,
				EMERGE_FAILED,
				String("Could not read {0}: error {1}")
						.format(varray(_directory_path.path_join(META_FILE_NAME), zylann::godot::to_string(load_res)))
		);
	}

	const Vector3i block_size = Vector3iUtil::create(1 << _meta.block_size_po2);
	const Vector3i region_size = Vector3iUtil::create(1 << _meta.region_size_po2);

	CRASH_COND(!_meta_loaded);
	ERR_FAIL_COND_V(lod >= constants::MAX_LOD, EMERGE_FAILED);
	ERR_FAIL_COND_V(block_size != out_buffer.get_size(), EMERGE_FAILED);

	// Configure depths, as they might not be specified in old block data.
	// Regions are expected to contain such depths, and use those in the buffer to know how much data to read.
	for (unsigned int channel_index = 0; channel_index < _meta.channel_depths.size(); ++channel_index) {
		out_buffer.set_channel_depth(channel_index, _meta.channel_depths[channel_index]);
	}

	const Vector3i region_pos = get_region_position_from_blocks(block_pos);

	Error open_error = OK;
	CachedRegion *cache = open_region(region_pos, lod, false, &open_error);
	if (cache == nullptr) {
		return open_error == ERR_FILE_NOT_FOUND ? EMERGE_OK_FALLBACK : EMERGE_FAILED;
	}
	if (!cache->file_exists) {
		return EMERGE_OK_FALLBACK;
	}

	const Vector3i block_rpos = math::wrap(block_pos, region_size);

	const Error err = cache->region.load_block(block_rpos, out_buffer);
	switch (err) {
		case OK:
			return EMERGE_OK;

		case ERR_DOES_NOT_EXIST:
			return EMERGE_OK_FALLBACK;

		default:
			return EMERGE_FAILED;
	}
}

bool VoxelStreamRegionFiles::_save_block(const VoxelBuffer &voxel_buffer, const Vector3i block_pos, const uint8_t lod) {
	ZN_PROFILE_SCOPE();
	using namespace zylann::godot;

	MutexLock lock(_mutex);

	ERR_FAIL_COND_V(_directory_path.is_empty(), false);

	if (!_meta_loaded) {
		// If it's not loaded, always try to load meta file first if it exists already,
		// because we could want to save blocks without reading any
		FileResult load_res = load_meta();
		if (load_res != FILE_OK && load_res != FILE_DOES_NOT_EXIST) {
			// The file is present but there is a problem with it
			String meta_path = _directory_path.path_join(META_FILE_NAME);
			ERR_PRINT(String("Could not read {0}: error {1}")
							  .format(varray(meta_path, zylann::godot::to_string(load_res))));
			return false;
		}
	}

	if (!_meta_saved) {
		// First time we save the meta file, initialize it from the first block format
		for (unsigned int i = 0; i < _meta.channel_depths.size(); ++i) {
			_meta.channel_depths[i] = voxel_buffer.get_channel_depth(i);
		}
		// Fork patch: the depths were not known before
		if (!check_new_meta(_meta)) {
			return false;
		}
		FileResult err = save_meta();
		ERR_FAIL_COND_V(err != FILE_OK, false);
	}

	// Verify format
	const Vector3i block_size = Vector3iUtil::create(1 << _meta.block_size_po2);
	ERR_FAIL_COND_V(voxel_buffer.get_size() != block_size, false);
	for (unsigned int i = 0; i < VoxelBuffer::MAX_CHANNELS; ++i) {
		ERR_FAIL_COND_V(voxel_buffer.get_channel_depth(i) != _meta.channel_depths[i], false);
	}

	const Vector3i region_size = Vector3iUtil::create(1 << _meta.region_size_po2);
	Vector3i region_pos = get_region_position_from_blocks(block_pos);
	Vector3i block_rpos = math::wrap(block_pos, region_size);

	CachedRegion *cache = open_region(region_pos, lod, true);
	ERR_FAIL_COND_V_MSG(cache == nullptr, false, "Could not save region file data");
	const Error save_error = cache->region.save_block(block_rpos, voxel_buffer, _compression_mode);
	ERR_FAIL_COND_V_MSG(save_error != OK, false, "Could not save block to region file");
	return true;
}

String VoxelStreamRegionFiles::get_directory() const {
	MutexLock lock(_mutex);
	return _directory_path;
}

void VoxelStreamRegionFiles::set_directory(String dirpath) {
	MutexLock lock(_mutex);
	if (_directory_path != dirpath) {
		close_all_regions();
		_directory_path = dirpath.strip_edges();
		_meta_loaded = false;
		_meta_saved = false;
		load_meta();
		notify_property_list_changed();
	}
}

namespace {

bool u8_from_json_variant(const Variant &v, uint8_t &i) {
	ERR_FAIL_COND_V(v.get_type() != Variant::INT && v.get_type() != Variant::FLOAT, false);
	int n = v;
	ERR_FAIL_COND_V(n < 0 || n > 255, false);
	// Constructing an `int` first because when compiling with GodotCpp, the conversion isn't working directly
	i = int(v);
	return true;
}

bool u32_from_json_variant(const Variant &v, uint32_t &i) {
	ERR_FAIL_COND_V(v.get_type() != Variant::INT && v.get_type() != Variant::FLOAT, false);
	ERR_FAIL_COND_V(v.operator int64_t() < 0, false);
	i = v;
	return true;
}

bool depth_from_json_variant(Variant &v, VoxelBuffer::Depth &d) {
	uint8_t n;
	ERR_FAIL_COND_V(!u8_from_json_variant(v, n), false);
	ZN_ASSERT_RETURN_V(n < VoxelBuffer::DEPTH_COUNT, false);
	d = (VoxelBuffer::Depth)n;
	return true;
}

} // namespace

zylann::godot::FileResult VoxelStreamRegionFiles::save_meta() {
	using namespace zylann::godot;

	ERR_FAIL_COND_V(_directory_path == "", FILE_CANT_OPEN);

	Dictionary d;
	d["version"] = _meta.version;
	d["block_size_po2"] = _meta.block_size_po2;
	d["region_size_po2"] = _meta.region_size_po2;
	// d["lod_count"] = _meta.lod_count;
	d["sector_size"] = _meta.sector_size;

	Array channel_depths;
	channel_depths.resize(_meta.channel_depths.size());
	for (unsigned int i = 0; i < _meta.channel_depths.size(); ++i) {
		channel_depths[i] = _meta.channel_depths[i];
	}
	d["channel_depths"] = channel_depths;

	const String json_string = JSON::stringify(d, "\t", true);

	// Make sure the directory exists
	{
		const Error err = check_directory_created_with_file_locker(_directory_path);
		if (err != OK) {
			ERR_PRINT("Could not save meta");
			return FILE_CANT_OPEN;
		}
	}

	const String meta_path = _directory_path.path_join(META_FILE_NAME);
	const CharString meta_path_utf8 = meta_path.utf8();

	Error err;
	VoxelFileLockerWrite file_wlock(meta_path_utf8.get_data());
	Ref<FileAccess> f = open_file(meta_path, FileAccess::WRITE, err);
	if (f.is_null()) {
		ERR_PRINT(String("Could not save {0}").format(varray(meta_path)));
		return FILE_CANT_OPEN;
	}

	f->store_string(json_string);
	f.unref();

	// Fork patch: check that it arrived. An incomplete file would keep the next save from trying again.
	f = open_file(meta_path, FileAccess::READ, err);
	if (f.is_null() || get_as_text(**f) != json_string) {
		f.unref();
		DirAccess::remove_absolute(meta_path);
		ERR_PRINT(String("Could not write {0}").format(varray(meta_path)));
		return FILE_CANT_OPEN;
	}

	_meta_saved = true;
	_meta_loaded = true;

	return FILE_OK;
}

namespace {

void migrate_region_meta_data(Dictionary &data) {
	if (data["version"] == Variant(real_t(FORMAT_VERSION_LEGACY_1))) {
		Array depths;
		depths.resize(VoxelBuffer::MAX_CHANNELS);
		for (int i = 0; i < depths.size(); ++i) {
			depths[i] = VoxelBuffer::DEFAULT_CHANNEL_DEPTH;
		}
		data["channel_depths"] = depths;
		data["version"] = FORMAT_VERSION_LEGACY_2;
	}

	if (data["version"] == Variant(real_t(FORMAT_VERSION_LEGACY_2))) {
		// Nothing for the region forest, but indicates region files may be upgraded to v3.
		data["version"] = FORMAT_VERSION;
	}

	// if (data["version"] != Variant(real_t(FORMAT_VERSION))) {
	//  TODO Throw error?
	// }
}

} // namespace

zylann::godot::FileResult VoxelStreamRegionFiles::load_meta() {
	using namespace zylann::godot;

	ERR_FAIL_COND_V(_directory_path == "", FILE_CANT_OPEN);

	// Ensure you cleanup previous world before loading another
	CRASH_COND(_region_cache.size() > 0);

	const String meta_path = _directory_path.path_join(META_FILE_NAME);
	String json_string;

	{
		Error err;
		const CharString meta_path_utf8 = meta_path.utf8();
		VoxelFileLockerRead file_rlock(meta_path_utf8.get_data());
		Ref<FileAccess> f = open_file(meta_path, FileAccess::READ, err);
		if (f.is_null()) {
			// Fork patch: tell both apart, because a file that exists must not be replaced
			return file_exists(meta_path) ? FILE_CANT_OPEN : FILE_DOES_NOT_EXIST;
		}
		if (f->get_length() == 0) {
			// Creating this file failed, for example because the disk was full. There is nothing to lose in it.
			return FILE_DOES_NOT_EXIST;
		}
		json_string = get_as_text(**f);
	}

	// Note: I chose JSON purely for debugging purposes. This file is not meant to be edited by hand.
	// World configuration changes may need a full converter.

	Ref<JSON> json;
	json.instantiate();
	const Error json_err = json->parse(json_string);
	Variant res = json->get_data();
	if (json_err != OK) {
		const String json_err_msg = json->get_error_message();
		const int json_err_line = json->get_error_line();
		ZN_PRINT_ERROR(format("Error when parsing {}: line {}: {}", meta_path, json_err_line, json_err_msg));
		return FILE_INVALID_DATA;
	}

	Dictionary d = res;
	migrate_region_meta_data(d);
	Meta meta;
	ERR_FAIL_COND_V(!u8_from_json_variant(d["version"], meta.version), FILE_INVALID_DATA);
	ERR_FAIL_COND_V(!u8_from_json_variant(d["block_size_po2"], meta.block_size_po2), FILE_INVALID_DATA);
	ERR_FAIL_COND_V(!u8_from_json_variant(d["region_size_po2"], meta.region_size_po2), FILE_INVALID_DATA);
	// ERR_FAIL_COND_V(!u8_from_json_variant(d["lod_count"], meta.lod_count), FILE_INVALID_DATA);
	ERR_FAIL_COND_V(!u32_from_json_variant(d["sector_size"], meta.sector_size), FILE_INVALID_DATA);

	ERR_FAIL_COND_V(meta.version < 0, FILE_INVALID_DATA);

	Array channel_depths_data = d["channel_depths"];
	ERR_FAIL_COND_V(channel_depths_data.size() != VoxelBuffer::MAX_CHANNELS, FILE_INVALID_DATA);
	for (int i = 0; i < channel_depths_data.size(); ++i) {
		ERR_FAIL_COND_V(!depth_from_json_variant(channel_depths_data[i], meta.channel_depths[i]), FILE_INVALID_DATA);
	}

	ERR_FAIL_COND_V(!check_meta(meta), FILE_INVALID_DATA);

	_meta = meta;
	_meta_loaded = true;
	_meta_saved = true;

	return FILE_OK;
}

bool VoxelStreamRegionFiles::check_meta(const Meta &meta) {
	ERR_FAIL_COND_V(meta.block_size_po2 < 1 || meta.block_size_po2 > 8, false);
	ERR_FAIL_COND_V(meta.region_size_po2 < 1 || meta.region_size_po2 > 8, false);
	// ERR_FAIL_COND_V(meta.lod_count <= 0 || meta.lod_count > 32, false);
	ERR_FAIL_COND_V(meta.sector_size <= 0 || meta.sector_size > 65536, false);
	return true;
}

// Fork patch: `check_meta` also accepts what older versions wrote. This tells if new files can have any block that has
// no metadata, whatever its voxels are.
bool VoxelStreamRegionFiles::check_new_meta(const Meta &meta) {
	RegionFormat format;
	format.block_size_po2 = meta.block_size_po2;
	format.channel_depths = meta.channel_depths;
	format.region_size = Vector3iUtil::create(1 << meta.region_size_po2);
	format.sector_size = meta.sector_size;
	const uint64_t block_sectors = format.get_max_sectors_per_block();
	const uint64_t region_sectors = block_sectors * Vector3iUtil::get_volume_u64(format.region_size);
	ERR_FAIL_COND_V_MSG(
			block_sectors > RegionBlockInfo::MAX_SECTOR_COUNT || region_sectors > RegionBlockInfo::MAX_SECTOR_INDEX,
			false,
			String("Region files don't support block_size_po2 {0}, region_size_po2 {1} and sector_size {2} together. A "
				   "block could take {3} sectors, and a region {4}, but only 255 and 16777215 are possible. Use larger "
				   "sectors, or smaller blocks or regions")
					.format(
							varray(meta.block_size_po2,
								   meta.region_size_po2,
								   meta.sector_size,
								   static_cast<int64_t>(block_sectors),
								   static_cast<int64_t>(region_sectors))
					)
	);
	return true;
}

Vector3i VoxelStreamRegionFiles::get_block_position_from_voxels(const Vector3i &origin_in_voxels) const {
	return origin_in_voxels >> _meta.block_size_po2;
}

Vector3i VoxelStreamRegionFiles::get_region_position_from_blocks(const Vector3i &block_position) const {
	return block_position >> _meta.region_size_po2;
}

bool VoxelStreamRegionFiles::close_all_regions() {
	bool success = true;
	for (unsigned int i = 0; i < _region_cache.size(); ++i) {
		CachedRegion *cache = _region_cache[i];
		if (!close_region(cache)) {
			success = false;
		}
		ZN_DELETE(cache);
	}
	_region_cache.clear();
	return success;
}

String VoxelStreamRegionFiles::get_region_file_path(const Vector3i &region_pos, unsigned int lod) const {
	Array a;
	a.resize(5);
	a[0] = lod;
	a[1] = region_pos.x;
	a[2] = region_pos.y;
	a[3] = region_pos.z;
	a[4] = RegionFormat::FILE_EXTENSION;
	return _directory_path.path_join(String("regions/lod{0}/r.{1}.{2}.{3}.{4}").format(a));
}

VoxelStreamRegionFiles::CachedRegion *VoxelStreamRegionFiles::get_region_from_cache(const Vector3i pos, int lod) const {
	// A linear search might be better than a Map data structure,
	// because it's unlikely to have more than about 10 regions cached at a time
	for (unsigned int i = 0; i < _region_cache.size(); ++i) {
		CachedRegion *r = _region_cache[i];
		if (r->position == pos && r->lod == lod) {
			return r;
		}
	}
	return nullptr;
}

VoxelStreamRegionFiles::CachedRegion *VoxelStreamRegionFiles::open_region(
		const Vector3i region_pos,
		unsigned int lod,
		bool create_if_not_found,
		Error *out_error
) {
	ZN_PROFILE_SCOPE();
	if (out_error != nullptr) {
		*out_error = ERR_FILE_CANT_OPEN;
	}
	ERR_FAIL_COND_V(!_meta_loaded, nullptr);
	ZN_ASSERT_RETURN_V(lod < constants::MAX_LOD, nullptr);

	CachedRegion *cached_region = get_region_from_cache(region_pos, lod);
	if (cached_region != nullptr) {
		return cached_region;
	}

	// Fork patch: those that can't be written stay open, so try each only once
	for (size_t attempts = _region_cache.size(); attempts > 0 && _region_cache.size() > _max_open_regions - 1;
		 --attempts) {
		close_oldest_region();
	}
	// Not in cache, we'll have to open or create it

	String fpath = get_region_file_path(region_pos, lod);

	cached_region = ZN_NEW(CachedRegion);

	// Configure format because we might have to create the file, and some old file versions don't embed format
	bool valid_format = false;
	{
		RegionFormat format;
		format.block_size_po2 = _meta.block_size_po2;
		format.channel_depths = _meta.channel_depths;
		// TODO Palette support
		format.has_palette = false;
		format.region_size = Vector3iUtil::create(1 << _meta.region_size_po2);
		format.sector_size = _meta.sector_size;

		valid_format = cached_region->region.set_format(format);
		cached_region->position = region_pos;
		cached_region->lod = lod;
	}

	// Fork patch: a new file in an unsupported format could not be read again
	const Error err = cached_region->region.open(fpath, create_if_not_found && valid_format);

	// Things we could do for optimization:
	// - Cache the fact the file doesn't exist, so we won't need to do a system call to actually check it every time.
	// - No need to read the header again when it has been read once,
	//   we assume no other process will modify region files.

	if (err != OK) {
		ZN_DELETE(cached_region);
		if (out_error != nullptr) {
			*out_error = err;
		}
		if (create_if_not_found || err != ERR_FILE_NOT_FOUND) {
			// Could not create it apparently
			ERR_PRINT(String("Could not open or create region file {0}, error: {1}").format(varray(fpath, err)));
			return nullptr;
		} else {
			// Does not exist, it was probably expected
			return nullptr;
		}
	}

	// Make sure it has correct format
	{
		const RegionFormat &format = cached_region->region.get_format();
		if (format.block_size_po2 != _meta.block_size_po2 //
			|| format.channel_depths != _meta.channel_depths //
			|| format.region_size != Vector3iUtil::create(1 << _meta.region_size_po2) //
			|| format.sector_size != _meta.sector_size) {
			ERR_PRINT("Region file has unexpected format");
			ZN_DELETE(cached_region);
			return nullptr;
		}
	}

	// TODO Debug check to make sure we did not already cache it
	_region_cache.push_back(cached_region);

	cached_region->file_exists = true;
	cached_region->last_opened = Time::get_singleton()->get_ticks_usec();

	return cached_region;
}

// TODO Get rid of to simplify?
bool VoxelStreamRegionFiles::close_region(CachedRegion *region) {
	// This prints an error if it fails
	if (region->region.close() != OK) {
		_closing_failed = true;
		return false;
	}
	return true;
}

void VoxelStreamRegionFiles::close_oldest_region() {
	// Close region assumed to be the least recently used

	if (_region_cache.size() == 0) {
		return;
	}

	int oldest_index = -1;
	uint64_t oldest_time = 0;
	const uint64_t now = Time::get_singleton()->get_ticks_usec();

	for (unsigned int i = 0; i < _region_cache.size(); ++i) {
		const CachedRegion *r = _region_cache[i];
		const uint64_t time = now - r->last_opened;
		if (time >= oldest_time) {
			oldest_time = time;
			oldest_index = i;
		}
	}

	CachedRegion *region = _region_cache[oldest_index];
	if (!region->region.flush()) {
		// Fork patch: only this instance knows where its blocks are. Keep it, so they can be found, and a later flush
		// can write it. Try others first the next time.
		region->last_opened = now;
		return;
	}
	_region_cache.erase(_region_cache.begin() + oldest_index);

	close_region(region);
	ZN_DELETE(region);
}

namespace {

inline int convert_block_coordinate(int p_x, int old_size, int new_size) {
	return math::floordiv(p_x * old_size, new_size);
}

Vector3i convert_block_coordinates(Vector3i pos, Vector3i old_size, Vector3i new_size) {
	return Vector3i(
			convert_block_coordinate(pos.x, old_size.x, new_size.x),
			convert_block_coordinate(pos.y, old_size.y, new_size.y),
			convert_block_coordinate(pos.z, old_size.z, new_size.z)
	);
}

} // namespace

void VoxelStreamRegionFiles::_convert_files(Meta new_meta) {
	using namespace zylann::godot;

	ZN_PRINT_VERBOSE("Converting region files");
	// This can be a very long and slow operation. Better run this in a thread.

	ERR_FAIL_COND(!_meta_saved);
	ERR_FAIL_COND(!_meta_loaded);

	// Fork patch: converting does not change the depths, and `convert_files` can't choose them
	new_meta.channel_depths = _meta.channel_depths;
	if (!check_new_meta(new_meta)) {
		return;
	}

	ERR_FAIL_COND_MSG(!close_all_regions(), "Can't convert region files, because not all of them could be written");

	Ref<VoxelStreamRegionFiles> old_stream;
	old_stream.instantiate();
	// Keep file cache to a minimum for the old stream, we'll query all blocks once anyways
	old_stream->_max_open_regions = MAX(1, FOPEN_MAX);

	struct PositionAndLod {
		Vector3i position;
		uint8_t lod_index;
	};

	StdVector<PositionAndLod> old_region_list;
	const Meta old_meta = _meta;

	// Get list of all regions from the old stream. Fork patch: before renaming its folder, so nothing changes if this
	// fails
	{
		for (unsigned int lod_index = 0; lod_index < constants::MAX_LOD; ++lod_index) {
			const String lod_folder =
					_directory_path.path_join("regions").path_join("lod") + String::num_int64(lod_index);
			const String ext = String(".") + RegionFormat::FILE_EXTENSION;

			Ref<DirAccess> da = open_directory(lod_folder, nullptr);
			if (da.is_null()) {
				continue;
			}

			da->list_dir_begin();

			while (true) {
				String fname = da->get_next();
				if (fname == "") {
					break;
				}
				if (da->current_is_dir()) {
					continue;
				}
				if (fname.ends_with(ext)) {
					PackedStringArray parts = fname.split(".");
					// r.x.y.z.ext
					ERR_FAIL_COND_MSG(
							parts.size() < 5, String("Found invalid region file: '{0}'").format(varray(fname))
					);
					PositionAndLod p;
					p.position.x = parts[1].to_int();
					p.position.y = parts[2].to_int();
					p.position.z = parts[3].to_int();
					p.lod_index = lod_index;
					old_region_list.push_back(p);
				}
			}

			da->list_dir_end();
		}
	}

	// Backup current folder by renaming it, leaving the current name vacant
	String old_dir;
	{
		String base_dir = _directory_path;
		// Fork patch: otherwise the new name would be inside of the folder
		if (base_dir.ends_with("/") && !base_dir.ends_with("://")) {
			base_dir = base_dir.trim_suffix("/");
		}
		int i = 0;
		while (true) {
			if (i == 0) {
				old_dir = base_dir + "_old";
			} else {
				old_dir = base_dir + "_old" + String::num_int64(i);
			}
			if (directory_exists(old_dir) || file_exists(old_dir)) {
				++i;
			} else {
				const Error err = rename_directory(_directory_path, old_dir);
				ERR_FAIL_COND_MSG(
						err != OK,
						String("Failed to rename '{0}' to '{1}', error {2}")
								.format(varray(_directory_path, old_dir, err))
				);
				break;
			}
		}

		old_stream->set_directory(old_dir);
		ZN_PRINT_VERBOSE(format("Data backed up as {}", old_dir));
	}

	_meta = new_meta;
	if (!old_stream->_meta_loaded || save_meta() != FILE_OK) {
		// Fork patch: go back to the state from before. The new folder is empty if it was created.
		_meta = old_meta;
		DirAccess::remove_absolute(_directory_path);
		if (rename_directory(old_dir, _directory_path) != OK) {
			_meta_loaded = false;
			_meta_saved = false;
			ERR_PRINT(String("Can't convert region files. They are now in {0}").format(varray(old_dir)));
			return;
		}
		ERR_PRINT(String("Can't convert region files, because the new files in {0} could not be created")
						  .format(varray(_directory_path)));
		return;
	}

	const Vector3i old_block_size = Vector3iUtil::create(1 << old_meta.block_size_po2);
	const Vector3i new_block_size = Vector3iUtil::create(1 << _meta.block_size_po2);

	const Vector3i old_region_size = Vector3iUtil::create(1 << old_meta.region_size_po2);

	// Fork patch: count what is left out, instead of saving blocks that could not be read as empty blocks
	unsigned int unreadable_region_count = 0;
	unsigned int unreadable_block_count = 0;
	unsigned int unsaved_block_count = 0;

	// Read all blocks from the old stream and write them into the new one

	for (unsigned int i = 0; i < old_region_list.size(); ++i) {
		PositionAndLod region_info = old_region_list[i];

		Error open_error = OK;
		const CachedRegion *old_region =
				old_stream->open_region(region_info.position, region_info.lod_index, false, &open_error);
		if (old_region == nullptr) {
			// Files that end before their first block count as not found
			if (open_error != ERR_FILE_NOT_FOUND) {
				++unreadable_region_count;
			}
			continue;
		}

		ZN_PRINT_VERBOSE(format("Converting region lod{}/{}", region_info.lod_index, region_info.position));

		const unsigned int blocks_count = old_region->region.get_header_block_count();
		for (unsigned int j = 0; j < blocks_count; ++j) {
			if (!old_region->region.has_block(j)) {
				continue;
			}

			VoxelBuffer old_block(VoxelBuffer::ALLOCATOR_POOL);
			old_block.create(old_block_size.x, old_block_size.y, old_block_size.z);

			// Load block from old stream
			Vector3i block_rpos = old_region->region.get_block_position_from_index(j);
			Vector3i block_pos = block_rpos + region_info.position * old_region_size;
			VoxelStream::VoxelQueryData old_block_load_query{
				old_block, //
				block_pos, //
				region_info.lod_index, //
				RESULT_ERROR //
			};
			old_stream->load_voxel_block(old_block_load_query);
			if (old_block_load_query.result != RESULT_BLOCK_FOUND) {
				++unreadable_block_count;
				continue;
			}
			bool saved = true;

			// Save it in the new one
			if (old_block_size == new_block_size) {
				VoxelStream::VoxelQueryData old_block_save_query{
					old_block, //
					block_pos, //
					region_info.lod_index,
					RESULT_ERROR //
				};
				save_voxel_block(old_block_save_query);
				saved = old_block_save_query.result != RESULT_ERROR;

			} else {
				Vector3i new_block_pos = convert_block_coordinates(block_pos, old_block_size, new_block_size);

				VoxelBuffer new_block(VoxelBuffer::ALLOCATOR_POOL);
				// Fork patch: before `create`, because the default values depend on the depths
				new_block.copy_format(old_block);
				new_block.create(new_block_size);

				// TODO Support any size? Assuming cubic blocks here
				if (old_block_size.x < new_block_size.x) {
					Vector3i ratio = new_block_size / old_block_size;
					Vector3i rel = math::wrap(block_pos, ratio);

					// Copy to a sub-area of one block
					VoxelStream::VoxelQueryData new_block_load_query{
						new_block, new_block_pos, region_info.lod_index, RESULT_ERROR
					};
					load_voxel_block(new_block_load_query);
					if (new_block_load_query.result == RESULT_ERROR) {
						// Saving would replace the other blocks that were copied into it
						++unsaved_block_count;
						continue;
					}

					Vector3i dst_pos = rel * old_block.get_size();

					for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
						new_block.copy_channel_from(
								old_block, Vector3i(), old_block.get_size(), dst_pos, channel_index
						);
					}
					new_block.copy_voxel_metadata_in_area(old_block, Box3i(Vector3i(), old_block.get_size()), dst_pos);

					new_block.compress_uniform_channels();
					VoxelStream::VoxelQueryData new_block_save_query{
						new_block, new_block_pos, region_info.lod_index, RESULT_ERROR
					};
					save_voxel_block(new_block_save_query);
					saved = new_block_save_query.result != RESULT_ERROR;

				} else {
					// Copy to multiple blocks
					Vector3i area = old_block_size / new_block_size;
					Vector3i rpos;

					for (rpos.z = 0; rpos.z < area.z; ++rpos.z) {
						for (rpos.x = 0; rpos.x < area.x; ++rpos.x) {
							for (rpos.y = 0; rpos.y < area.y; ++rpos.y) {
								Vector3i src_min = rpos * new_block.get_size();
								Vector3i src_max = src_min + new_block.get_size();

								for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS;
									 ++channel_index) {
									new_block.copy_channel_from(old_block, src_min, src_max, Vector3i(), channel_index);
								}
								new_block.clear_voxel_metadata();
								new_block.copy_voxel_metadata_in_area(
										old_block, Box3i::from_min_max(src_min, src_max), Vector3i()
								);
								new_block.compress_uniform_channels();

								VoxelStream::VoxelQueryData new_block_save_query{
									new_block, new_block_pos + rpos, region_info.lod_index, RESULT_ERROR
								};
								save_voxel_block(new_block_save_query);
								saved = saved && new_block_save_query.result != RESULT_ERROR;
							}
						}
					}
				}
			}

			if (!saved) {
				++unsaved_block_count;
			}
		}
	}

	close_all_regions();

	if (unreadable_region_count > 0 || unreadable_block_count > 0 || unsaved_block_count > 0) {
		ERR_PRINT(String("Not everything was converted: {0} region files and {1} blocks could not be read, {2} blocks "
						 "could not be saved. The files from before are still in {3}")
						  .format(
								  varray(unreadable_region_count,
										 unreadable_block_count,
										 unsaved_block_count,
										 old_stream->_directory_path)
						  ));
	}

	ZN_PRINT_VERBOSE("Done converting region files");
}

Vector3i VoxelStreamRegionFiles::get_region_size() const {
	MutexLock lock(_mutex);
	return Vector3iUtil::create(1 << _meta.region_size_po2);
}

Vector3 VoxelStreamRegionFiles::get_region_size_v() const {
	return get_region_size();
}

int VoxelStreamRegionFiles::get_region_size_po2() const {
	MutexLock lock(_mutex);
	return _meta.region_size_po2;
}

int VoxelStreamRegionFiles::get_block_size_po2() const {
	MutexLock lock(_mutex);
	return _meta.block_size_po2;
}

int VoxelStreamRegionFiles::get_lod_count() const {
	return constants::MAX_LOD;
}

int VoxelStreamRegionFiles::get_sector_size() const {
	MutexLock lock(_mutex);
	return _meta.sector_size;
}

// TODO The following settings are hard to change.
// If files already exist, these settings will be ignored.
// To be applied, files either need to be wiped out or converted, which is a super-heavy operation.
// This can be made easier by adding a button to the inspector to convert existing files just in case

void VoxelStreamRegionFiles::set_region_size_po2(int p_region_size_po2) {
	{
		MutexLock lock(_mutex);
		if (_meta.region_size_po2 == p_region_size_po2) {
			return;
		}
		ERR_FAIL_COND_MSG(
				_meta_loaded, "Can't change existing region size without heavy conversion. Use convert_files()."
		);
		if (!check_setting("region_size_po2", p_region_size_po2, MIN_REGION_SIZE_PO2, MAX_REGION_SIZE_PO2)) {
			return;
		}
		_meta.region_size_po2 = p_region_size_po2;
	}
	emit_changed();
}

void VoxelStreamRegionFiles::set_block_size_po2(int p_block_size_po2) {
	{
		MutexLock lock(_mutex);
		if (_meta.block_size_po2 == p_block_size_po2) {
			return;
		}
		ERR_FAIL_COND_MSG(
				_meta_loaded, "Can't change existing block size without heavy conversion. Use convert_files()."
		);
		if (!check_setting("block_size_po2", p_block_size_po2, MIN_BLOCK_SIZE_PO2, MAX_BLOCK_SIZE_PO2)) {
			return;
		}
		_meta.block_size_po2 = p_block_size_po2;
	}
	emit_changed();
}

void VoxelStreamRegionFiles::set_sector_size(int p_sector_size) {
	{
		MutexLock lock(_mutex);
		if (static_cast<int>(_meta.sector_size) == p_sector_size) {
			return;
		}
		ERR_FAIL_COND_MSG(
				_meta_loaded, "Can't change existing sector size without heavy conversion. Use convert_files()."
		);
		if (!check_setting("sector_size", p_sector_size, MIN_SECTOR_SIZE, MAX_SECTOR_SIZE)) {
			return;
		}
		_meta.sector_size = p_sector_size;
	}
	emit_changed();
}

void VoxelStreamRegionFiles::convert_files(Dictionary d) {
	int block_size_po2 = 0;
	int region_size_po2 = 0;
	int sector_size = 0;
	if (!get_setting(d, "block_size_po2", MIN_BLOCK_SIZE_PO2, MAX_BLOCK_SIZE_PO2, block_size_po2) ||
		!get_setting(d, "region_size_po2", MIN_REGION_SIZE_PO2, MAX_REGION_SIZE_PO2, region_size_po2) ||
		!get_setting(d, "sector_size", MIN_SECTOR_SIZE, MAX_SECTOR_SIZE, sector_size)) {
		return;
	}

	Meta meta;
	meta.version = FORMAT_VERSION;
	meta.block_size_po2 = block_size_po2;
	meta.region_size_po2 = region_size_po2;
	meta.sector_size = sector_size;
	// The first block that is saved chooses them. Until then, check if any depths are possible.
	fill(meta.channel_depths, VoxelBuffer::DEPTH_8_BIT);

	{
		MutexLock lock(_mutex);

		if (!check_new_meta(meta)) {
			return;
		}

		if (!_meta_loaded) {
			const zylann::godot::FileResult load_res = load_meta();
			if (load_res == zylann::godot::FILE_DOES_NOT_EXIST) {
				// New stream, nothing to convert
				_meta = meta;

			} else if (load_res != zylann::godot::FILE_OK) {
				ERR_PRINT(String("Can't convert region files, because {0} could not be read: {1}")
								  .format(varray(META_FILE_NAME, zylann::godot::to_string(load_res))));

			} else {
				// Just opened existing stream
				_convert_files(meta);
			}

		} else {
			// That stream was previously used
			_convert_files(meta);
		}
	}

	emit_changed();
}

bool VoxelStreamRegionFiles::flush() {
	ZN_PROFILE_SCOPE();
	MutexLock lock(_mutex);
	bool success = !_closing_failed;
	_closing_failed = false;
	for (CachedRegion *cr : _region_cache) {
		if (!cr->region.flush()) {
			success = false;
		}
	}
	return success;
}

void VoxelStreamRegionFiles::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_directory", "directory"), &VoxelStreamRegionFiles::set_directory);
	ClassDB::bind_method(D_METHOD("get_directory"), &VoxelStreamRegionFiles::get_directory);

	ClassDB::bind_method(D_METHOD("get_block_size_po2"), &VoxelStreamRegionFiles::get_block_size_po2);
	ClassDB::bind_method(D_METHOD("get_region_size"), &VoxelStreamRegionFiles::get_region_size_v);
	ClassDB::bind_method(D_METHOD("get_region_size_po2"), &VoxelStreamRegionFiles::get_region_size_po2);
	ClassDB::bind_method(D_METHOD("get_sector_size"), &VoxelStreamRegionFiles::get_sector_size);

	ClassDB::bind_method(D_METHOD("set_block_size_po2"), &VoxelStreamRegionFiles::set_block_size_po2);
	ClassDB::bind_method(D_METHOD("set_region_size_po2"), &VoxelStreamRegionFiles::set_region_size_po2);
	ClassDB::bind_method(D_METHOD("set_sector_size"), &VoxelStreamRegionFiles::set_sector_size);

	ClassDB::bind_method(D_METHOD("convert_files", "new_settings"), &VoxelStreamRegionFiles::convert_files);

	ADD_PROPERTY(PropertyInfo(Variant::STRING, "directory", PROPERTY_HINT_DIR), "set_directory", "get_directory");

	ADD_GROUP("Dimensions", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "region_size_po2"), "set_region_size_po2", "get_region_size_po2");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "block_size_po2"), "set_block_size_po2", "get_block_size_po2");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sector_size"), "set_sector_size", "get_sector_size");
}

} // namespace zylann::voxel
