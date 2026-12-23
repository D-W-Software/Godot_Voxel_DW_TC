#include "test_voxel_light.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../util/godot/classes/rendering_server.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"
#include <algorithm>

namespace zylann::voxel::tests {

namespace {

enum TestType {
	AIR = 0,
	STONE = 1,
	TORCH = 2,
	LEAVES = 3,
};

const uint8_t TORCH_LEVEL = 14;

light::LightTable make_test_light_table() {
	light::LightTable table;
	table.emission = { 0, 0, TORCH_LEVEL, 0 };
	table.opacity = { 0, 15, 0, 1 };
	return table;
}

// Surface heights for the tests: `height_low_x` in columns with X < `split_x`, `height_high_x` in the others.
struct TestSurfaceHint : light::SurfaceHint {
	int height_low_x = 0;
	int height_high_x = 0;
	int split_x = 0;
	// False: behaves like a generator without the hook
	bool give_hint = true;

	bool get_surface_heights(Vector2i origin, Vector2i size, Span<int32_t> out_heights) override {
		if (!give_hint) {
			return false;
		}
		for (int dz = 0; dz < size.y; ++dz) {
			for (int dx = 0; dx < size.x; ++dx) {
				out_heights[dx + dz * size.x] = origin.x + dx < split_x ? height_low_x : height_high_x;
			}
		}
		return true;
	}

	bool is_open_sky_above(Vector3i pos) {
		int32_t h = 0;
		if (!get_surface_heights(Vector2i(pos.x, pos.z), Vector2i(1, 1), Span<int32_t>(&h, 1))) {
			return true;
		}
		return pos.y >= h;
	}
};

// A few loaded blocks of a VoxelData, with a brute-force reference lighting to compare against.
struct TestWorld {
	VoxelData data;
	light::LightTable table = make_test_light_table();
	StdVector<std::pair<Vector3i, std::shared_ptr<VoxelBuffer>>> blocks;
	TestSurfaceHint *surface_hint = nullptr;
	// Blocks the last relight reported as changed
	StdVector<Vector3i> changed_blocks;

	int block_size() const {
		return data.get_block_size();
	}

	// Loads a block without lighting it.
	void add_block(Vector3i bpos, int type) {
		std::shared_ptr<VoxelBuffer> buffer = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		buffer->create(Vector3iUtil::create(block_size()));
		buffer->fill(type, VoxelBuffer::CHANNEL_TYPE);
		VoxelDataBlock block(buffer, 0);
		ZN_TEST_ASSERT(data.try_set_block(bpos, block));
		blocks.push_back({ bpos, buffer });
	}

	// Lights a block the way a terrain does after loading it.
	void light_block(Vector3i bpos) {
		relight(Box3i(bpos * block_size(), Vector3iUtil::create(block_size())));
	}

	void relight(Box3i box) {
		int min_y = 0;
		ZN_TEST_ASSERT(light::get_min_loaded_block_y(data, min_y));
		changed_blocks.clear();
		light::relight_box(data, box, table, min_y, changed_blocks, nullptr, surface_hint);
	}

	VoxelBuffer *get_buffer(Vector3i pos, Vector3i &rpos) const {
		const int bs = block_size();
		const Vector3i bpos = math::floordiv(pos, bs);
		for (const auto &p : blocks) {
			if (p.first == bpos) {
				rpos = pos - bpos * bs;
				return p.second.get();
			}
		}
		return nullptr;
	}

	void set_type(Vector3i pos, int type) {
		Vector3i rpos;
		VoxelBuffer *buffer = get_buffer(pos, rpos);
		ZN_TEST_ASSERT(buffer != nullptr);
		buffer->set_voxel(type, rpos, VoxelBuffer::CHANNEL_TYPE);
	}

	void fill_box(Box3i box, int type) {
		box.for_each_cell([this, type](Vector3i pos) { set_type(pos, type); });
	}

	// Edits like VoxelTool would: change voxels, then relight the edited box.
	void edit(Vector3i pos, int type) {
		set_type(pos, type);
		relight(Box3i(pos, Vector3i(1, 1, 1)));
	}

