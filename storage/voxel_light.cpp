#include "voxel_light.h"
#include "../util/math/box_bounds_3i.h"
#include "../util/profiling.h"
#include "../util/thread/spatial_lock_3d.h"
#include "voxel_data.h"

namespace zylann::voxel::light {

void LightGrid::create(Box3i blocks_box, unsigned int block_size_po2) {
	_blocks_box = blocks_box;
	_block_size_po2 = block_size_po2;
	_block_size_mask = (1 << block_size_po2) - 1;
	const uint64_t volume = Vector3iUtil::get_volume_u64(blocks_box.size);
	_blocks.clear();
	_blocks.resize(volume);
	_changed.clear();
	_changed.resize(volume, 0);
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
			if (_grid.is_loaded(pos + Vector3i(0, 1, 0))) {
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
	for (unsigned int kind = 0; kind < 2; ++kind) {
		Relighter relighter(grid, table, kind == 0);

		// Remove all light in the box, and the light that depended on it
		box.for_each_cell([&grid, &relighter](Vector3i pos) {
			LightGrid::Ref ref;
			if (grid.get_ref(pos, ref)) {
				relighter.remove(pos, ref);
			}
		});
		relighter.run_removal();

		// Light the box again, from its own sources and from its surroundings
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
		StdVector<Vector3i> &out_changed_blocks
) {
	ZN_PROFILE_SCOPE();
	const unsigned int block_size = data.get_block_size();
	Box3i blocks_box = box.downscaled(block_size).padded(get_relight_padding_in_blocks(block_size));
	if (min_block_y < blocks_box.position.y) {
		blocks_box.size.y += blocks_box.position.y - min_block_y;
		blocks_box.position.y = min_block_y;
	}

	LightGrid grid;
	grid.create(blocks_box, data.get_block_size_po2());
	data.get_blocks_with_voxel_data(blocks_box, 0, grid.get_blocks());

	{
		SpatialLock3D::Write wlock(
				data.get_spatial_lock(0), BoxBounds3i::from_position_size(blocks_box.position, blocks_box.size)
		);
		relight_box(grid, box, table);
	}

	grid.get_changed_blocks(out_changed_blocks);
}

} // namespace zylann::voxel::light
