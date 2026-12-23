#include "voxel_light.h"
#include "../util/math/box_bounds_3i.h"
#include "../util/profiling.h"
#include "../util/thread/spatial_lock_3d.h"
#include "voxel_data.h"
#include <cstring>
#include <limits>

namespace zylann::voxel::light {

void copy_without_light(const VoxelBuffer &src, VoxelBuffer &dst) {
	dst.copy_format(src);
	dst.create(src.get_size());
	for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
		if (channel_index != CHANNEL) {
			dst.copy_channel_from(src, channel_index);
		}
	}
	dst.copy_voxel_metadata(src);
}

void LightGrid::create(Box3i blocks_box, unsigned int block_size_po2, SpatialLock3D *lock) {
	_blocks_box = blocks_box;
	_block_size_po2 = block_size_po2;
	_block_size_mask = (1 << block_size_po2) - 1;
	_lock = lock;
	const uint64_t volume = Vector3iUtil::get_volume_u64(blocks_box.size);
	_blocks.clear();
	_blocks.resize(volume);
	_infos.clear();
	_changed.clear();
	_changed.resize(volume, 0);
}

void LightGrid::set_surface_hint(SurfaceHint *hint) {
	_surface_hint = hint;
	_surface_columns.clear();
	if (hint != nullptr) {
		_surface_columns.resize(_blocks_box.size.x * _blocks_box.size.z);
	}
}

int32_t LightGrid::get_surface_height(int x, int z) const {
	const int bx = (x >> _block_size_po2) - _blocks_box.position.x;
	const int bz = (z >> _block_size_po2) - _blocks_box.position.z;
	if (bx < 0 || bz < 0 || bx >= _blocks_box.size.x || bz >= _blocks_box.size.z) {
		return std::numeric_limits<int32_t>::min();
	}
	SurfaceColumn &column = _surface_columns[bx + bz * _blocks_box.size.x];
	const int bs = 1 << _block_size_po2;
	if (!column.fetched) {
		column.fetched = true;
		column.heights.resize(bs * bs);
		column.valid = _surface_hint->get_surface_heights(
				Vector2i(x & ~_block_size_mask, z & ~_block_size_mask), Vector2i(bs, bs), to_span(column.heights)
		);
	}
	if (!column.valid) {
		return std::numeric_limits<int32_t>::min();
	}
	return column.heights[(x & _block_size_mask) + (z & _block_size_mask) * bs];
}

void LightGrid::prepare() {
	ZN_PROFILE_SCOPE();
	const uint64_t volume = uint64_t(1) << (3 * _block_size_po2);
	_infos.clear();
	_infos.resize(_blocks.size());
	unsigned int i = 0;
	_blocks_box.for_each_cell_zxy([this, &i, volume](Vector3i bpos) {
		VoxelBuffer *buffer = _blocks[i].get();
		if (buffer != nullptr && Vector3iUtil::get_volume_u64(buffer->get_size()) == volume) {
			_infos[i].buffer = buffer;
			_infos[i].position = bpos;
		}
		++i;
	});
}