	uint8_t get_light(Vector3i pos) const {
		Vector3i rpos;
		const VoxelBuffer *buffer = get_buffer(pos, rpos);
		ZN_TEST_ASSERT_V(buffer != nullptr, 0);
		return buffer->get_voxel(rpos, light::CHANNEL);
	}

	uint8_t sky(Vector3i pos) const {
		return light::get_sky(get_light(pos));
	}

	uint8_t block(Vector3i pos) const {
		return light::get_block(get_light(pos));
	}

	StdVector<uint8_t> get_block_light(const VoxelBuffer &buffer) const {
		StdVector<uint8_t> levels;
		Box3i(Vector3i(), buffer.get_size()).for_each_cell([&levels, &buffer](Vector3i pos) {
			levels.push_back(buffer.get_voxel(pos, light::CHANNEL));
		});
		return levels;
	}

	// Edits a voxel and checks that the blocks reported as changed are exactly those whose light is different.
	// Returns how many there are.
	unsigned int edit_and_check_changed_blocks(Vector3i pos, int type) {
		StdVector<StdVector<uint8_t>> light_before;
		for (const auto &p : blocks) {
			light_before.push_back(get_block_light(*p.second));
		}
		edit(pos, type);
		unsigned int count = 0;
		for (unsigned int i = 0; i < blocks.size(); ++i) {
			const bool changed = get_block_light(*blocks[i].second) != light_before[i];
			const bool reported =
					std::find(changed_blocks.begin(), changed_blocks.end(), blocks[i].first) != changed_blocks.end();
			ZN_TEST_ASSERT_V(changed == reported, 0);
			count += changed ? 1 : 0;
		}
		ZN_TEST_ASSERT_V(changed_blocks.size() == count, 0);
		return count;
	}

