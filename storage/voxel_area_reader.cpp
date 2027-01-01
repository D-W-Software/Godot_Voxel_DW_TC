#include "voxel_area_reader.h"
#include "../util/math/funcs.h"
#include "../util/profiling.h"
#include <cstring>

namespace zylann::voxel {

bool VoxelIdSet::add(Span<const int32_t> ids) {
	for (const int32_t id : ids) {
		if (id < 0 || id >= static_cast<int32_t>(ID_COUNT)) {
			return false;
		}
		if (contains(id)) {
			continue;
		}
		_bits[id >> 6] |= uint64_t(1) << (id & 63);
		if (_count < MAX_LISTED_IDS) {
			_list[_count] = static_cast<uint16_t>(id);
		}
		++_count;
	}
	return true;
}

namespace {

constexpr unsigned int MAX_BLOCK_SIZE = 16;

// Columns of a column of blocks which have no result yet
struct PendingColumns {
	// For each Z, one bit for each X
	FixedArray<uint32_t, MAX_BLOCK_SIZE> rows;

	void fill(const int min_x, const int min_z, const int max_x, const int max_z) {
		const uint32_t row = (uint32_t(1) << max_x) - (uint32_t(1) << min_x);
		for (int z = 0; z < static_cast<int>(MAX_BLOCK_SIZE); ++z) {
			rows[z] = z >= min_z && z < max_z ? row : 0;
		}
	}

	void clear() {
		zylann::fill(rows, uint32_t(0));
	}

	bool is_empty() const {
		uint32_t any = 0;
		for (const uint32_t row : rows) {
			any |= row;
		}
		return any == 0;
	}

	// `void f(int x, int z)`
	template <typename F>
	static void for_each_in_row(uint32_t row, const int z, F f) {
		for (int x = 0; row != 0; ++x) {
			if ((row & 1) != 0) {
				f(x, z);
			}
			row >>= 1;
		}
	}
};

// Looks at several voxels at once, packed in 64 bits ("lanes"), to skip those that can't match
template <typename T>
struct Lanes {
	static constexpr int COUNT = sizeof(uint64_t) / sizeof(T);
	static constexpr unsigned int BITS = 8 * sizeof(T);
	// 1 in each lane
	static constexpr uint64_t ONES = ~uint64_t(0) / std::numeric_limits<T>::max();
	static constexpr uint64_t HIGHEST_BITS = ONES << (BITS - 1);

	static inline uint64_t load(const T *voxels) {
		uint64_t lanes;
		memcpy(&lanes, voxels, sizeof(lanes));
		return lanes;
	}

	static inline bool are_all_equal(const uint64_t lanes) {
		return lanes == ((lanes << BITS) | (lanes >> (64 - BITS)));
	}

	static inline bool has_zero(const uint64_t lanes) {
		return ((lanes - ONES) & ~lanes & HIGHEST_BITS) != 0;
	}
};

// Tells if none of the voxels match, by comparing them with each ID
template <typename T>
class ListedIdsFilter {
public:
	ListedIdsFilter(const VoxelIdSet &ids) {
		for (const uint16_t id : ids.get_list()) {
			// Voxels can't have IDs that are too large for their type
			if (id <= std::numeric_limits<T>::max()) {
				_ids[_count] = static_cast<T>(id);
				_repeated_ids[_count] = id * Lanes<T>::ONES;
				++_count;
			}
		}
	}

	// Compilers turn this into vector instructions, so this is a lot faster than looking at each column
	inline bool can_skip_all(const T *voxels, const unsigned int count) const {
		T any_match = 0;
		for (unsigned int i = 0; i < _count; ++i) {
			const T id = _ids[i];
			for (unsigned int j = 0; j < count; ++j) {
				any_match |= static_cast<T>(voxels[j] == id);
			}
		}
		return any_match == 0;
	}

	inline bool can_skip(const uint64_t lanes) const {
		for (unsigned int i = 0; i < _count; ++i) {
			if (Lanes<T>::has_zero(lanes ^ _repeated_ids[i])) {
				return false;
			}
		}
		return true;
	}

private:
	FixedArray<T, VoxelIdSet::MAX_LISTED_IDS> _ids;
	FixedArray<uint64_t, VoxelIdSet::MAX_LISTED_IDS> _repeated_ids;
	unsigned int _count = 0;
};

// Tells if none of the voxels match if they all have the same value. Columns are mostly made of such runs.
template <typename T>
class RunFilter {
public:
	RunFilter(const VoxelIdSet &ids) : _ids(ids) {}

	inline bool can_skip_all(const T *voxels, const unsigned int count) const {
		return false;
	}