void LightGrid::load(Block &block) const {
	ZN_PROFILE_SCOPE();
	const unsigned int volume = 1 << (3 * _block_size_po2);
	const BoxBounds3i lock_box = BoxBounds3i::from_position(block.position);
	if (_lock != nullptr) {
		_lock->lock_read(lock_box);
	}
	VoxelBuffer &buffer = *block.buffer;
	const auto read_all = [this, &buffer, volume](unsigned int channel, auto &dst) {
		dst.resize(volume);
		for (unsigned int i = 0; i < volume; ++i) {
			const unsigned int y = i & _block_size_mask;
			const unsigned int xz = i >> _block_size_po2;
			dst[i] = buffer.get_voxel(xz & _block_size_mask, y, xz >> _block_size_po2, channel);
		}
	};

	if (buffer.is_uniform(CHANNEL)) {
		block.light_uniform = buffer.get_voxel(Vector3i(), CHANNEL);
	} else {
		Span<const uint8_t> src;
		if (buffer.get_channel_depth(CHANNEL) == VoxelBuffer::DEPTH_8_BIT &&
			buffer.get_channel_as_bytes_read_only(CHANNEL, src) && src.size() == volume) {
			block.light_data.assign(src.data(), src.data() + src.size());
		} else {
			read_all(CHANNEL, block.light_data);
		}
		block.light = block.light_data.data();
	}

	const unsigned int type_channel = VoxelBuffer::CHANNEL_TYPE;
	if (buffer.is_uniform(type_channel)) {
		block.type_uniform = buffer.get_voxel(Vector3i(), type_channel);
	} else {
		Span<const uint8_t> src;
		const VoxelBuffer::Depth depth = buffer.get_channel_depth(type_channel);
		if (depth == VoxelBuffer::DEPTH_16_BIT && buffer.get_channel_as_bytes_read_only(type_channel, src) &&
			src.size() == volume * 2) {
			block.type_data.resize(volume);
			memcpy(block.type_data.data(), src.data(), volume * 2);
		} else if (depth == VoxelBuffer::DEPTH_8_BIT && buffer.get_channel_as_bytes_read_only(type_channel, src) &&
				   src.size() == volume) {
			block.type_data.assign(src.data(), src.data() + src.size());
		} else {
			read_all(type_channel, block.type_data);
		}
		block.types = block.type_data.data();
	}

	if (_lock != nullptr) {
		_lock->unlock_read(lock_box);
	}
	block.loaded = true;
}

// Whether the light of the copy is still the light of the buffer. The block must be locked.
bool LightGrid::has_same_light(const Block &block) const {
	const VoxelBuffer &buffer = *block.buffer;
	if (buffer.get_channel_depth(CHANNEL) != VoxelBuffer::DEPTH_8_BIT) {
		return false;
	}
	const size_t volume = size_t(1) << (3 * _block_size_po2);
	if (buffer.is_uniform(CHANNEL)) {
		const uint8_t v = buffer.get_voxel(Vector3i(), CHANNEL);
		if (block.light == nullptr) {
			return block.light_uniform == v;
		}
		for (size_t i = 0; i < volume; ++i) {
			if (block.light[i] != v) {
				return false;
			}
		}
		return true;
	}
	Span<const uint8_t> src;
	return block.light != nullptr && buffer.get_channel_as_bytes_read_only(CHANNEL, src) && src.size() == volume &&
			memcmp(src.data(), block.light, volume) == 0;
}

void LightGrid::write_back() {
	ZN_PROFILE_SCOPE();
	const unsigned int volume = 1 << (3 * _block_size_po2);
	for (unsigned int i = 0; i < _infos.size(); ++i) {
		if (_changed[i] == 0) {
			continue;
		}
		Block &block = _infos[i];
		ZN_ASSERT_CONTINUE(block.buffer != nullptr && block.loaded);
		const BoxBounds3i lock_box = BoxBounds3i::from_position(block.position);
		if (_lock != nullptr) {
			_lock->lock_write(lock_box);
		}
		if (has_same_light(block)) {
			// Light was removed and came back the same
			_changed[i] = 0;
			if (_lock != nullptr) {
				_lock->unlock_write(lock_box);
			}
			continue;
		}
		VoxelBuffer &buffer = *block.buffer;
		if (buffer.get_channel_depth(CHANNEL) != VoxelBuffer::DEPTH_8_BIT) {
			buffer.set_channel_depth(CHANNEL, VoxelBuffer::DEPTH_8_BIT);
		}
		if (block.light != nullptr) {
			buffer.decompress_channel(CHANNEL);
			Span<uint8_t> dst;
			if (buffer.get_channel_as_bytes(CHANNEL, dst) && dst.size() == volume) {
				memcpy(dst.data(), block.light, volume);
			}
		} else {
			buffer.fill(block.light_uniform, CHANNEL);
		}
		if (_lock != nullptr) {
			_lock->unlock_write(lock_box);
		}
	}
}

