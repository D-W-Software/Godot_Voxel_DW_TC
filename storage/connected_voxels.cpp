#include "connected_voxels.h"
#include "../constants/voxel_constants.h"
#include "../util/containers/std_unordered_map.h"
#include "../util/errors.h"
#include "../util/math/funcs.h"
#include "../util/memory/memory.h"
#include "../util/profiling.h"
#include "voxel_area_reader.h"
#include "voxel_data.h"
#include <cstring>
#include <limits>
#include <utility>

// The search goes through the found voxels in the order in which they were found, and adds their neighbors at the end.
// So distances never decrease, and the first distance of a voxel is the smallest one. Voxels are known by their block
// and their index in it, so most neighbors are found without looking up a block.

namespace zylann::voxel {

namespace {

constexpr int BLOCK_SIZE_PO2 = constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr int BLOCK_SIZE = 1 << BLOCK_SIZE_PO2;
constexpr unsigned int BLOCK_VOLUME = BLOCK_SIZE * BLOCK_SIZE * BLOCK_SIZE;
constexpr uint32_t NO_BLOCK = std::numeric_limits<uint32_t>::max();
constexpr unsigned int SIDE_COUNT = VoxelConnectionTable::SIDE_COUNT;

// Index of a voxel in its block, in ZXY order, is made of 4 bits for each axis. These are the lowest ones of X, Y, Z.
constexpr unsigned int get_axis_shift(const unsigned int axis) {
	return axis == Vector3i::AXIS_X ? BLOCK_SIZE_PO2 : (axis == Vector3i::AXIS_Y ? 0 : 2 * BLOCK_SIZE_PO2);
}

using BlockIds = FixedArray<uint16_t, BLOCK_VOLUME>;

struct Block {
	Vector3i position;
	// Not set if it has no open voxels
	UniquePtr<BlockIds> ids;
	bool is_loaded = true;
	// Indices of the blocks beside it, in the order of sides
	FixedArray<uint32_t, SIDE_COUNT> neighbors;
	// One bit for each voxel that can't be added: those already found, outside of the bounds, or without a valid ID
	FixedArray<uint64_t, BLOCK_VOLUME / 64> closed_voxels;

	inline bool is_closed(const unsigned int index) const {
		return ((closed_voxels[index >> 6] >> (index & 63)) & 1) != 0;
	}

	inline void close(const unsigned int index) {
		closed_voxels[index >> 6] |= uint64_t(1) << (index & 63);
	}

	void close_all() {
		fill(closed_voxels, ~uint64_t(0));
	}
};

// Where a voxel is
struct VoxelAddress {
	uint32_t block_index;
	uint32_t voxel_index;
};

// Copies of the blocks that were needed so far
class BlockCache {
public:
	BlockCache(VoxelData &data, const unsigned int channel, const VoxelConnectionTable &table) :
			_data(data), _bounds(data.get_bounds()), _channel(channel), _table(table) {}

	inline Block &get_block(const uint32_t block_index) {
		return _blocks[block_index];
	}

	inline uint32_t get_id(const Block &block, const unsigned int voxel_index) const {
		return (*block.ids)[voxel_index];
	}

	VoxelAddress get_address(const Vector3i position) {
		VoxelAddress address;
		address.block_index = get_or_load_block(position >> BLOCK_SIZE_PO2);
		address.voxel_index =
				Vector3iUtil::get_zxy_index(position & (BLOCK_SIZE - 1), Vector3iUtil::create(BLOCK_SIZE));
		return address;
	}