	inline bool can_skip(const uint64_t lanes) const {
		return Lanes<T>::are_all_equal(lanes) && !_ids.contains(lanes & std::numeric_limits<T>::max());
	}

private:
	const VoxelIdSet &_ids;
};

struct NoFilter {
	template <typename T>
	inline bool can_skip_all(const T *voxels, const unsigned int count) const {
		return false;
	}

	inline bool can_skip(const uint64_t lanes) const {
		return false;
	}
};

// Searches from `max_y` down to `min_y`. Returns `min_y - 1` if there is no match.
template <typename T, typename Filter_T>
int find_top_in_column(
		const T *column,
		const int min_y,
		const int max_y,
		const VoxelIdSet &ids,
		const Filter_T &filter
) {
	int y = max_y;
	while (y >= min_y) {
		const int next_y = y - Lanes<T>::COUNT;
		if (next_y + 1 >= min_y && filter.can_skip(Lanes<T>::load(column + next_y + 1))) {
			y = next_y;
			continue;
		}
		for (const int end_y = math::max(next_y, min_y - 1); y > end_y; --y) {
			if (ids.contains(column[y])) {
				return y;
			}
		}
	}
	return y;
}

// Searches in one block, and removes the columns that get a result.
// `void set_result(int x, int y, int z, uint64_t id)`, with the position relative to the block.
template <typename T, typename Filter_T, typename F>
void find_top_in_block(
		Span<const T> voxels,
		const int block_size,
		const int min_y,
		const int max_y,
		const VoxelIdSet &ids,
		const Filter_T &filter,
		PendingColumns &pending,
		uint64_t *read_voxel_count,
		F set_result
) {
	// Columns with the same Z are next to each other
	const int slice_size = block_size * block_size;
	ZN_ASSERT_RETURN(voxels.size() == static_cast<size_t>(slice_size * block_size));

	for (int z = 0; z < block_size; ++z) {
		uint32_t &row = pending.rows[z];
		if (row == 0) {
			continue;
		}
		const T *slice = voxels.data() + slice_size * z;
		if (filter.can_skip_all(slice, slice_size)) {
			if (read_voxel_count != nullptr) {
				PendingColumns::for_each_in_row(row, z, [&](const int, const int) { //
					*read_voxel_count += max_y - min_y + 1;
				});
			}
			continue;
		}
		PendingColumns::for_each_in_row(row, z, [&](const int x, const int) {
			const T *column = slice + block_size * x;
			const int y = find_top_in_column(column, min_y, max_y, ids, filter);
			if (read_voxel_count != nullptr) {
				*read_voxel_count += max_y - math::max(y, min_y) + 1;
			}
			if (y >= min_y) {
				set_result(x, y, z, column[y]);
				row &= ~(uint32_t(1) << x);
			}
		});
	}
}

// For types of voxels that are common, and can be searched faster
template <typename T, typename F>
void find_top_in_block_fast(
		Span<const T> voxels,
		const int block_size,
		const int min_y,
		const int max_y,
		const VoxelIdSet &ids,
		PendingColumns &pending,
		uint64_t *read_voxel_count,
		F set_result
) {
	if (ids.is_listed()) {
		const ListedIdsFilter<T> filter(ids);
		find_top_in_block(voxels, block_size, min_y, max_y, ids, filter, pending, read_voxel_count, set_result);
	} else {
		const RunFilter<T> filter(ids);
		find_top_in_block(voxels, block_size, min_y, max_y, ids, filter, pending, read_voxel_count, set_result);
	}
}

} // namespace

void find_top_voxels(
		VoxelData &data,
		const Vector3i position,
		const Vector3i size,
		const unsigned int channel,
		const VoxelIdSet &ids,
		Span<int32_t> dst,
		uint64_t *read_voxel_count
) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(channel < VoxelBuffer::MAX_CHANNELS);
	ZN_ASSERT_RETURN(size.x > 0 && size.y > 0 && size.z > 0);
	const int64_t column_count = static_cast<int64_t>(size.x) * size.z;
	ZN_ASSERT_RETURN(dst.size() == 2 * static_cast<size_t>(column_count));

	const auto fill = [&dst](const int32_t height, const int32_t id) {
		for (size_t i = 0; i < dst.size(); i += 2) {
			dst[i] = height;
			dst[i + 1] = id;
		}
	};

	if (ids.is_empty()) {
		fill(TOP_VOXEL_NOT_FOUND, -1);
		return;
	}

	// This locks settings, which must not be done while holding the other locks
	const Box3i bounds = data.get_bounds();
	const Vector3i end = position + size;
	const Vector3i bounds_end = bounds.position + bounds.size;
	const Vector3i min_pos = math::max(position, bounds.position);
	// Exclusive
	const Vector3i max_pos = math::min(end, bounds_end);
	const bool overlaps_bounds = min_pos.x < max_pos.x && min_pos.y < max_pos.y && min_pos.z < max_pos.z;