void LightGrid::fill_light(Vector3i bpos, uint8_t v) {
	Block *block = get_block(bpos);
	ZN_ASSERT_RETURN(block != nullptr && block->light == nullptr);
	if (block->light_uniform == v) {
		return;
	}
	block->light_uniform = v;
	_changed[Vector3iUtil::get_zxy_index(bpos - _blocks_box.position, _blocks_box.size)] = 1;
}

void LightGrid::get_changed_blocks(StdVector<Vector3i> &out_positions) const {
	unsigned int i = 0;
	_blocks_box.for_each_cell_zxy([this, &i, &out_positions](Vector3i bpos) {
		if (_changed[i] != 0) {
			out_positions.push_back(bpos);
		}
		++i;
	});
}

namespace {

const Vector3i g_directions[6] = {
	Vector3i(1, 0, 0), //
	Vector3i(-1, 0, 0), //
	Vector3i(0, 1, 0), //
	Vector3i(0, -1, 0), //
	Vector3i(0, 0, 1), //
	Vector3i(0, 0, -1), //
};

// Light level reaching a voxel of the given opacity from a neighbor of level `from`.
inline uint8_t propagate(uint8_t from, uint8_t opacity, bool sky_down) {
	if (opacity >= MAX_LEVEL) {
		return 0;
	}
	if (sky_down && from == MAX_LEVEL && opacity == 0) {
		return MAX_LEVEL;
	}
	const uint8_t loss = opacity > 1 ? opacity : 1;
	return from > loss ? from - loss : 0;
}

// Relights one of the two light kinds (sky or block).
class Relighter {
public:
	Relighter(LightGrid &grid, const LightTable &table, bool sky) : _grid(grid), _table(table), _sky(sky) {}

	inline uint8_t get_level(const LightGrid::Ref &ref) const {
		const uint8_t v = _grid.get_light(ref);
		return _sky ? get_sky(v) : get_block(v);
	}

	inline void set_level(const LightGrid::Ref &ref, uint8_t level) {
		const uint8_t v = _grid.get_light(ref);
		const uint8_t nv = _sky ? pack(level, get_block(v)) : pack(get_sky(v), level);
		if (nv != v) {
			_grid.set_light(ref, nv);
		}
	}

	inline uint8_t get_opacity(const LightGrid::Ref &ref) const {
		return _table.get_opacity(_grid.get_type(ref));
	}

	inline uint8_t get_source(Vector3i pos, const LightGrid::Ref &ref) const {
		if (_sky) {
			if (_grid.is_loaded(pos + Vector3i(0, 1, 0)) || !_grid.is_open_sky_above(pos)) {
				return 0;
			}
			// Open sky above
			return propagate(MAX_LEVEL, get_opacity(ref), true);
		}
		return _table.get_emission(_grid.get_type(ref));
	}

	// Highest level the voxel can have given its neighbors and its own emission.
	uint8_t get_support(Vector3i pos, const LightGrid::Ref &ref) const {
		uint8_t support = get_source(pos, ref);
		const uint8_t opacity = get_opacity(ref);
		for (unsigned int di = 0; di < 6; ++di) {
			const Vector3i d = g_directions[di];
			LightGrid::Ref nref;
			if (!_grid.get_ref(pos + d, nref)) {
				continue;
			}
			// Light coming from above goes down
			const uint8_t v = propagate(get_level(nref), opacity, _sky && d.y == 1);
			if (v > support) {
				support = v;
			}
		}
		return support;
	}

	// Clears the voxel and schedules the removal of the light that came from it.
	inline void remove(Vector3i pos, const LightGrid::Ref &ref) {
		const uint8_t level = get_level(ref);
		if (level == 0) {
			return;
		}
		set_level(ref, 0);
		_removal_queue.push_back(Node{ pos, level });
	}