	// Computes light from scratch by relaxation and checks every loaded voxel against it.
	void check_against_reference() const {
		Box3i bounds;
		for (unsigned int i = 0; i < blocks.size(); ++i) {
			const Box3i b(blocks[i].first * block_size(), Vector3iUtil::create(block_size()));
			if (i == 0) {
				bounds = b;
			} else {
				const Vector3i bmin = math::min(bounds.position, b.position);
				const Vector3i bmax = math::max(bounds.position + bounds.size, b.position + b.size);
				bounds = Box3i::from_min_max(bmin, bmax);
			}
		}
		const uint64_t volume = Vector3iUtil::get_volume_u64(bounds.size);
		StdVector<uint8_t> loaded;
		StdVector<uint8_t> types;
		loaded.resize(volume, 0);
		types.resize(volume, 0);
		bounds.for_each_cell([&](Vector3i pos) {
			Vector3i rpos;
			const VoxelBuffer *buffer = get_buffer(pos, rpos);
			const unsigned int i = Vector3iUtil::get_zxy_index(pos - bounds.position, bounds.size);
			if (buffer != nullptr) {
				loaded[i] = 1;
				types[i] = buffer->get_voxel(rpos, VoxelBuffer::CHANNEL_TYPE);
			}
		});

		auto index_of = [&bounds, &loaded](Vector3i pos, unsigned int &i) {
			if (!bounds.contains(pos)) {
				return false;
			}
			i = Vector3iUtil::get_zxy_index(pos - bounds.position, bounds.size);
			return loaded[i] != 0;
		};

		auto propagate = [](int from, int opacity, bool sky_down) {
			if (opacity >= 15) {
				return 0;
			}
			if (sky_down && from == 15 && opacity == 0) {
				return 15;
			}
			return from - (opacity > 1 ? opacity : 1) > 0 ? from - (opacity > 1 ? opacity : 1) : 0;
		};

		const Vector3i dirs[6] = { Vector3i(1, 0, 0),  Vector3i(-1, 0, 0), Vector3i(0, 1, 0),
								   Vector3i(0, -1, 0), Vector3i(0, 0, 1),  Vector3i(0, 0, -1) };

		for (unsigned int kind = 0; kind < 2; ++kind) {
			const bool is_sky = kind == 0;
			StdVector<uint8_t> levels;
			levels.resize(volume, 0);
			bool changed = true;
			while (changed) {
				changed = false;
				bounds.for_each_cell([&](Vector3i pos) {
					unsigned int i;
					if (!index_of(pos, i)) {
						return;
					}
					const int opacity = table.get_opacity(types[i]);
					int v = 0;
					if (is_sky) {
						unsigned int ai;
						if (!index_of(pos + Vector3i(0, 1, 0), ai) &&
							(surface_hint == nullptr || surface_hint->is_open_sky_above(pos))) {
							v = propagate(15, opacity, true);
						}
					} else {
						v = table.get_emission(types[i]);
					}
					for (const Vector3i d : dirs) {
						unsigned int ni;
						if (index_of(pos - d, ni)) {
							// Light from pos - d travels in direction d
							const int nv = propagate(levels[ni], opacity, is_sky && d.y == -1);
							v = nv > v ? nv : v;
						}
					}
					if (v > levels[i]) {
						levels[i] = v;
						changed = true;
					}
				});
			}

			bounds.for_each_cell([&](Vector3i pos) {
				unsigned int i;
				if (!index_of(pos, i)) {
					return;
				}
				const uint8_t actual = is_sky ? sky(pos) : block(pos);
				if (actual != levels[i]) {
					ZN_PRINT_ERROR(
							format("{} light at {} is {}, expected {}",
								   is_sky ? "Sky" : "Block",
								   pos,
								   static_cast<int>(actual),
								   static_cast<int>(levels[i]))
					);
				}
				ZN_TEST_ASSERT(actual == levels[i]);
			});
		}
	}
};

// Hollow stone box with walls at `min` and `max` (included).
void make_room(TestWorld &world, Vector3i min, Vector3i max) {
	world.fill_box(Box3i::from_min_max(min, max + Vector3i(1, 1, 1)), STONE);
	world.fill_box(Box3i::from_min_max(min + Vector3i(1, 1, 1), max), AIR);
}

void make_2x2x2_world(TestWorld &world, int type) {
	Box3i(0, 0, 0, 2, 2, 2).for_each_cell_zxy([&world, type](Vector3i bpos) { world.add_block(bpos, type); });
}

void light_2x2x2_world(TestWorld &world) {
	Box3i(0, 0, 0, 2, 2, 2).for_each_cell_zxy([&world](Vector3i bpos) { world.light_block(bpos); });
}

} // namespace

void test_voxel_light_torch_in_closed_room() {
	TestWorld world;
	make_2x2x2_world(world, AIR);
	make_room(world, Vector3i(4, 4, 4), Vector3i(14, 14, 14));
	const Vector3i torch(9, 9, 9);
	world.set_type(torch, TORCH);
	light_2x2x2_world(world);

	ZN_TEST_ASSERT(world.block(torch) == TORCH_LEVEL);
	ZN_TEST_ASSERT(world.block(Vector3i(10, 9, 9)) == TORCH_LEVEL - 1);
	ZN_TEST_ASSERT(world.block(Vector3i(13, 9, 9)) == TORCH_LEVEL - 4);
	ZN_TEST_ASSERT(world.block(Vector3i(13, 13, 13)) == TORCH_LEVEL - 12);
	// Walls block all light
	ZN_TEST_ASSERT(world.block(Vector3i(14, 9, 9)) == 0);
	ZN_TEST_ASSERT(world.block(Vector3i(15, 9, 9)) == 0);
	// No sky light inside
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 9, 9)) == 0);
	ZN_TEST_ASSERT(world.sky(Vector3i(9, 13, 9)) == 0);
	// Full sky light above the room, and outside it
	ZN_TEST_ASSERT(world.sky(Vector3i(9, 20, 9)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(20, 2, 20)) == 15);
	world.check_against_reference();
}

