#include "path_voxel_reader.h"
#include "../../storage/voxel_data.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/math/vector3i.h"
#include "../../util/profiling.h"
#include <algorithm>
#include <utility>

namespace zylann::voxel {

namespace {

inline size_t get_hash(const Vector3i position) {
	uint32_t h = static_cast<uint32_t>(position.x) * 73856093u;
	h ^= static_cast<uint32_t>(position.y) * 19349663u;
	h ^= static_cast<uint32_t>(position.z) * 83492791u;
	// The table uses the lowest bits
	return h ^ (h >> 15);
}

} // namespace

void PathVoxelReader::start(const VoxelData &data, std::shared_ptr<const PathVoxels> path_voxels) {
	// First, so that nothing of the last search is used if this one can't start
	finish();
	ZN_ASSERT_RETURN(path_voxels != nullptr);
	_path_voxels = std::move(path_voxels);
	_missing_index = static_cast<uint32_t>(_path_voxels->voxels.size()) + 1;
	ZN_ASSERT_RETURN(data.get_block_size() == static_cast<unsigned int>(BLOCK_SIZE));
	_data = &data;
}

void PathVoxelReader::finish() {
	_data = nullptr;
	_path_voxels = nullptr;
	_blocks.clear();
	std::fill(_table.begin(), _table.end(), NO_BLOCK);
	_loaded_block_count = 0;
	_has_last_block = false;
}

size_t PathVoxelReader::get_capacity() const {
	return _blocks.capacity() * sizeof(Block) + _table.capacity() * sizeof(uint32_t) +
			_voxels.capacity() * sizeof(uint32_t);
}

// Gets where the block is in the table, or where to add it. There is always a free slot.
size_t PathVoxelReader::find_slot(const Vector3i block_position) const {
	const size_t mask = _table.size() - 1;
	size_t slot = get_hash(block_position) & mask;
	while (_table[slot] != NO_BLOCK && _blocks[_table[slot]].position != block_position) {
		slot = (slot + 1) & mask;
	}
	return slot;
}

void PathVoxelReader::add_to_table(const uint32_t block_index) {
	if (_blocks.size() * 2 > _table.size()) {
		const size_t new_size = math::max<size_t>(_table.size() * 2, 64);
		_table.clear();
		_table.resize(new_size, NO_BLOCK);
		for (uint32_t i = 0; i < _blocks.size(); ++i) {
			_table[find_slot(_blocks[i].position)] = i;
		}
		return;
	}
	_table[find_slot(_blocks[block_index].position)] = block_index;
}

PathVoxelReader::Block PathVoxelReader::get_block(const Vector3i block_position) {
	if (_has_last_block && _last_block.position == block_position) {
		return _last_block;
	}
	if (_table.size() > 0) {
		const uint32_t block_index = _table[find_slot(block_position)];
		if (block_index != NO_BLOCK) {
			_last_block = _blocks[block_index];
			_has_last_block = true;
			return _last_block;
		}
	}
	_last_block = load_block(block_position);
	_has_last_block = true;
	_blocks.push_back(_last_block);
	add_to_table(static_cast<uint32_t>(_blocks.size() - 1));
	return _last_block;
}

PathVoxelReader::Block PathVoxelReader::load_block(const Vector3i block_position) {
	ZN_PROFILE_SCOPE();

	Block block;
	block.position = block_position;
	block.voxels_index = NO_VOXELS;
	block.has_nearby_costs = false;
	ZN_ASSERT_RETURN_V(_data != nullptr, block);

	const Box3i block_box(block_position * BLOCK_SIZE, Vector3iUtil::create(BLOCK_SIZE));
	Box3i loadable_box = block_box.clipped(_data->get_bounds());
	if (loadable_box.is_empty()) {
		return block;
	}

	const size_t begin = static_cast<size_t>(_loaded_block_count) * BLOCK_VOLUME;
	if (_voxels.size() < begin + BLOCK_VOLUME) {
		_voxels.resize(begin + BLOCK_VOLUME);
	}
	Span<uint32_t> voxels = to_span(_voxels).sub(begin, BLOCK_VOLUME);
	if (!_data->get_voxels_in_box(block_box, _path_voxels->channel, 0, voxels, &_generated_block)) {
		return block;
	}
	// Bounds can change at any time. What was outside of them while reading has no known voxels.
	loadable_box = loadable_box.clipped(_data->get_bounds());
	block.voxels_index = _loaded_block_count;
	++_loaded_block_count;

	const uint32_t other_index = get_other_index();
	for (uint32_t &voxel : voxels) {
		voxel = math::min(voxel, other_index);
	}
	if (loadable_box != block_box) {
		uint32_t i = 0;
		block_box.for_each_cell_zxy([this, &voxels, &i, &loadable_box](const Vector3i pos) {
			if (!loadable_box.contains(pos)) {
				voxels[i] = _missing_index;
			}
			++i;
		});
	}
	if (_path_voxels->has_nearby_costs) {
		for (const uint32_t voxel : voxels) {
			if (voxel != _missing_index && _path_voxels->get_voxel(voxel).nearby_cost > 0) {
				block.has_nearby_costs = true;
				break;
			}
		}
	}
	return block;
}

void PathVoxelReader::read_column(Vector3i pos, unsigned int count, uint32_t *dst) {
	while (count > 0) {
		const Block block = get_block(pos >> BLOCK_SIZE_PO2);
		const Vector3i relative = pos & (BLOCK_SIZE - 1);
		const unsigned int part = math::min(count, static_cast<unsigned int>(BLOCK_SIZE - relative.y));
		if (block.voxels_index == NO_VOXELS) {
			std::fill(dst, dst + part, _missing_index);
		} else {
			const uint32_t *src = _voxels.data() + static_cast<size_t>(block.voxels_index) * BLOCK_VOLUME +
					Vector3iUtil::get_zxy_index(relative, Vector3iUtil::create(BLOCK_SIZE));
			std::copy(src, src + part, dst);
		}
		dst += part;
		count -= part;
		pos.y += static_cast<int>(part);
	}
}

bool PathVoxelReader::has_nearby_costs(const Box3i voxel_box) {
	if (!_path_voxels->has_nearby_costs) {
		return false;
	}
	bool found = false;
	voxel_box.downscaled(BLOCK_SIZE).for_each_cell([this, &found](const Vector3i block_position) {
		found = found || get_block(block_position).has_nearby_costs;
	});
	return found;
}

} // namespace zylann::voxel
