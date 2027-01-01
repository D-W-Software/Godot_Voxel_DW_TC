#include "unreadable_blocks.h"
#include "../util/io/log.h"
#include "../util/math/funcs.h"
#include "../util/string/format.h"

namespace zylann::voxel {

bool UnreadableBlocks::add_failure(const Vector3i position, const uint64_t now) {
	const auto p = _blocks.insert({ position, Block() });
	Block &block = p.first->second;
	if (block.waiting) {
		return false;
	}
	block.waiting = true;
	block.next_time = now + block.next_delay;
	block.next_delay = math::min(block.next_delay * 2, MAX_DELAY_MSEC);
	return p.second;
}

void UnreadableBlocksReport::add(const Vector3i position, const uint8_t lod_index) {
	if (_count == 0) {
		_example_position = position;
		_example_lod_index = lod_index;
	}
	++_count;
}

bool UnreadableBlocksReport::process(const uint64_t now) {
	if (_count == 0 || now < _next_time) {
		return false;
	}
	ZN_PRINT_ERROR(format(
			"Blocks could not be read from the stream: {}, for example {} at LOD {}. They stay unloaded, and are "
			"read again after a while.",
			_count,
			_example_position,
			static_cast<int>(_example_lod_index)
	));
	_count = 0;
	_next_time = now + MIN_INTERVAL_MSEC;
	return true;
}

} // namespace zylann::voxel