void test_voxel_light_open_and_close_wall() {
	TestWorld world;
	make_2x2x2_world(world, AIR);
	make_room(world, Vector3i(4, 4, 4), Vector3i(14, 14, 14));
	const Vector3i torch(9, 9, 9);
	world.set_type(torch, TORCH);
	light_2x2x2_world(world);
	world.check_against_reference();

	const Vector3i wall(14, 9, 9);
	world.edit(wall, AIR);
	ZN_TEST_ASSERT(world.block(wall) == TORCH_LEVEL - 5);
	ZN_TEST_ASSERT(world.block(Vector3i(15, 9, 9)) == TORCH_LEVEL - 6);
	// Sky light comes in through the hole
	ZN_TEST_ASSERT(world.sky(wall) == 14);
	ZN_TEST_ASSERT(world.sky(Vector3i(13, 9, 9)) == 13);
	world.check_against_reference();

	world.edit(wall, STONE);
	ZN_TEST_ASSERT(world.block(Vector3i(15, 9, 9)) == 0);
	ZN_TEST_ASSERT(world.sky(Vector3i(13, 9, 9)) == 0);
	ZN_TEST_ASSERT(world.block(Vector3i(13, 9, 9)) == TORCH_LEVEL - 4);
	world.check_against_reference();
}

void test_voxel_light_sky_under_overhang() {
	TestWorld world;
	make_2x2x2_world(world, AIR);
	// Stone slab at y=20 covering x in [0, 20], open beyond
	world.fill_box(Box3i::from_min_max(Vector3i(0, 20, 0), Vector3i(21, 21, 32)), STONE);
	// Leaves next to it let sky through with a loss of 1 per voxel
	world.fill_box(Box3i::from_min_max(Vector3i(21, 20, 0), Vector3i(24, 21, 32)), LEAVES);
	light_2x2x2_world(world);

	ZN_TEST_ASSERT(world.sky(Vector3i(10, 25, 16)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 20, 16)) == 0);
	ZN_TEST_ASSERT(world.sky(Vector3i(28, 10, 16)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(22, 20, 16)) == 14);
	// Below leaves, sky light is no longer full so it decreases going down
	ZN_TEST_ASSERT(world.sky(Vector3i(22, 19, 16)) < 15);
	// Under the slab, sky light comes in sideways from the open side at x=24
	ZN_TEST_ASSERT(world.sky(Vector3i(20, 10, 16)) == 11);
	ZN_TEST_ASSERT(world.sky(Vector3i(15, 10, 16)) == 6);
	ZN_TEST_ASSERT(world.sky(Vector3i(5, 10, 16)) == 0);
	world.check_against_reference();

	// Removing part of the slab lets sky light straight down
	world.fill_box(Box3i::from_min_max(Vector3i(10, 20, 16), Vector3i(11, 21, 17)), AIR);
	world.relight(Box3i(Vector3i(10, 20, 16), Vector3i(1, 1, 1)));
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 0, 16)) == 15);
	world.check_against_reference();

	// Putting it back makes it dark again
	world.edit(Vector3i(10, 20, 16), STONE);
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 0, 16)) < 15);
	world.check_against_reference();
}

void test_voxel_light_remove_source() {
	TestWorld world;
	make_2x2x2_world(world, AIR);
	make_room(world, Vector3i(2, 2, 2), Vector3i(29, 29, 29));
	const Vector3i torch_a(10, 10, 10);
	const Vector3i torch_b(20, 10, 10);
	world.set_type(torch_a, TORCH);
	world.set_type(torch_b, TORCH);
	light_2x2x2_world(world);
	ZN_TEST_ASSERT(world.block(Vector3i(15, 10, 10)) == TORCH_LEVEL - 5);
	world.check_against_reference();

	world.edit(torch_a, AIR);
	ZN_TEST_ASSERT(world.block(torch_a) == TORCH_LEVEL - 10);
	ZN_TEST_ASSERT(world.block(Vector3i(5, 10, 10)) == 0);
	world.check_against_reference();

	world.edit(torch_b, STONE);
	Box3i(0, 0, 0, 32, 32, 32).for_each_cell([&world](Vector3i pos) { ZN_TEST_ASSERT(world.block(pos) == 0); });
	world.check_against_reference();
}

