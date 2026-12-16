#include "test_voxel_light.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../util/io/log.h"
#include "../../util/memory/memory.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_macros.h"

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

// A few loaded blocks of a VoxelData, with a brute-force reference lighting to compare against.
struct TestWorld {
	VoxelData data;
	light::LightTable table = make_test_light_table();
	StdVector<std::pair<Vector3i, std::shared_ptr<VoxelBuffer>>> blocks;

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
		StdVector<Vector3i> changed_blocks;
		light::relight_box(data, box, table, min_y, changed_blocks);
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
						if (!index_of(pos + Vector3i(0, 1, 0), ai)) {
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

} // namespace zylann::voxel::tests
