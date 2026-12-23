#include "voxel_light.h"
#include "../util/math/box_bounds_3i.h"
#include "../util/profiling.h"
#include "../util/thread/spatial_lock_3d.h"
#include "voxel_data.h"
#include <cstring>
#include <limits>

namespace zylann::voxel::light {

Levels get_levels(const VoxelBuffer &buffer, Vector3i pos) {
	return unpack(buffer.get_voxel(pos, CHANNEL), buffer.get_channel_depth(CHANNEL));
}

Levels get_levels(VoxelData &data, Vector3i pos) {
	const Vector3i bpos = data.voxel_to_block(pos);
	// The value and the format must be read under the same lock, lighting tasks can change both
	SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i::from_position(bpos));
	const std::shared_ptr<VoxelBuffer> voxels = data.try_get_block_voxels(bpos);
	if (voxels == nullptr) {
		return Levels();
	}
	return get_levels(*voxels, pos - data.block_to_voxel(bpos));
}

namespace {

inline uint16_t add_color(uint8_t v) {
	const uint8_t level = get_block(v);
	return pack_colored(get_sky(v), pack_rgb(level, level, level));
}

// Copies light in the uncolored format to a buffer where it has the colored format.
void copy_light_with_color(const VoxelBuffer &src, VoxelBuffer &dst) {
	dst.create(src.get_size());
	dst.set_channel_depth(CHANNEL, COLORED_DEPTH);
	Span<const uint8_t> src_values;
	Span<uint16_t> dst_values;
	if (src.is_uniform(CHANNEL) || !src.get_channel_as_bytes_read_only(CHANNEL, src_values)) {
		dst.fill(add_color(src.get_voxel(Vector3i(), CHANNEL)), CHANNEL);
		return;
	}
	dst.decompress_channel(CHANNEL);
	ZN_ASSERT_RETURN(dst.get_channel_data(CHANNEL, dst_values));
	ZN_ASSERT_RETURN(dst_values.size() == src_values.size());
	for (unsigned int i = 0; i < src_values.size(); ++i) {
		dst_values[i] = add_color(src_values[i]);
	}
}

} // namespace

void remove_color(Span<const uint8_t> src_bytes, StdVector<uint8_t> &dst) {
	const Span<const uint16_t> src = src_bytes.reinterpret_cast_to<const uint16_t>();
	dst.resize(src.size());
	for (unsigned int i = 0; i < src.size(); ++i) {
		const Levels levels = unpack(src[i], COLORED_DEPTH);
		dst[i] = pack(levels.sky, levels.get_block());
	}
}

void copy_light_from(VoxelBuffer &dst, const VoxelBuffer &src, Vector3i src_min, Vector3i src_max, Vector3i dst_min) {
	const VoxelBuffer::Depth src_depth = src.get_channel_depth(CHANNEL);
	const VoxelBuffer::Depth dst_depth = dst.get_channel_depth(CHANNEL);
	if (src_depth == COLORED_DEPTH && dst_depth == UNCOLORED_DEPTH) {
		VoxelBuffer colored(VoxelBuffer::ALLOCATOR_POOL);
		copy_light_with_color(dst, colored);
		dst.clear_channel(CHANNEL, 0);
		dst.set_channel_depth(CHANNEL, COLORED_DEPTH);
		dst.copy_channel_from(colored, CHANNEL);
	} else if (src_depth == UNCOLORED_DEPTH && dst_depth == COLORED_DEPTH) {
		VoxelBuffer colored(VoxelBuffer::ALLOCATOR_POOL);
		copy_light_with_color(src, colored);
		dst.copy_channel_from(colored, src_min, src_max, dst_min, CHANNEL);
		return;
	}
	dst.copy_channel_from(src, src_min, src_max, dst_min, CHANNEL);
}