void test_voxel_light_changed_blocks() {
	TestWorld world;
	make_2x2x2_world(world, AIR);
	make_room(world, Vector3i(2, 2, 2), Vector3i(29, 29, 29));
	const Vector3i torch(12, 12, 12);
	world.set_type(torch, TORCH);
	light_2x2x2_world(world);
	ZN_TEST_ASSERT(world.block(Vector3i(16, 16, 16)) > 0);

	// A stone beside the torch only shades the voxels straight behind it, in two blocks. Light in the other blocks
	// comes back the same.
	const Vector3i beside = torch + Vector3i(1, 0, 0);
	ZN_TEST_ASSERT(world.edit_and_check_changed_blocks(beside, STONE) == 2);
	world.check_against_reference();
	ZN_TEST_ASSERT(world.edit_and_check_changed_blocks(beside, AIR) == 2);
	world.check_against_reference();

	// Relighting the torch without a change removes its light and adds it again, in all blocks
	ZN_TEST_ASSERT(world.edit_and_check_changed_blocks(torch, TORCH) == 0);
	world.check_against_reference();

	// Removing the torch changes them all
	ZN_TEST_ASSERT(world.edit_and_check_changed_blocks(torch, AIR) == 8);
	world.check_against_reference();
}

void test_voxel_light_across_block_borders() {
	TestWorld world;
	const int bs = world.block_size();
	// Underground: stone everywhere, with a tunnel along X crossing from block (0,0,0) to block (1,0,0)
	world.add_block(Vector3i(0, 0, 0), STONE);
	world.add_block(Vector3i(0, 1, 0), STONE);
	world.fill_box(Box3i(Vector3i(0, 8, 8), Vector3i(bs, 1, 1)), AIR);
	const Vector3i torch(bs - 2, 8, 8);
	world.set_type(torch, TORCH);
	world.light_block(Vector3i(0, 0, 0));
	world.light_block(Vector3i(0, 1, 0));
	world.check_against_reference();

	// Load the next block after: light must cross into it
	world.add_block(Vector3i(1, 0, 0), STONE);
	world.fill_box(Box3i(Vector3i(bs, 8, 8), Vector3i(bs, 1, 1)), AIR);
	world.light_block(Vector3i(1, 0, 0));
	ZN_TEST_ASSERT(world.block(Vector3i(bs, 8, 8)) == TORCH_LEVEL - 2);
	ZN_TEST_ASSERT(world.block(Vector3i(bs + 5, 8, 8)) == TORCH_LEVEL - 7);
	world.check_against_reference();

	// A torch placed in the new block lights the old one
	world.edit(Vector3i(bs + 4, 8, 8), TORCH);
	world.edit(torch, AIR);
	ZN_TEST_ASSERT(world.block(Vector3i(bs - 1, 8, 8)) == TORCH_LEVEL - 5);
	world.check_against_reference();

	// An open shaft lit from the sky before the block above it is loaded, then the block above loads as stone:
	// the shaft must go dark
	world.fill_box(Box3i(Vector3i(bs + 8, 9, 8), Vector3i(1, bs - 9, 1)), AIR);
	world.relight(Box3i(Vector3i(bs + 8, 9, 8), Vector3i(1, bs - 9, 1)));
	ZN_TEST_ASSERT(world.sky(Vector3i(bs + 8, 8, 8)) == 15);
	world.check_against_reference();
	world.add_block(Vector3i(1, 1, 0), STONE);
	world.light_block(Vector3i(1, 1, 0));
	ZN_TEST_ASSERT(world.sky(Vector3i(bs + 8, 8, 8)) == 0);
	ZN_TEST_ASSERT(world.sky(Vector3i(bs + 8, bs - 1, 8)) == 0);
	world.check_against_reference();
}