	// Can move blocks in memory
	inline VoxelAddress get_neighbor(const VoxelAddress address, const unsigned int side) {
		const unsigned int shift = get_axis_shift(side >> 1);
		const bool is_positive = (side & 1) != 0;
		const uint32_t coordinate = (address.voxel_index >> shift) & (BLOCK_SIZE - 1);
		const uint32_t step = uint32_t(1) << shift;
		const uint32_t last_coordinate = BLOCK_SIZE - 1;

		VoxelAddress neighbor = address;
		if (is_positive) {
			if (coordinate != last_coordinate) {
				neighbor.voxel_index += step;
				return neighbor;
			}
			neighbor.voxel_index -= last_coordinate * step;
		} else {
			if (coordinate != 0) {
				neighbor.voxel_index -= step;
				return neighbor;
			}
			neighbor.voxel_index += last_coordinate * step;
		}
		neighbor.block_index = get_neighbor_block(address.block_index, side);
		return neighbor;
	}

private:
	uint32_t get_neighbor_block(const uint32_t block_index, const unsigned int side) {
		const uint32_t known_index = _blocks[block_index].neighbors[side];
		if (known_index != NO_BLOCK) {
			return known_index;
		}
		Vector3i neighbor_position = _blocks[block_index].position;
		neighbor_position[side >> 1] += (side & 1) != 0 ? 1 : -1;
		const uint32_t neighbor_index = get_or_load_block(neighbor_position);
		_blocks[block_index].neighbors[side] = neighbor_index;
		return neighbor_index;
	}

	uint32_t get_or_load_block(const Vector3i block_position) {
		const uint32_t new_index = static_cast<uint32_t>(_blocks.size());
		const auto inserted = _block_indices.insert({ block_position, new_index });
		if (inserted.second) {
			_blocks.push_back(Block());
			load_block(block_position, _blocks.back());
		}
		return inserted.first->second;
	}

	void load_block(const Vector3i block_position, Block &block) {
		ZN_PROFILE_SCOPE();
		block.position = block_position;
		fill(block.neighbors, NO_BLOCK);

		const Box3i block_box(block_position * BLOCK_SIZE, Vector3iUtil::create(BLOCK_SIZE));
		const Box3i available_box = block_box.clipped(_bounds);
		if (available_box.is_empty()) {
			block.close_all();
			return;
		}
		fill(block.closed_voxels, uint64_t(0));

		// Before the lock, to hold it for a shorter time. What is not used is there for the next block.
		if (_next_ids == nullptr) {
			_next_ids = make_unique_instance<BlockIds>();
		}
		Span<uint16_t> ids = to_span(*_next_ids);

		bool is_mixed = false;
		read_loaded_block(_data, block_position, _channel, [this, &block, &ids, &is_mixed](const VoxelBlockView &view) {
			switch (view.state) {
				case VoxelBlockView::STATE_NOT_LOADED:
					block.is_loaded = false;
					return;
				case VoxelBlockView::STATE_UNIFORM:
					if (!_table.get_voxel(view.uniform_value).belongs) {
						// Very common, such as air
						block.close_all();
						return;
					}
					ids.fill(static_cast<uint16_t>(view.uniform_value));
					break;
				case VoxelBlockView::STATE_MIXED:
					copy_ids(view, ids, block);
					is_mixed = true;
					break;
			}
			block.ids = std::move(_next_ids);
		});

		if (is_mixed && !has_voxel_that_belongs(to_span_const(*block.ids))) {
			// Common beside thin shapes. The next block can use the memory, which is faster than more memory.
			_next_ids = std::move(block.ids);
			block.close_all();
			return;
		}

		if (available_box != block_box) {
			unsigned int i = 0;
			block_box.for_each_cell_zxy([&block, &available_box, &i](const Vector3i position) {
				if (!available_box.contains(position)) {
					block.close(i);
				}
				++i;
			});
		}
	}

	bool has_voxel_that_belongs(Span<const uint16_t> ids) const {
		// Most voxels are the same as those before, so this compares 4 at once
		static constexpr unsigned int GROUP_SIZE = 4;
		static_assert(BLOCK_VOLUME % GROUP_SIZE == 0);
		uint64_t previous_group = 0;
		for (size_t i = 0; i < ids.size(); i += GROUP_SIZE) {
			uint64_t group;
			memcpy(&group, ids.data() + i, sizeof(group));
			if (group == previous_group && i != 0) {
				continue;
			}
			previous_group = group;
			for (size_t j = i; j < i + GROUP_SIZE; ++j) {
				if (_table.get_voxel(ids[j]).belongs) {
					return true;
				}
			}
		}
		return false;
	}