void copy_without_light(const VoxelBuffer &src, VoxelBuffer &dst) {
	dst.create(src.get_size());
	dst.clear_channel(CHANNEL, 0);
	dst.set_channel_depth(CHANNEL, VoxelBuffer::DEFAULT_CHANNEL_DEPTH);
	for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
		if (channel_index != CHANNEL) {
			dst.set_channel_depth(channel_index, src.get_channel_depth(channel_index));
			dst.copy_channel_from(src, channel_index);
		}
	}
	dst.copy_voxel_metadata(src);
}

template <typename Light_T>
void LightGrid<Light_T>::create(Box3i blocks_box, unsigned int block_size_po2, SpatialLock3D *lock) {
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

template <typename Light_T>
void LightGrid<Light_T>::set_surface_hint(SurfaceHint *hint) {
	_surface_hint = hint;
	_surface_columns.clear();
	if (hint != nullptr) {
		_surface_columns.resize(_blocks_box.size.x * _blocks_box.size.z);
	}
}

template <typename Light_T>
int32_t LightGrid<Light_T>::get_surface_height(int x, int z) const {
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

template <typename Light_T>
void LightGrid<Light_T>::prepare() {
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

template <typename Light_T>
void LightGrid<Light_T>::load(Block &block) const {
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

	if (buffer.get_channel_depth(CHANNEL) != DEPTH) {
		// Dark until it is lit again
		block.has_other_format = true;
	} else if (buffer.is_uniform(CHANNEL)) {
		block.light_uniform = buffer.get_voxel(Vector3i(), CHANNEL);
	} else {
		Span<const uint8_t> src;
		if (buffer.get_channel_as_bytes_read_only(CHANNEL, src) && src.size() == volume * sizeof(Light_T)) {
			block.light_data.resize(volume);
			memcpy(block.light_data.data(), src.data(), src.size());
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
template <typename Light_T>
bool LightGrid<Light_T>::has_same_light(const Block &block) const {
	const VoxelBuffer &buffer = *block.buffer;
	if (buffer.get_channel_depth(CHANNEL) != DEPTH) {
		// Darkness is the same in every format
		return block.light == nullptr && block.light_uniform == 0 && buffer.is_uniform(CHANNEL) &&
				buffer.get_voxel(Vector3i(), CHANNEL) == 0;
	}
	const size_t volume = size_t(1) << (3 * _block_size_po2);
	if (buffer.is_uniform(CHANNEL)) {
		const Light_T v = buffer.get_voxel(Vector3i(), CHANNEL);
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
	return block.light != nullptr && buffer.get_channel_as_bytes_read_only(CHANNEL, src) &&
			src.size() == volume * sizeof(Light_T) && memcmp(src.data(), block.light, src.size()) == 0;
}

template <typename Light_T>
void LightGrid<Light_T>::write_back() {
	ZN_PROFILE_SCOPE();
	const unsigned int volume = 1 << (3 * _block_size_po2);
	for (unsigned int i = 0; i < _infos.size(); ++i) {
		Block &block = _infos[i];
		if (_changed[i] == 0 && !block.has_other_format) {
			continue;
		}
		ZN_ASSERT_CONTINUE(block.buffer != nullptr && block.loaded);
		const BoxBounds3i lock_box = BoxBounds3i::from_position(block.position);
		if (_lock != nullptr) {
			_lock->lock_write(lock_box);
		}
		// Light can be removed and come back the same
		_changed[i] = has_same_light(block) ? 0 : 1;
		VoxelBuffer &buffer = *block.buffer;
		if (buffer.get_channel_depth(CHANNEL) != DEPTH) {
			buffer.clear_channel(CHANNEL, 0);
			buffer.set_channel_depth(CHANNEL, DEPTH);
		}
		if (_changed[i] == 0) {
			if (_lock != nullptr) {
				_lock->unlock_write(lock_box);
			}
			continue;
		}
		if (block.light != nullptr) {
			buffer.decompress_channel(CHANNEL);
			Span<uint8_t> dst;
			if (buffer.get_channel_as_bytes(CHANNEL, dst) && dst.size() == volume * sizeof(Light_T)) {
				memcpy(dst.data(), block.light, dst.size());
			}
		} else {
			buffer.fill(block.light_uniform, CHANNEL);
		}
		if (_lock != nullptr) {
			_lock->unlock_write(lock_box);
		}
	}
}

template <typename Light_T>
void LightGrid<Light_T>::fill_light(Vector3i bpos, Light_T v) {
	Block *block = get_block(bpos);
	ZN_ASSERT_RETURN(block != nullptr && block->light == nullptr);
	if (block->light_uniform == v) {
		return;
	}
	block->light_uniform = v;
	_changed[Vector3iUtil::get_zxy_index(bpos - _blocks_box.position, _blocks_box.size)] = 1;
}

template <typename Light_T>
void LightGrid<Light_T>::get_changed_blocks(StdVector<Vector3i> &out_positions) const {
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

// What `Relighter` computes: a part of the light of each voxel, as a `Level`, and the operations on it.

// One level: sky light, or block light without color
template <typename T, unsigned int SHIFT, bool SKY>
struct SingleLevel {
	typedef T Light;
	typedef uint8_t Level;
	static constexpr bool IS_SKY = SKY;

	static inline Level get(Light v) {
		return (v >> SHIFT) & 0xf;
	}

	static inline Light set(Light v, Level level) {
		return (v & ~(0xf << SHIFT)) | (level << SHIFT);
	}

	static inline Level get_emission(const LightTable &table, uint32_t type) {
		return table.get_emission(type);
	}

	static inline Level propagate(Level from, uint8_t opacity, bool sky_down) {
		return light::propagate(from, opacity, sky_down);
	}

	static inline Level max(Level a, Level b) {
		return a > b ? a : b;
	}

	// `a` if it is lower than `b`, otherwise 0
	static inline Level keep_if_lower(Level a, Level b) {
		return a < b ? a : 0;
	}

	// `a` if it is greater than `b`, otherwise 0
	static inline Level keep_if_greater(Level a, Level b) {
		return a > b ? a : 0;
	}

	// `a` if `b` is not 0, otherwise 0
	static inline Level keep_if_nonzero(Level a, Level b) {
		return b != 0 ? a : 0;
	}

	static inline bool can_spread(Level level) {
		return level > 1;
	}
};

// Red, green and blue levels at once, each in its own byte. The operations do the same as those of `SingleLevel` on
// each.
struct ColorLevels {
	typedef uint16_t Light;
	typedef uint32_t Level;
	static constexpr bool IS_SKY = false;

	static constexpr uint32_t ONE = 0x010101;
	static constexpr uint32_t HIGH_BITS = 0x808080;

	static inline Level get(Light v) {
		return ((v & 0xf00) << 8) | ((v & 0xf0) << 4) | (v & 0xf);
	}

	static inline Light set(Light v, Level level) {
		return (v & 0xf000) | ((level >> 8) & 0xf00) | ((level >> 4) & 0xf0) | (level & 0xf);
	}

	static inline Level get_emission(const LightTable &table, uint32_t type) {
		return get(table.get_color(type));
	}

	// Low 7 bits of each byte set where `diff`, which is `(a | HIGH_BITS) - b`, says that a >= b
	static inline uint32_t get_mask(uint32_t diff) {
		const uint32_t m = diff & HIGH_BITS;
		return m - (m >> 7);
	}

	static inline Level propagate(Level from, uint8_t opacity, bool sky_down) {
		if (opacity >= MAX_LEVEL) {
			return 0;
		}
		const uint32_t loss = opacity > 1 ? opacity * ONE : ONE;
		const uint32_t diff = (from | HIGH_BITS) - loss;
		return diff & get_mask(diff);
	}

	static inline Level max(Level a, Level b) {
		const uint32_t mask = get_mask((a | HIGH_BITS) - b);
		return (a & mask) | (b & ~mask);
	}

	static inline Level keep_if_lower(Level a, Level b) {
		return a & ~get_mask((a | HIGH_BITS) - b);
	}

	static inline Level keep_if_greater(Level a, Level b) {
		return a & ~get_mask((b | HIGH_BITS) - a);
	}

	static inline Level keep_if_nonzero(Level a, Level b) {
		return a & get_mask((b | HIGH_BITS) - ONE);
	}

	static inline bool can_spread(Level level) {
		return (level & ~ONE) != 0;
	}
};

// Relights one kind of light: sky light, block light, or the three colors of block light.
template <typename Kind>
class Relighter {
public:
	typedef LightGrid<typename Kind::Light> Grid;
	typedef typename Grid::Ref Ref;
	typedef typename Kind::Level Level;

	Relighter(Grid &grid, const LightTable &table) : _grid(grid), _table(table) {}

	inline Level get_level(const Ref &ref) const {
		return Kind::get(_grid.get_light(ref));
	}

	inline void set_level(const Ref &ref, Level level) {
		const typename Kind::Light v = _grid.get_light(ref);
		const typename Kind::Light nv = Kind::set(v, level);
		if (nv != v) {
			_grid.set_light(ref, nv);
		}
	}

	inline uint8_t get_opacity(const Ref &ref) const {
		return _table.get_opacity(_grid.get_type(ref));
	}

	inline Level get_source(Vector3i pos, const Ref &ref) const {
		if constexpr (Kind::IS_SKY) {
			if (_grid.is_loaded(pos + Vector3i(0, 1, 0)) || !_grid.is_open_sky_above(pos)) {
				return 0;
			}
			// Open sky above
			return Kind::propagate(MAX_LEVEL, get_opacity(ref), true);
		} else {
			return Kind::get_emission(_table, _grid.get_type(ref));
		}
	}

	// Highest level the voxel can have given its neighbors and its own emission.
	Level get_support(Vector3i pos, const Ref &ref) const {
		Level support = get_source(pos, ref);
		const uint8_t opacity = get_opacity(ref);
		for (unsigned int di = 0; di < 6; ++di) {
			const Vector3i d = g_directions[di];
			Ref nref;
			if (!_grid.get_ref(pos + d, nref)) {
				continue;
			}
			// Light coming from above goes down
			support = Kind::max(support, Kind::propagate(get_level(nref), opacity, Kind::IS_SKY && d.y == 1));
		}
		return support;
	}

	// Clears the voxel and schedules the removal of the light that came from it.
	inline void remove(Vector3i pos, const Ref &ref) {
		const Level level = get_level(ref);
		if (level == 0) {
			return;
		}
		set_level(ref, 0);
		_removal_queue.push_back(Node{ pos, level });
	}

	// Removes the light that the voxel gets neither from its neighbors nor from itself.
	inline void remove_unsupported(Vector3i pos, const Ref &ref) {
		const Level level = get_level(ref);
		if (level == 0) {
			return;
		}
		const Level unsupported = Kind::keep_if_greater(level, get_support(pos, ref));
		if (unsupported != 0) {
			set_level(ref, level - unsupported);
			_removal_queue.push_back(Node{ pos, unsupported });
		}
	}

	// Raises the voxel to its own source level, if higher, and schedules spreading from it.
	inline void seed_source(Vector3i pos, const Ref &ref) {
		const Level level = get_level(ref);
		const Level raised = Kind::max(level, get_source(pos, ref));
		if (raised != level) {
			set_level(ref, raised);
			_add_queue.push_back(pos);
		}
	}

	// Schedules spreading light from the voxel to its neighbors.
	inline void spread_from(Vector3i pos, const Ref &ref) {
		if (Kind::can_spread(get_level(ref))) {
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
				Ref nref;
				if (!_grid.get_ref(npos, nref)) {
					continue;
				}
				const Level nlevel = get_level(nref);
				if (nlevel == 0) {
					continue;
				}
				const bool sky_down = Kind::IS_SKY && d.y == -1 && node.level == MAX_LEVEL && nlevel == MAX_LEVEL;
				const Level removed = sky_down ? nlevel : Kind::keep_if_lower(nlevel, node.level);
				const Level kept = nlevel - removed;
				if (removed != 0) {
					// This neighbor may have been lit from the removed light: clear it too
					set_level(nref, kept);
					_removal_queue.push_back(Node{ npos, removed });
					seed_source(npos, nref);
				}
				if (Kind::keep_if_nonzero(kept, node.level) != 0) {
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
			Ref ref;
			if (!_grid.get_ref(pos, ref)) {
				continue;
			}
			const Level level = get_level(ref);
			if (!Kind::can_spread(level)) {
				continue;
			}
			for (unsigned int di = 0; di < 6; ++di) {
				const Vector3i d = g_directions[di];
				const Vector3i npos = pos + d;
				Ref nref;
				if (!_grid.get_ref(npos, nref)) {
					continue;
				}
				const Level nlevel = get_level(nref);
				const Level raised =
						Kind::max(nlevel, Kind::propagate(level, get_opacity(nref), Kind::IS_SKY && d.y == -1));
				if (raised != nlevel) {
					set_level(nref, raised);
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
		typename Grid::Block *above = _grid.get_block(above_bpos);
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
			return Kind::get(above->light_uniform) == MAX_LEVEL;
		}
		for (int z = box.position.z; z < box.position.z + box.size.z; ++z) {
			for (int x = box.position.x; x < box.position.x + box.size.x; ++x) {
				Ref ref;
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
		Level level;
	};

	Grid &_grid;
	const LightTable &_table;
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

template <typename Kind>
void relight_box_kind(LightGrid<typename Kind::Light> &grid, Box3i box, const LightTable &table) {
	typedef LightGrid<typename Kind::Light> Grid;
	typedef typename Grid::Ref Ref;
	constexpr bool sky = Kind::IS_SKY;

	// Shortcuts for a box that is exactly one block (a block that was just loaded): when the block has no light yet,
	// nothing needs removing; when it is one opaque type, nothing can light it; when it is one transparent type under
	// full sky light, it is all full sky light.
	const unsigned int po2 = grid.get_block_size_po2();
	const int bs = 1 << po2;
	typename Grid::Block *block = nullptr;
	Vector3i bpos;
	if (box.size == Vector3iUtil::create(bs) && (box.position.x & (bs - 1)) == 0 && (box.position.y & (bs - 1)) == 0 &&
		(box.position.z & (bs - 1)) == 0) {
		bpos = box.position >> po2;
		block = grid.get_block(bpos);
	}
	const bool uniform_type = block != nullptr && (block->types == nullptr);
	const uint8_t uniform_opacity = uniform_type ? table.get_opacity(block->type_uniform) : 0;
	Relighter<Kind> relighter(grid, table);

	const bool no_light_in_box = block != nullptr && block->light == nullptr && Kind::get(block->light_uniform) == 0;

	// Remove all light in the box, and the light that depended on it
	if (!no_light_in_box) {
		box.for_each_cell([&grid, &relighter](Vector3i pos) {
			Ref ref;
			if (grid.get_ref(pos, ref)) {
				relighter.remove(pos, ref);
			}
		});
		relighter.run_removal();
	}

	// Light the box again, from its own sources and from its surroundings
	const bool dark = uniform_type && uniform_opacity >= MAX_LEVEL &&
			(sky || Kind::get_emission(table, block->type_uniform) == 0);
	bool full_sky = false;
	if (sky && no_light_in_box && uniform_type && uniform_opacity == 0) {
		full_sky = relighter.has_full_sky_above(box);
	}
	if (dark) {
		// Light can neither start in it nor enter it
	} else if (full_sky) {
		grid.fill_light(bpos, Kind::set(block->light_uniform, MAX_LEVEL));
		// Only the voxels on the faces can light anything around
		const Vector3i last = box.position + box.size - Vector3i(1, 1, 1);
		box.for_each_cell([&grid, &relighter, &box, &last](Vector3i pos) {
			if (pos.x == box.position.x || pos.y == box.position.y || pos.z == box.position.z || pos.x == last.x ||
				pos.y == last.y || pos.z == last.z) {
				Ref ref;
				if (grid.get_ref(pos, ref)) {
					relighter.spread_from(pos, ref);
				}
			}
		});
		for_each_shell_cell(box, [&grid, &relighter](Vector3i pos) {
			Ref ref;
			if (grid.get_ref(pos, ref)) {
				relighter.spread_from(pos, ref);
			}
		});
	} else {
		box.for_each_cell([&grid, &relighter](Vector3i pos) {
			Ref ref;
			if (grid.get_ref(pos, ref)) {
				relighter.seed_source(pos, ref);
			}
		});
		for_each_shell_cell(box, [&grid, &relighter](Vector3i pos) {
			Ref ref;
			if (grid.get_ref(pos, ref)) {
				relighter.spread_from(pos, ref);
			}
		});
	}
	relighter.run_addition();

	// Voxels around the box may hold light that the box no longer gives them. This happens when the box is a
	// block that was just loaded: voxels below it were lit as if under open sky.
	for_each_shell_cell(box, [&grid, &relighter](Vector3i pos) {
		Ref ref;
		if (grid.get_ref(pos, ref)) {
			relighter.remove_unsupported(pos, ref);
		}
	});
	if (relighter.has_removals()) {
		relighter.run_removal();
		relighter.run_addition();
	}
}

} // namespace

template <typename Light_T>
void relight_box(LightGrid<Light_T> &grid, Box3i box, const LightTable &table) {
	ZN_PROFILE_SCOPE();
	if constexpr (sizeof(Light_T) == sizeof(uint8_t)) {
		relight_box_kind<SingleLevel<uint8_t, 4, true>>(grid, box, table);
		relight_box_kind<SingleLevel<uint8_t, 0, false>>(grid, box, table);
	} else {
		relight_box_kind<SingleLevel<uint16_t, 12, true>>(grid, box, table);
		relight_box_kind<ColorLevels>(grid, box, table);
	}
}

template class LightGrid<uint8_t>;
template class LightGrid<uint16_t>;
template void relight_box(LightGrid<uint8_t> &grid, Box3i box, const LightTable &table);
template void relight_box(LightGrid<uint16_t> &grid, Box3i box, const LightTable &table);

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

namespace {

template <typename Light_T>
void relight_data_box(
		VoxelData &data,
		Box3i box,
		const LightTable &table,
		int min_block_y,
		StdVector<Vector3i> &out_changed_blocks,
		const StdUnorderedSet<Vector3i> *unlit_blocks,
		SurfaceHint *surface_hint
) {
	const unsigned int block_size = data.get_block_size();
	Box3i blocks_box = box.downscaled(block_size).padded(get_relight_padding_in_blocks(block_size));
	if (min_block_y < blocks_box.position.y) {
		blocks_box.size.y += blocks_box.position.y - min_block_y;
		blocks_box.position.y = min_block_y;
	}

	LightGrid<Light_T> grid;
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

} // namespace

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
	if (table.colored) {
		relight_data_box<uint16_t>(data, box, table, min_block_y, out_changed_blocks, unlit_blocks, surface_hint);
	} else {
		relight_data_box<uint8_t>(data, box, table, min_block_y, out_changed_blocks, unlit_blocks, surface_hint);
	}
}

} // namespace zylann::voxel::light