	// Raises the voxel to its own source level, if higher, and schedules spreading from it.
	inline void seed_source(Vector3i pos, const LightGrid::Ref &ref) {
		const uint8_t src = get_source(pos, ref);
		if (src > get_level(ref)) {
			set_level(ref, src);
			_add_queue.push_back(pos);
		}
	}

	// Schedules spreading light from the voxel to its neighbors.
	inline void spread_from(Vector3i pos, const LightGrid::Ref &ref) {
		if (get_level(ref) > 1) {
			_add_queue.push_back(pos);
		}
	}

	void run_removal() {
		ZN_PROFILE_SCOPE();
		for (size_t head = 0; head < _removal_queue.size(); ++head) {
			const Node node = _removal_queue[head];
			for (unsigned int di = 0; di < 6; ++di) {
				const Vector3i d = g_directions[di];
				const Vector3i npos = node.pos + d;
				LightGrid::Ref nref;
				if (!_grid.get_ref(npos, nref)) {
					continue;
				}
				const uint8_t nlevel = get_level(nref);
				if (nlevel == 0) {
					continue;
				}
				const bool sky_down = _sky && d.y == -1 && node.level == MAX_LEVEL && nlevel == MAX_LEVEL;
				if (nlevel < node.level || sky_down) {
					// This neighbor may have been lit from the removed light: clear it too
					set_level(nref, 0);
					_removal_queue.push_back(Node{ npos, nlevel });
					seed_source(npos, nref);
				} else {
					// Lit from elsewhere: it will spread back into the cleared voxels
					_add_queue.push_back(npos);
				}
			}
		}
		_removal_queue.clear();
	}

	void run_addition() {
		ZN_PROFILE_SCOPE();
		for (size_t head = 0; head < _add_queue.size(); ++head) {
			const Vector3i pos = _add_queue[head];
			LightGrid::Ref ref;
			if (!_grid.get_ref(pos, ref)) {
				continue;
			}
			const uint8_t level = get_level(ref);
			if (level <= 1) {
				continue;
			}
			for (unsigned int di = 0; di < 6; ++di) {
				const Vector3i d = g_directions[di];
				const Vector3i npos = pos + d;
				LightGrid::Ref nref;
				if (!_grid.get_ref(npos, nref)) {
					continue;
				}
				const uint8_t v = propagate(level, get_opacity(nref), _sky && d.y == -1);
				if (v > get_level(nref)) {
					set_level(nref, v);
					_add_queue.push_back(npos);
				}
			}
		}
		_add_queue.clear();
	}

	// Whether every voxel of the top layer of `box` gets full sky light from above (open sky, or full sky light in
	// the voxel above), given voxels of opacity 0.
	bool has_full_sky_above(const Box3i &box) const {
		const int top = box.position.y + box.size.y;
		const Vector3i above_bpos = Vector3i(box.position.x, top, box.position.z) >> _grid.get_block_size_po2();
		LightGrid::Block *above = _grid.get_block(above_bpos);
		if (above == nullptr) {
			// Open sky (only if the box is exactly one block wide, so the layer above is that one block), where the
			// surface hint allows it
			for (int z = box.position.z; z < box.position.z + box.size.z; ++z) {
				for (int x = box.position.x; x < box.position.x + box.size.x; ++x) {
					if (!_grid.is_open_sky_above(Vector3i(x, top - 1, z))) {
						return false;
					}
				}
			}
			return true;
		}
		if (above->light == nullptr) {
			return get_sky(above->light_uniform) == MAX_LEVEL;
		}
		for (int z = box.position.z; z < box.position.z + box.size.z; ++z) {
			for (int x = box.position.x; x < box.position.x + box.size.x; ++x) {
				LightGrid::Ref ref;
				if (!_grid.get_ref(Vector3i(x, top, z), ref) || get_level(ref) != MAX_LEVEL) {
					return false;
				}
			}
		}
		return true;
	}