void test_voxel_light_baked_model_properties() {
	// Light properties must survive baking for every kind of model, including fluids, which bake separately
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	{
		Ref<VoxelBlockyModelMesh> air;
		air.instantiate();
		library->add_model(air);
	}
	Ref<VoxelBlockyFluid> fluid;
	fluid.instantiate();
	int water_id = -1;
	{
		Ref<VoxelBlockyModelFluid> water;
		water.instantiate();
		water->set_fluid(fluid);
		water->set_light_opacity(2);
		water->set_light_emission(3);
		water_id = library->add_model(water);
	}
	int torch_id = -1;
	{
		Ref<VoxelBlockyModel> torch;
		torch.instantiate();
		torch->set_light_emission(14);
		torch->set_light_opacity(1);
		torch_id = library->add_model(torch);
	}
	library->bake();

	const blocky::BakedLibrary &baked = library->get_baked_data();
	ZN_TEST_ASSERT(baked.models[water_id].light_opacity == 2);
	ZN_TEST_ASSERT(baked.models[water_id].light_emission == 3);
	ZN_TEST_ASSERT(baked.models[torch_id].light_opacity == 1);
	ZN_TEST_ASSERT(baked.models[torch_id].light_emission == 14);
}

// A cave deep under ground whose surface is above the loaded blocks stays dark, even with a shaft up to the top of
// the loaded area; once the blocks up to the surface load, sky light comes down the shaft.
void test_voxel_light_surface_hint_deep_cave() {
	TestSurfaceHint hint;
	hint.height_low_x = 40;
	hint.height_high_x = 40;
	TestWorld world;
	world.surface_hint = &hint;
	make_2x2x2_world(world, STONE);
	// Cave, and a shaft from it to the top of the loaded blocks (y = 31)
	world.fill_box(Box3i::from_min_max(Vector3i(4, 4, 4), Vector3i(28, 12, 28)), AIR);
	world.fill_box(Box3i::from_min_max(Vector3i(10, 12, 10), Vector3i(12, 32, 12)), AIR);
	light_2x2x2_world(world);

	ZN_TEST_ASSERT(world.sky(Vector3i(16, 6, 16)) == 0);
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 31, 10)) == 0);
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 8, 10)) == 0);
	world.check_against_reference();

	// The ground above loads: stone up to the surface (y = 40), air above, the shaft open to it
	for (int z = 0; z < 2; ++z) {
		for (int x = 0; x < 2; ++x) {
			world.add_block(Vector3i(x, 2, z), AIR);
		}
	}
	world.fill_box(Box3i::from_min_max(Vector3i(0, 32, 0), Vector3i(32, 41, 32)), STONE);
	world.fill_box(Box3i::from_min_max(Vector3i(10, 32, 10), Vector3i(12, 41, 12)), AIR);
	for (int z = 0; z < 2; ++z) {
		for (int x = 0; x < 2; ++x) {
			world.light_block(Vector3i(x, 2, z));
		}
	}
	ZN_TEST_ASSERT(world.sky(Vector3i(16, 44, 16)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 31, 10)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(10, 8, 10)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(16, 6, 16)) > 0);
	world.check_against_reference();
}

// Where the surface is inside the loaded blocks, open sky above it and in shafts and cave mouths is as without a
// hint; uniform air blocks under a high surface (the full-sky shortcut) stay dark.
void test_voxel_light_surface_hint_open_ground() {
	TestSurfaceHint hint;
	// Columns x < 16: surface far above the loaded blocks. Columns x >= 16: surface at y = 20.
	hint.height_low_x = 100;
	hint.height_high_x = 20;
	hint.split_x = 16;
	TestWorld world;
	world.surface_hint = &hint;
	make_2x2x2_world(world, AIR);
	world.fill_box(Box3i::from_min_max(Vector3i(16, 0, 0), Vector3i(32, 21, 32)), STONE);
	// A shaft from the surface down into a cave, and a cave mouth in the side of the ground
	world.fill_box(Box3i::from_min_max(Vector3i(24, 4, 24), Vector3i(26, 21, 26)), AIR);
	world.fill_box(Box3i::from_min_max(Vector3i(20, 4, 4), Vector3i(30, 10, 30)), AIR);
	world.fill_box(Box3i::from_min_max(Vector3i(16, 4, 4), Vector3i(20, 8, 8)), AIR);
	light_2x2x2_world(world);

	// Open sky above the ground, straight down the shaft
	ZN_TEST_ASSERT(world.sky(Vector3i(20, 25, 16)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(24, 10, 24)) == 15);
	ZN_TEST_ASSERT(world.sky(Vector3i(24, 4, 24)) == 15);
	// The x < 16 half is under the surface: lit only sideways, from the open sky above the ground
	ZN_TEST_ASSERT(world.sky(Vector3i(15, 25, 16)) == 14);
	ZN_TEST_ASSERT(world.sky(Vector3i(2, 5, 16)) < 15);
	world.check_against_reference();

	// Closing the shaft at the top darkens the cave below as without a hint
	world.edit(Vector3i(24, 20, 24), STONE);
	world.edit(Vector3i(25, 20, 24), STONE);
	world.edit(Vector3i(24, 20, 25), STONE);
	world.edit(Vector3i(25, 20, 25), STONE);
	ZN_TEST_ASSERT(world.sky(Vector3i(24, 4, 24)) < 15);
	world.check_against_reference();
}