	static void copy_ids(const VoxelBlockView &view, Span<uint16_t> ids, Block &block) {
		switch (view.depth) {
			case VoxelBuffer::DEPTH_8_BIT:
				copy_ids(view.bytes, ids, block);
				break;
			case VoxelBuffer::DEPTH_16_BIT:
				copy_ids(view.bytes.reinterpret_cast_to<const uint16_t>(), ids, block);
				break;
			case VoxelBuffer::DEPTH_32_BIT:
				copy_ids(view.bytes.reinterpret_cast_to<const uint32_t>(), ids, block);
				break;
			case VoxelBuffer::DEPTH_64_BIT:
				copy_ids(view.bytes.reinterpret_cast_to<const uint64_t>(), ids, block);
				break;
			default:
				ZN_PRINT_ERROR("Unknown voxel depth");
				block.close_all();
				break;
		}
	}

	template <typename T>
	static void copy_ids(Span<const T> src, Span<uint16_t> ids, Block &block) {
		ZN_ASSERT_RETURN(src.size() == ids.size());
		for (size_t i = 0; i < ids.size(); ++i) {
			ids[i] = static_cast<uint16_t>(src[i]);
		}
		if constexpr (sizeof(T) > sizeof(uint16_t)) {
			// The format doesn't allow these where the search can be used, but blocks can have them
			for (size_t i = 0; i < ids.size(); ++i) {
				if (src[i] >= VoxelConnectionTable::ID_COUNT) {
					block.close(i);
				}
			}
		}
	}

	VoxelData &_data;
	const Box3i _bounds;
	const unsigned int _channel;
	const VoxelConnectionTable &_table;