	inline bool has_removals() const {
		return _removal_queue.size() > 0;
	}

private:
	struct Node {
		Vector3i pos;
		uint8_t level;
	};

	LightGrid &_grid;
	const LightTable &_table;
	const bool _sky;
	StdVector<Node> _removal_queue;
	StdVector<Vector3i> _add_queue;
};

template <typename F>
void for_each_shell_cell(const Box3i &box, F f) {
	const Box3i outer = box.padded(1);
	outer.for_each_cell([&box, &f](Vector3i pos) {
		if (!box.contains(pos)) {
			f(pos);
		}
	});
}

} // namespace

void relight_box(LightGrid &grid, Box3i box, const LightTable &table) {
	ZN_PROFILE_SCOPE();

	// Shortcuts for a box that is exactly one block (a block that was just loaded): when the block has no light yet,
	// nothing needs removing; when it is one opaque type, nothing can light it; when it is one transparent type under
	// full sky light, it is all full sky light.
	const unsigned int po2 = grid.get_block_size_po2();
	const int bs = 1 << po2;
	LightGrid::Block *block = nullptr;
	Vector3i bpos;
	if (box.size == Vector3iUtil::create(bs) && (box.position.x & (bs - 1)) == 0 && (box.position.y & (bs - 1)) == 0 &&
		(box.position.z & (bs - 1)) == 0) {
		bpos = box.position >> po2;
		block = grid.get_block(bpos);
	}
	const bool uniform_type = block != nullptr && (block->types == nullptr);
	const uint8_t uniform_opacity = uniform_type ? table.get_opacity(block->type_uniform) : 0;
	const uint8_t uniform_emission = uniform_type ? table.get_emission(block->type_uniform) : 0;

	for (unsigned int kind = 0; kind < 2; ++kind) {
		const bool sky = kind == 0;
		Relighter relighter(grid, table, sky);

		const bool no_light_in_box = block != nullptr && block->light == nullptr &&
				(sky ? get_sky(block->light_uniform) : get_block(block->light_uniform)) == 0;

		// Remove all light in the box, and the light that depended on it
		if (!no_light_in_box) {
			box.for_each_cell([&grid, &relighter](Vector3i pos) {
				LightGrid::Ref ref;
				if (grid.get_ref(pos, ref)) {
					relighter.remove(pos, ref);
				}
			});
			relighter.run_removal();
		}

		// Light the box again, from its own sources and from its surroundings
		const bool dark = uniform_type && uniform_opacity >= MAX_LEVEL && (sky || uniform_emission == 0);
		bool full_sky = false;
		if (sky && no_light_in_box && uniform_type && uniform_opacity == 0) {
			full_sky = relighter.has_full_sky_above(box);
		}
		if (dark) {
			// Light can neither start in it nor enter it
		} else if (full_sky) {
			grid.fill_light(bpos, pack(MAX_LEVEL, get_block(block->light_uniform)));
			// Only the voxels on the faces can light anything around
			const Vector3i last = box.position + box.size - Vector3i(1, 1, 1);
			box.for_each_cell([&grid, &relighter, &box, &last](Vector3i pos) {
				if (pos.x == box.position.x || pos.y == box.position.y || pos.z == box.position.z || pos.x == last.x ||
					pos.y == last.y || pos.z == last.z) {
					LightGrid::Ref ref;
					if (grid.get_ref(pos, ref)) {
						relighter.spread_from(pos, ref);
					}
				}
			});
			for_each_shell_cell(box, [&grid, &relighter](Vector3i pos) {
				LightGrid::Ref ref;
				if (grid.get_ref(pos, ref)) {
					relighter.spread_from(pos, ref);
				}
			});
		} else {
			box.for_each_cell([&grid, &relighter](Vector3i pos) {
				LightGrid::Ref ref;
				if (grid.get_ref(pos, ref)) {
					relighter.seed_source(pos, ref);
				}
			});
			for_each_shell_cell(box, [&grid, &relighter](Vector3i pos) {
				LightGrid::Ref ref;
				if (grid.get_ref(pos, ref)) {
					relighter.spread_from(pos, ref);
				}
			});
		}
		relighter.run_addition();

		// Voxels around the box may hold light that the box no longer gives them. This happens when the box is a
		// block that was just loaded: voxels below it were lit as if under open sky.
		for_each_shell_cell(box, [&grid, &relighter](Vector3i pos) {
			LightGrid::Ref ref;
			if (grid.get_ref(pos, ref) && relighter.get_level(ref) > relighter.get_support(pos, ref)) {
				relighter.remove(pos, ref);
			}
		});
		if (relighter.has_removals()) {
			relighter.run_removal();
			relighter.run_addition();
		}
	}
}