// A generator without the hook (no heights) lights exactly like no hint at all.
void test_voxel_light_surface_hint_none() {
	TestSurfaceHint no_hint;
	no_hint.give_hint = false;
	TestWorld a;
	TestWorld b;
	b.surface_hint = &no_hint;
	TestWorld *worlds[2] = { &a, &b };
	for (TestWorld *world : worlds) {
		make_2x2x2_world(*world, STONE);
		world->fill_box(Box3i::from_min_max(Vector3i(4, 4, 4), Vector3i(28, 12, 28)), AIR);
		world->fill_box(Box3i::from_min_max(Vector3i(10, 12, 10), Vector3i(12, 32, 12)), AIR);
		world->fill_box(Box3i::from_min_max(Vector3i(0, 28, 0), Vector3i(32, 32, 8)), AIR);
		light_2x2x2_world(*world);
		world->edit(Vector3i(20, 12, 20), TORCH);
		world->check_against_reference();
	}
	// The shaft gets sky light from the unloaded space above, as before
	ZN_TEST_ASSERT(a.sky(Vector3i(10, 8, 10)) == 15);
	Box3i(0, 0, 0, 32, 32, 32).for_each_cell([&a, &b](Vector3i pos) {
		ZN_TEST_ASSERT(a.get_light(pos) == b.get_light(pos));
	});
}

namespace {

struct BlockyLightMeshTest {
	Ref<VoxelMesherBlocky> mesher;
	VoxelBuffer buffer{ VoxelBuffer::ALLOCATOR_DEFAULT };

	BlockyLightMeshTest() {
		Ref<VoxelBlockyLibrary> library;
		library.instantiate();
		{
			Ref<VoxelBlockyModelEmpty> air;
			air.instantiate();
			library->add_model(air);
		}
		{
			Ref<VoxelBlockyModelCube> cube;
			cube.instantiate();
			library->add_model(cube);
		}
		library->bake();
		mesher.instantiate();
		mesher->set_library(library);
		// Light opacity defaults: air 0, cube 15 (blocks all light)

		// One cube in the middle of a 3x3x3 buffer (1 voxel of padding: only the middle voxel is meshed)
		buffer.create(Vector3i(3, 3, 3));
		buffer.set_channel_depth(light::CHANNEL, VoxelBuffer::DEPTH_8_BIT);
		buffer.set_voxel(STONE, Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_TYPE);
		// The layer above the cube is in full sky light...
		for (int z = 0; z < 3; ++z) {
			for (int x = 0; x < 3; ++x) {
				buffer.set_voxel(light::pack(15, 0), Vector3i(x, 2, z), light::CHANNEL);
			}
		}
		// ...with a block light source in one corner...
		buffer.set_voxel(light::pack(15, 15), Vector3i(2, 2, 2), light::CHANNEL);
		// ...and an opaque cube (light 0) in the opposite corner, which must not darken its neighbors
		buffer.set_voxel(STONE, Vector3i(0, 2, 0), VoxelBuffer::CHANNEL_TYPE);
		buffer.set_voxel(0, Vector3i(0, 2, 0), light::CHANNEL);
	}

	void build(VoxelMesher::Output &output) {
		VoxelMesher::Input input{ buffer, nullptr, Vector3i(), 0, false };
		mesher->build(output, input);
		ZN_TEST_ASSERT(output.surfaces.size() == 1);
	}
};

} // namespace