	StdVector<Block> _blocks;
	StdUnorderedMap<Vector3i, uint32_t> _block_indices;
	// For the next block. Each has its own memory, because one large vector would be copied when it grows.
	UniquePtr<BlockIds> _next_ids;
};

inline bool is_within_limit(const int32_t value, const int32_t limit) {
	return limit < 0 || value <= limit;
}

inline bool is_within_limits(const Vector3i size, const Vector3i limits) {
	return is_within_limit(size.x, limits.x) && is_within_limit(size.y, limits.y) && is_within_limit(size.z, limits.z);
}

} // namespace

VoxelConnectionTable::VoxelConnectionTable() {
	for (unsigned int i = 0; i < GROUP_COUNT; ++i) {
		connected_groups[i] = uint32_t(1) << i;
	}
}

void find_connected_voxels(
		VoxelData &data,
		const unsigned int channel,
		const Vector3i start,
		const VoxelConnectionTable &table,
		const ConnectedVoxelsLimits &limits,
		ConnectedVoxelsFilter *filter,
		ConnectedVoxels &result
) {
	ZN_PROFILE_SCOPE();
	result = ConnectedVoxels();
	ZN_ASSERT_RETURN(channel < VoxelBuffer::MAX_CHANNELS);
	ZN_ASSERT_RETURN(data.get_block_size() == static_cast<unsigned int>(BLOCK_SIZE));
	result.channel = static_cast<uint8_t>(channel);

	// Checked first, because the box of a block at the end of the range of integers would overflow
	if (!data.get_bounds().contains(start)) {
		result.status = ConnectedVoxels::STATUS_START_DOES_NOT_BELONG;
		return;
	}

	BlockCache blocks(data, channel, table);
	// Of each found voxel
	StdVector<VoxelAddress> addresses;
	Vector3i min_position = start;
	Vector3i max_position = start;

	const auto add_voxel =
			[&](const Vector3i position, const VoxelAddress address, const uint32_t id, const int32_t d) {
				blocks.get_block(address.block_index).close(address.voxel_index);
				addresses.push_back(address);
				result.positions.push_back(position);
				result.ids.push_back(static_cast<uint16_t>(id));
				result.distances.push_back(d);
			};

	const VoxelAddress start_address = blocks.get_address(start);
	{
		const Block &block = blocks.get_block(start_address.block_index);
		if (block.is_closed(start_address.voxel_index)) {
			result.status = ConnectedVoxels::STATUS_START_DOES_NOT_BELONG;
			return;
		}
		if (!block.is_loaded) {
			result.status = ConnectedVoxels::STATUS_NOT_LOADED;
			return;
		}
		const uint32_t start_id = blocks.get_id(block, start_address.voxel_index);
		if (!table.get_voxel(start_id).belongs) {
			result.status = ConnectedVoxels::STATUS_START_DOES_NOT_BELONG;
			return;
		}
		if (limits.max_voxel_count == 0) {
			result.status = ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT;
			return;
		}
		if (!is_within_limits(Vector3i(1, 1, 1), limits.max_size)) {
			result.status = ConnectedVoxels::STATUS_LIMIT_SIZE;
			return;
		}
		add_voxel(start, start_address, start_id, 0);
	}

	const auto add_neighbors = [&](const size_t from_index) -> ConnectedVoxels::Status {
		const VoxelAddress from_address = addresses[from_index];
		const Vector3i from_position = result.positions[from_index];
		const uint32_t from_id = result.ids[from_index];
		const VoxelConnectionTable::Voxel from_voxel = table.get_voxel(from_id);
		const uint32_t allowed_groups = table.connected_groups[from_voxel.group];
		const int32_t distance = result.distances[from_index] + 1;

		for (unsigned int side = 0; side < SIDE_COUNT; ++side) {
			if (((from_voxel.sides >> side) & 1) == 0) {
				continue;
			}
			const VoxelAddress address = blocks.get_neighbor(from_address, side);
			const Block &block = blocks.get_block(address.block_index);
			if (block.is_closed(address.voxel_index)) {
				continue;
			}
			if (!block.is_loaded) {
				return ConnectedVoxels::STATUS_NOT_LOADED;
			}
			const uint32_t id = blocks.get_id(block, address.voxel_index);
			const VoxelConnectionTable::Voxel voxel = table.get_voxel(id);
			const unsigned int opposite_side = side ^ 1;
			// Voxels that don't belong have no sides
			if (((voxel.sides >> opposite_side) & 1) == 0 || ((allowed_groups >> voxel.group) & 1) == 0) {
				continue;
			}
			Vector3i position = from_position;
			position[side >> 1] += (side & 1) != 0 ? 1 : -1;

			if (filter != nullptr) {
				const ConnectedVoxelsFilter::Answer answer = filter->can_connect(from_position, from_id, position, id);
				if (answer == ConnectedVoxelsFilter::ANSWER_FAIL) {
					return ConnectedVoxels::STATUS_CALLBACK_FAILED;
				}
				if (answer == ConnectedVoxelsFilter::ANSWER_REFUSE) {
					continue;
				}
			}
			if (!is_within_limit(static_cast<int32_t>(result.positions.size()) + 1, limits.max_voxel_count)) {
				return ConnectedVoxels::STATUS_LIMIT_VOXEL_COUNT;
			}
			const Vector3i new_min_position = math::min(min_position, position);
			const Vector3i new_max_position = math::max(max_position, position);
			if (!is_within_limits(new_max_position - new_min_position + Vector3i(1, 1, 1), limits.max_size)) {
				return ConnectedVoxels::STATUS_LIMIT_SIZE;
			}
			min_position = new_min_position;
			max_position = new_max_position;
			add_voxel(position, address, id, distance);
		}
		return ConnectedVoxels::STATUS_FINISHED;
	};

	result.status = ConnectedVoxels::STATUS_FINISHED;
	for (size_t i = 0; i < addresses.size() && result.status == ConnectedVoxels::STATUS_FINISHED; ++i) {
		if (!is_within_limit(result.distances[i] + 1, limits.max_distance)) {
			// All that follow are at least as far
			break;
		}
		result.status = add_neighbors(i);
	}
	result.box = Box3i::from_min_max(min_position, max_position + Vector3i(1, 1, 1));
}

} // namespace zylann::voxel