unsigned int get_relight_padding_in_blocks(unsigned int block_size) {
	// Light changes reach at most MAX_LEVEL voxels sideways or up from the box; a few more voxels are read around
	// those (neighbors, and the voxel above to find open sky).
	const unsigned int padding_in_voxels = MAX_LEVEL + 3;
	return (padding_in_voxels + block_size - 1) / block_size;
}

namespace {

struct GeneratorSurfaceHint : SurfaceHint {
	VoxelGenerator *generator = nullptr;

	bool get_surface_heights(Vector2i origin, Vector2i size, Span<int32_t> out_heights) override {
		return generator->get_surface_heights(origin, size, 1, out_heights);
	}
};

} // namespace

bool get_min_loaded_block_y(const VoxelData &data, int &out_min_y) {
	bool found = false;
	int min_y = 0;
	data.for_each_block_position([&found, &min_y](Vector3i bpos) {
		if (!found || bpos.y < min_y) {
			min_y = bpos.y;
			found = true;
		}
	});
	out_min_y = min_y;
	return found;
}

void relight_box(
		VoxelData &data,
		Box3i box,
		const LightTable &table,
		int min_block_y,
		StdVector<Vector3i> &out_changed_blocks,
		const StdUnorderedSet<Vector3i> *unlit_blocks,
		SurfaceHint *surface_hint
) {
	ZN_PROFILE_SCOPE();
	const unsigned int block_size = data.get_block_size();
	Box3i blocks_box = box.downscaled(block_size).padded(get_relight_padding_in_blocks(block_size));
	if (min_block_y < blocks_box.position.y) {
		blocks_box.size.y += blocks_box.position.y - min_block_y;
		blocks_box.position.y = min_block_y;
	}

	LightGrid grid;
	grid.create(blocks_box, data.get_block_size_po2(), &data.get_spatial_lock(0));
	data.get_blocks_with_voxel_data(blocks_box, 0, grid.get_blocks());
	if (unlit_blocks != nullptr && !unlit_blocks->empty()) {
		Span<std::shared_ptr<VoxelBuffer>> blocks = grid.get_blocks();
		unsigned int i = 0;
		blocks_box.for_each_cell_zxy([&blocks, &i, unlit_blocks](Vector3i bpos) {
			if (blocks[i] != nullptr && unlit_blocks->find(bpos) != unlit_blocks->end()) {
				blocks[i].reset();
			}
			++i;
		});
	}

	// Keeps the generator alive while the grid uses it
	Ref<VoxelGenerator> generator;
	GeneratorSurfaceHint generator_hint;
	if (surface_hint == nullptr) {
		generator = data.get_generator();
		if (generator.is_valid()) {
			generator_hint.generator = generator.ptr();
			surface_hint = &generator_hint;
		}
	}
	grid.set_surface_hint(surface_hint);

	// No lock is held while light spreads (see `LightGrid`)
	grid.prepare();
	relight_box(grid, box, table);
	grid.write_back();

	grid.get_changed_blocks(out_changed_blocks);
}

} // namespace zylann::voxel::light