void test_voxel_mesher_blocky_light() {
	BlockyLightMeshTest test;
	test.mesher->set_light_enabled(true);
	ZN_TEST_ASSERT((test.mesher->get_used_channels_mask() & (1 << light::CHANNEL)) != 0);

	VoxelMesher::Output output;
	test.build(output);

	ZN_TEST_ASSERT(
			(output.mesh_flags & (RenderingServerEnums::ARRAY_CUSTOM_RG_FLOAT << Mesh::ARRAY_FORMAT_CUSTOM0_SHIFT)) != 0
	);
	const Array &arrays = output.surfaces[0].arrays;
	const PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
	const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
	const PackedFloat32Array light = arrays[Mesh::ARRAY_CUSTOM0];
	ZN_TEST_ASSERT(light.size() == positions.size() * 2);

	// Vertices of the top face (y = 1 in mesh space, the cube's origin is at 0)
	unsigned int top_vertex_count = 0;
	for (int i = 0; i < positions.size(); ++i) {
		const Vector3 p = positions[i];
		if (normals[i] != Vector3(0, 1, 0) || !Math::is_equal_approx(p.y, real_t(1))) {
			continue;
		}
		++top_vertex_count;
		const float sky = light[i * 2];
		const float block = light[i * 2 + 1];
		// Every corner averages the voxels around it that let light through, all in full sky light
		ZN_TEST_ASSERT(Math::is_equal_approx(sky, 1.f));
		if (Math::is_equal_approx(p.x, real_t(1)) && Math::is_equal_approx(p.z, real_t(1))) {
			// Next to the light source: (0 + 0 + 0 + 15) / 4 / 15
			ZN_TEST_ASSERT(Math::is_equal_approx(block, 0.25f));
		} else {
			ZN_TEST_ASSERT(Math::is_equal_approx(block, 0.f));
		}
	}
	ZN_TEST_ASSERT(top_vertex_count == 4);

	// Side faces see the unlit layer around the cube (light 0) and the lit layer above: the top corners of the +X
	// face average (1,1,1)-side voxels at y = 1 (0) and y = 2 (15)
	for (int i = 0; i < positions.size(); ++i) {
		const Vector3 p = positions[i];
		if (normals[i] != Vector3(1, 0, 0)) {
			continue;
		}
		const float sky = light[i * 2];
		if (Math::is_equal_approx(p.y, real_t(1))) {
			ZN_TEST_ASSERT(Math::is_equal_approx(sky, 0.5f));
		} else {
			ZN_TEST_ASSERT(Math::is_equal_approx(sky, 0.f));
		}
	}
}

void test_voxel_mesher_blocky_light_disabled() {
	BlockyLightMeshTest test;
	ZN_TEST_ASSERT((test.mesher->get_used_channels_mask() & (1 << light::CHANNEL)) == 0);

	VoxelMesher::Output output_off;
	test.build(output_off);
	ZN_TEST_ASSERT((output_off.mesh_flags & (Mesh::ARRAY_FORMAT_CUSTOM_MASK << Mesh::ARRAY_FORMAT_CUSTOM0_SHIFT)) == 0);
	const Array &arrays_off = output_off.surfaces[0].arrays;
	ZN_TEST_ASSERT(arrays_off[Mesh::ARRAY_CUSTOM0].get_type() == Variant::NIL);

	// Turning light on adds CUSTOM0 and changes nothing else
	test.mesher->set_light_enabled(true);
	VoxelMesher::Output output_on;
	test.build(output_on);
	const Array &arrays_on = output_on.surfaces[0].arrays;
	const Mesh::ArrayType compared_arrays[] = {
		Mesh::ARRAY_VERTEX, Mesh::ARRAY_NORMAL, Mesh::ARRAY_TEX_UV, Mesh::ARRAY_COLOR, Mesh::ARRAY_INDEX
	};
	for (const Mesh::ArrayType array_index : compared_arrays) {
		ZN_TEST_ASSERT(arrays_on[array_index] == arrays_off[array_index]);
	}
}

} // namespace zylann::voxel::tests