	// Voxels outside of the bounds are all the same, so they are handled as one piece.
	const bool outside_matches = ids.contains(0);
	if (outside_matches && (!overlaps_bounds || max_pos.y < end.y)) {
		fill(end.y - 1, 0);
		return;
	}
	// Columns next to the bounds
	if (outside_matches) {
		fill(end.y - 1, 0);
	} else {
		fill(TOP_VOXEL_NOT_FOUND, -1);
	}
	if (!overlaps_bounds) {
		return;
	}
	// Result of the columns that have no match within the bounds
	const bool matches_below = outside_matches && position.y < min_pos.y;
	const int32_t below_height = matches_below ? min_pos.y - 1 : TOP_VOXEL_NOT_FOUND;
	const int32_t below_id = matches_below ? 0 : -1;

	const int block_size = data.get_block_size();
	ZN_ASSERT_RETURN(block_size <= static_cast<int>(MAX_BLOCK_SIZE));
	const Vector3i min_bpos = data.voxel_to_block(min_pos);
	const Vector3i max_bpos = data.voxel_to_block(max_pos - Vector3i(1, 1, 1));

	PendingColumns pending;

	Vector3i bpos;
	for (bpos.z = min_bpos.z; bpos.z <= max_bpos.z; ++bpos.z) {
		for (bpos.x = min_bpos.x; bpos.x <= max_bpos.x; ++bpos.x) {
			const Vector3i column_origin = data.block_to_voxel(Vector3i(bpos.x, 0, bpos.z));

			const int min_rx = math::max(min_pos.x - column_origin.x, 0);
			const int min_rz = math::max(min_pos.z - column_origin.z, 0);
			const int max_rx = math::min(max_pos.x - column_origin.x, block_size);
			const int max_rz = math::min(max_pos.z - column_origin.z, block_size);

			pending.fill(min_rx, min_rz, max_rx, max_rz);

			const auto set_result = [&](const int rx, const int rz, const int32_t height, const int32_t id) {
				const size_t dx = column_origin.x + rx - position.x;
				const size_t dz = column_origin.z + rz - position.z;
				const size_t i = 2 * (dx + dz * size.x);
				dst[i] = height;
				dst[i + 1] = id;
			};
			const auto set_all_results = [&](const int32_t height, const int32_t id) {
				for (int z = 0; z < block_size; ++z) {
					PendingColumns::for_each_in_row(pending.rows[z], z, [&](const int rx, const int rz) { //
						set_result(rx, rz, height, id);
					});
				}
				pending.clear();
			};

			for (bpos.y = max_bpos.y; bpos.y >= min_bpos.y && !pending.is_empty(); --bpos.y) {
				const int origin_y = bpos.y * block_size;
				const int min_ry = math::max(min_pos.y - origin_y, 0);
				const int max_ry = math::min(max_pos.y - origin_y, block_size) - 1;

				read_loaded_block(data, bpos, channel, [&](const VoxelBlockView &view) {
					if (view.state == VoxelBlockView::STATE_NOT_LOADED) {
						set_all_results(TOP_VOXEL_NOT_LOADED, -1);
						return;
					}
					if (view.state == VoxelBlockView::STATE_UNIFORM) {
						if (ids.contains(view.uniform_value)) {
							set_all_results(origin_y + max_ry, static_cast<int32_t>(view.uniform_value));
						}
						return;
					}
					const auto set_voxel_result = [&](const int rx, const int ry, const int rz, const uint64_t id) {
						set_result(rx, rz, origin_y + ry, static_cast<int32_t>(id));
					};
					const auto find_fast = [&](const auto voxels) {
						find_top_in_block_fast(
								voxels, block_size, min_ry, max_ry, ids, pending, read_voxel_count, set_voxel_result
						);
					};
					const auto find = [&](const auto voxels) {
						find_top_in_block(
								voxels,
								block_size,
								min_ry,
								max_ry,
								ids,
								NoFilter(),
								pending,
								read_voxel_count,
								set_voxel_result
						);
					};
					switch (view.depth) {
						case VoxelBuffer::DEPTH_8_BIT:
							find_fast(view.bytes);
							break;
						case VoxelBuffer::DEPTH_16_BIT:
							find_fast(view.bytes.reinterpret_cast_to<const uint16_t>());
							break;
						case VoxelBuffer::DEPTH_32_BIT:
							find(view.bytes.reinterpret_cast_to<const uint32_t>());
							break;
						case VoxelBuffer::DEPTH_64_BIT:
							find(view.bytes.reinterpret_cast_to<const uint64_t>());
							break;
						default:
							ZN_PRINT_ERROR("Unknown voxel depth");
							break;
					}
				});
			}

			set_all_results(below_height, below_id);
		}
	}
}

} // namespace zylann::voxel
