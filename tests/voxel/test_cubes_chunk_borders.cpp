#include "test_cubes_chunk_borders.h"
#include "../../engine/voxel_engine.h"
#include "../../generators/voxel_generator.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_buffer.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/engine.h"
#include "../../util/godot/classes/image.h"
#include "../../util/godot/classes/os.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/classes/window.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/box3i.h"
#include "../../util/math/conv.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <algorithm>

#if defined(TOOLS_ENABLED) && defined(VOXEL_ENABLE_VOX)
#include "../../editor/vox/vox_import_funcs.h"
#include "../../util/godot/classes/mesh.h"
#endif

// Fork patch: each face of colored cubes is in the mesh of one chunk only, the one that has the voxel it belongs to

namespace zylann::voxel::tests {

namespace {

const VoxelBuffer::ChannelId CHANNEL = VoxelBuffer::CHANNEL_COLOR;

// One side of one voxel. Merged faces are split into these, so all modes can be compared.
struct Face {
	Vector3i voxel;
	// Axis * 2, plus 1 if it is the positive side
	uint32_t side;
	uint32_t material;
	uint32_t color;

	bool operator==(const Face &other) const {
		return voxel == other.voxel && side == other.side && material == other.material && color == other.color;
	}

	bool operator<(const Face &other) const {
		if (voxel != other.voxel) {
			return voxel < other.voxel;
		}
		if (side != other.side) {
			return side < other.side;
		}
		if (material != other.material) {
			return material < other.material;
		}
		return color < other.color;
	}
};

struct Mode {
	VoxelMesherCubes::ColorMode color_mode;
	VoxelBuffer::Depth depth;
	bool greedy;
	bool atlas;
};

const Mode g_modes[] = {
	{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_8_BIT, false, false },
	{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_16_BIT, false, false },
	{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_32_BIT, false, false },
	{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_8_BIT, true, false },
	{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_16_BIT, true, false },
	{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_32_BIT, true, false },
	{ VoxelMesherCubes::COLOR_MESHER_PALETTE, VoxelBuffer::DEPTH_8_BIT, false, false },
	{ VoxelMesherCubes::COLOR_MESHER_PALETTE, VoxelBuffer::DEPTH_16_BIT, false, false },
	{ VoxelMesherCubes::COLOR_MESHER_PALETTE, VoxelBuffer::DEPTH_8_BIT, true, false },
	{ VoxelMesherCubes::COLOR_MESHER_PALETTE, VoxelBuffer::DEPTH_16_BIT, true, false },
	{ VoxelMesherCubes::COLOR_MESHER_PALETTE, VoxelBuffer::DEPTH_8_BIT, true, true },
	{ VoxelMesherCubes::COLOR_SHADER_PALETTE, VoxelBuffer::DEPTH_8_BIT, false, false },
	{ VoxelMesherCubes::COLOR_SHADER_PALETTE, VoxelBuffer::DEPTH_16_BIT, false, false },
	{ VoxelMesherCubes::COLOR_SHADER_PALETTE, VoxelBuffer::DEPTH_8_BIT, true, false },
	{ VoxelMesherCubes::COLOR_SHADER_PALETTE, VoxelBuffer::DEPTH_16_BIT, true, false },
};

// Air, two opaque and two transparent colors, and air which has a color. All depths can store them without loss.
const unsigned int COLOR_COUNT = 6;
const Color8 g_colors[COLOR_COUNT] = {
	Color8(0, 0, 0, 0), //
	Color8(255, 0, 0, 255), //
	Color8(0, 255, 0, 255), //
	Color8(0, 0, 255, 85), //
	Color8(255, 255, 0, 170), //
	Color8(255, 255, 255, 0) //
};

uint32_t get_raw_value(const Mode &mode, const unsigned int color_index) {
	if (mode.color_mode != VoxelMesherCubes::COLOR_RAW) {
		return color_index;
	}
	switch (mode.depth) {
		case VoxelBuffer::DEPTH_8_BIT:
			return g_colors[color_index].to_u8();
		case VoxelBuffer::DEPTH_16_BIT:
			return g_colors[color_index].to_u16();
		default:
			return g_colors[color_index].to_u32();
	}
}

// Cube of indices into `g_colors`, with one more voxel on each side
struct World {
	static const int SIZE = 16;
	static const int PADDED_SIZE = SIZE + 2;

	StdVector<uint8_t> color_indices;

	World() {
		color_indices.resize(PADDED_SIZE * PADDED_SIZE * PADDED_SIZE, 0);
	}

	uint8_t &at(const Vector3i pos) {
		return color_indices[(pos.x + 1) + PADDED_SIZE * ((pos.y + 1) + PADDED_SIZE * (pos.z + 1))];
	}

	uint8_t at(const Vector3i pos) const {
		return color_indices[(pos.x + 1) + PADDED_SIZE * ((pos.y + 1) + PADDED_SIZE * (pos.z + 1))];
	}
};

World make_random_voxels(RandomPCG &rng) {
	World world;
	for (uint8_t &color_index : world.color_indices) {
		color_index = rng.rand() % COLOR_COUNT;
	}
	return world;
}

// Has larger faces to merge, also across borders of chunks, and chunks with a single color
World make_random_boxes(RandomPCG &rng) {
	World world;
	const Box3i world_box(Vector3i(-1, -1, -1), Vector3iUtil::create(World::PADDED_SIZE));
	for (unsigned int i = 0; i < 40; ++i) {
		const Vector3i pos(rng.rand() % 18, rng.rand() % 18, rng.rand() % 18);
		const Vector3i size(1 + rng.rand() % 9, 1 + rng.rand() % 9, 1 + rng.rand() % 9);
		const uint8_t color_index = rng.rand() % COLOR_COUNT;
		Box3i(pos - Vector3i(1, 1, 1), size).clipped(world_box).for_each_cell([&world, color_index](Vector3i cell) {
			world.at(cell) = color_index;
		});
	}
	return world;
}

// The same order as in the mesher: air, transparent, opaque
unsigned int get_opacity(const Color8 color) {
	return color.a == 0 ? 0 : (color.a == 255 ? 2 : 1);
}

// Finds the faces without the mesher: voxels are visible through neighbors that are less opaque
template <typename FGetColor>
void add_expected_faces(const Box3i voxels_box, FGetColor get_color, StdVector<Face> &out_faces) {
	voxels_box.for_each_cell([&](const Vector3i pos) {
		const Color8 color = get_color(pos);
		for (unsigned int side = 0; side < 6; ++side) {
			Vector3i neighbor_pos = pos;
			neighbor_pos[side / 2] += (side & 1) != 0 ? 1 : -1;
			if (get_opacity(color) > get_opacity(get_color(neighbor_pos))) {
				const uint32_t material =
						color.a < 255 ? VoxelMesherCubes::MATERIAL_TRANSPARENT : VoxelMesherCubes::MATERIAL_OPAQUE;
				out_faces.push_back(Face{ pos, side, material, color.to_u32() });
			}
		}
	});
}

int round_to_int(const real_t x) {
	return static_cast<int>(Math::round(x));
}

// Splits the faces of a mesh. Adds the number of triangles to `triangle_count`.
void add_mesh_faces(
		const Array &arrays,
		const uint32_t material,
		const Ref<Image> &atlas,
		const Vector3i origin,
		const int scale,
		StdVector<Face> &out_faces,
		unsigned int &triangle_count
) {
	const PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
	const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
	const PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
	// Only one of them is used. The other one is null, which becomes an empty array.
	const PackedColorArray colors = arrays[Mesh::ARRAY_COLOR];
	const PackedVector2Array uvs = arrays[Mesh::ARRAY_TEX_UV];
	ZN_TEST_ASSERT((atlas.is_valid() ? uvs.size() : colors.size()) == positions.size());
	ZN_TEST_ASSERT(normals.size() == positions.size());
	ZN_TEST_ASSERT(positions.size() % 4 == 0);
	ZN_TEST_ASSERT(indices.size() == positions.size() / 4 * 6);
	triangle_count += indices.size() / 3;

	for (int i = 0; i < positions.size(); i += 4) {
		const Vector3 p0 = positions[i] / scale;
		const Vector3 p3 = positions[i + 3] / scale;
		const Vector3i min_pos(round_to_int(p0.x), round_to_int(p0.y), round_to_int(p0.z));
		const Vector3i max_pos(round_to_int(p3.x), round_to_int(p3.y), round_to_int(p3.z));
		const Vector3 normal = normals[i];
		const unsigned int axis = Math::abs(normal.x) > 0.5 ? 0 : (Math::abs(normal.y) > 0.5 ? 1 : 2);
		const bool positive = normal[axis] > 0;
		const unsigned int axis_u = axis == 0 ? 1 : 0;
		const unsigned int axis_v = axis == 2 ? 1 : 2;
		ZN_TEST_ASSERT(min_pos[axis] == max_pos[axis]);
		ZN_TEST_ASSERT(min_pos[axis_u] < max_pos[axis_u]);
		ZN_TEST_ASSERT(min_pos[axis_v] < max_pos[axis_v]);

		for (int v = min_pos[axis_v]; v < max_pos[axis_v]; ++v) {
			for (int u = min_pos[axis_u]; u < max_pos[axis_u]; ++u) {
				Vector3i voxel;
				voxel[axis] = min_pos[axis] - (positive ? 1 : 0);
				voxel[axis_u] = u;
				voxel[axis_v] = v;
				Color color;
				if (atlas.is_valid()) {
					const Vector2 uv = uvs[i];
					color = atlas->get_pixel(
							round_to_int(uv.x * atlas->get_width()) + u - min_pos[axis_u],
							round_to_int(uv.y * atlas->get_height()) + v - min_pos[axis_v]
					);
				} else {
					color = colors[i];
				}
				out_faces.push_back(
						Face{ origin + voxel, axis * 2 + (positive ? 1 : 0), material, Color8(color).to_u32() }
				);
			}
		}
	}
}

Ref<VoxelMesherCubes> make_mesher(const Mode &mode) {
	Ref<VoxelColorPalette> palette;
	palette.instantiate();
	for (unsigned int i = 0; i < COLOR_COUNT; ++i) {
		palette->set_color8(i, g_colors[i]);
	}
	Ref<VoxelMesherCubes> mesher;
	mesher.instantiate();
	mesher->set_color_mode(mode.color_mode);
	mesher->set_palette(palette);
	mesher->set_greedy_meshing_enabled(mode.greedy);
	mesher->set_store_colors_in_texture(mode.atlas);
	return mesher;
}

// Meshes a part of the world as one chunk
void add_chunk_faces(
		VoxelMesherCubes &mesher,
		const Mode &mode,
		const World &world,
		const Box3i chunk,
		const uint8_t lod_index,
		const bool lod_hint,
		StdVector<Face> &out_faces,
		unsigned int &triangle_count
) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(chunk.size + Vector3i(2, 2, 2));
	voxels.set_channel_depth(CHANNEL, mode.depth);
	Box3i(Vector3i(), voxels.get_size()).for_each_cell([&](const Vector3i pos) {
		const unsigned int color_index = world.at(chunk.position + pos - Vector3i(1, 1, 1));
		voxels.set_voxel(get_raw_value(mode, color_index), pos, CHANNEL);
	});

	VoxelMesher::Input input{ voxels, nullptr, chunk.position, lod_index, false, lod_hint };
	VoxelMesher::Output output;
	mesher.build(output, input);

	for (const VoxelMesher::Output::Surface &surface : output.surfaces) {
		add_mesh_faces(
				surface.arrays,
				surface.material_index,
				output.atlas_image,
				chunk.position,
				1 << lod_index,
				out_faces,
				triangle_count
		);
	}
}

// Color which the mesher gives to a voxel
Color8 get_mesh_color(const Mode &mode, const unsigned int color_index) {
	if (mode.color_mode == VoxelMesherCubes::COLOR_SHADER_PALETTE) {
		return Color8(color_index, 0, 0, g_colors[color_index].a);
	}
	return g_colors[color_index];
}

void sort_faces(StdVector<Face> &faces) {
	std::sort(faces.begin(), faces.end());
}

const Vector3i g_chunk_sizes[] = { Vector3i(8, 8, 8), Vector3i(2, 2, 2), Vector3i(16, 4, 1), Vector3i(1, 16, 8) };

template <typename F>
void for_each_world_and_mode(F f) {
	RandomPCG rng;
	rng.seed(361);
	for (unsigned int i = 0; i < 2; ++i) {
		const World world = i == 0 ? make_random_voxels(rng) : make_random_boxes(rng);
		for (const Mode &mode : g_modes) {
			f(world, mode);
		}
	}
}

} // namespace

void test_cubes_chunk_borders() {
	for_each_world_and_mode([](const World &world, const Mode &mode) {
		Ref<VoxelMesherCubes> mesher = make_mesher(mode);
		const Box3i world_box(Vector3i(), Vector3iUtil::create(World::SIZE));
		unsigned int triangle_count = 0;

		StdVector<Face> expected_faces;
		add_expected_faces(
				world_box, [&](const Vector3i pos) { return get_mesh_color(mode, world.at(pos)); }, expected_faces
		);
		sort_faces(expected_faces);
		ZN_TEST_ASSERT(expected_faces.size() > 0);

		StdVector<Face> faces;
		add_chunk_faces(**mesher, mode, world, world_box, 0, false, faces, triangle_count);
		sort_faces(faces);
		ZN_TEST_ASSERT(faces == expected_faces);

		for (const Vector3i chunk_size : g_chunk_sizes) {
			faces.clear();
			Box3i(Vector3i(), world_box.size / chunk_size).for_each_cell([&](const Vector3i chunk_pos) {
				const Box3i chunk(chunk_pos * chunk_size, chunk_size);
				add_chunk_faces(**mesher, mode, world, chunk, 0, false, faces, triangle_count);
			});
			sort_faces(faces);
			ZN_TEST_ASSERT(faces == expected_faces);
		}
	});
}

// Neighbors can be meshed with another level of detail, where the same voxels can be missing. So chunks also have the
// faces of voxels next to them.
void test_cubes_chunk_borders_lod() {
	for_each_world_and_mode([](const World &world, const Mode &mode) {
		Ref<VoxelMesherCubes> mesher = make_mesher(mode);
		const auto get_color = [&](const Vector3i pos) { return get_mesh_color(mode, world.at(pos)); };
		unsigned int triangle_count = 0;

		for (uint8_t lod_index = 0; lod_index < 2; ++lod_index) {
			const Box3i chunk(Vector3i(8, 0, 8), Vector3i(8, 8, 8));

			StdVector<Face> expected_faces;
			add_expected_faces(chunk, get_color, expected_faces);
			for (unsigned int side = 0; side < 6; ++side) {
				const unsigned int axis = side / 2;
				const bool positive = (side & 1) != 0;
				Box3i neighbors = chunk;
				neighbors.position[axis] += positive ? chunk.size[axis] : -1;
				neighbors.size[axis] = 1;
				// Only the sides that touch the chunk
				neighbors.for_each_cell([&](const Vector3i pos) {
					Vector3i pos_in_chunk = pos;
					pos_in_chunk[axis] += positive ? -1 : 1;
					const Color8 color = get_color(pos);
					if (get_opacity(color) > get_opacity(get_color(pos_in_chunk))) {
						const uint32_t material = color.a < 255 ? 1 : 0;
						expected_faces.push_back(Face{ pos, side ^ 1, material, color.to_u32() });
					}
				});
			}
			sort_faces(expected_faces);

			StdVector<Face> faces;
			add_chunk_faces(**mesher, mode, world, chunk, lod_index, true, faces, triangle_count);
			sort_faces(faces);
			ZN_TEST_ASSERT(faces == expected_faces);
		}
	});
}

// Importers and `build_mesh` have no neighbors. They put air around the voxels, so nothing is missing.
void test_cubes_chunk_borders_air_padding() {
	for_each_world_and_mode([](const World &random_world, const Mode &mode) {
		World world = random_world;
		const Box3i chunk(Vector3i(), Vector3iUtil::create(World::SIZE));
		chunk.padded(1).for_each_cell([&](const Vector3i pos) {
			if (!chunk.contains(pos)) {
				world.at(pos) = 0;
			}
		});
		Ref<VoxelMesherCubes> mesher = make_mesher(mode);
		StdVector<Face> faces;
		StdVector<Face> faces_with_neighbors;
		unsigned int triangle_count = 0;
		unsigned int triangle_count_with_neighbors = 0;
		add_chunk_faces(**mesher, mode, world, chunk, 0, false, faces, triangle_count);
		add_chunk_faces(**mesher, mode, world, chunk, 0, true, faces_with_neighbors, triangle_count_with_neighbors);
		ZN_TEST_ASSERT(faces.size() > 0);
		ZN_TEST_ASSERT(faces == faces_with_neighbors);
		ZN_TEST_ASSERT(triangle_count == triangle_count_with_neighbors);
	});
}

// There is one surface for each material that has faces, and each face is in the right one
void test_cubes_surface_materials() {
	const uint8_t opaque = 1;
	const uint8_t transparent = 3;
	const Box3i chunk(Vector3i(), Vector3i(4, 4, 4));

	for (const Mode &mode : g_modes) {
		Ref<VoxelMesherCubes> mesher = make_mesher(mode);

		for (unsigned int materials_mask = 1; materials_mask < 4; ++materials_mask) {
			World world;
			StdVector<unsigned int> expected_materials;
			if ((materials_mask & 1) != 0) {
				world.at(Vector3i(0, 1, 2)) = opaque;
				expected_materials.push_back(VoxelMesherCubes::MATERIAL_OPAQUE);
			}
			if ((materials_mask & 2) != 0) {
				world.at(Vector3i(1, 1, 2)) = transparent;
				expected_materials.push_back(VoxelMesherCubes::MATERIAL_TRANSPARENT);
			}

			StdVector<Face> expected_faces;
			add_expected_faces(
					chunk, [&](const Vector3i pos) { return get_mesh_color(mode, world.at(pos)); }, expected_faces
			);
			sort_faces(expected_faces);

			StdVector<Face> faces;
			unsigned int triangle_count = 0;
			add_chunk_faces(**mesher, mode, world, chunk, 0, false, faces, triangle_count);
			sort_faces(faces);
			ZN_TEST_ASSERT(faces == expected_faces);

#if defined(TOOLS_ENABLED) && defined(VOXEL_ENABLE_VOX)
			// Importers of `.vox` files choose materials with this list
			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels.create(chunk.size + Vector3i(2, 2, 2));
			voxels.set_channel_depth(CHANNEL, mode.depth);
			chunk.for_each_cell([&](const Vector3i pos) {
				voxels.set_voxel(get_raw_value(mode, world.at(pos)), pos + Vector3i(1, 1, 1), CHANNEL);
			});
			StdVector<unsigned int> surface_materials;
			Ref<Image> atlas;
			const Ref<Mesh> mesh = magica::build_mesh(voxels, **mesher, surface_materials, atlas, 1.f, Vector3());
			ZN_TEST_ASSERT(mesh.is_valid());
			ZN_TEST_ASSERT(mesh->get_surface_count() == static_cast<int>(expected_materials.size()));
			ZN_TEST_ASSERT(surface_materials == expected_materials);
			ZN_TEST_ASSERT(atlas.is_valid() == mode.atlas);
#endif
		}
	}
}

namespace {

const int TERRAIN_BLOCK_SIZE = 16;

uint32_t hash_position(const Vector3i pos) {
	uint32_t h = static_cast<uint32_t>(pos.x) * 73856093u ^ static_cast<uint32_t>(pos.y) * 19349663u ^
			static_cast<uint32_t>(pos.z) * 83492791u;
	h ^= h >> 13;
	h *= 1274126177u;
	return h ^ (h >> 16);
}

// Chunks are empty, full or random, so there are empty ones next to full ones
Color8 get_terrain_color(const Vector3i pos) {
	switch (hash_position(math::floordiv(pos, TERRAIN_BLOCK_SIZE)) % 3) {
		case 0:
			return g_colors[0];
		case 1:
			return g_colors[1];
		default:
			return g_colors[hash_position(pos) % 3];
	}
}

class TerrainColorGenerator : public VoxelGenerator {
public:
	Result generate_block(VoxelQueryData input) override {
		ZN_TEST_ASSERT(input.voxel_buffer.get_channel_depth(CHANNEL) == VoxelBuffer::DEPTH_8_BIT);
		Box3i(Vector3i(), input.voxel_buffer.get_size()).for_each_cell([&input](const Vector3i pos) {
			input.voxel_buffer.set_voxel(get_terrain_color(input.origin_in_voxels + pos).to_u8(), pos, CHANNEL);
		});
		return Result();
	}

	int get_used_channels_mask() const override {
		return 1 << CHANNEL;
	}
};

SceneTree *get_scene_tree() {
#ifdef ZN_GODOT
	return Object::cast_to<SceneTree>(OS::get_singleton()->get_main_loop());
#else
	return Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
#endif
}

class TerrainTester {
public:
	TerrainTester(SceneTree &tree, const Box3i bounds, const Vector3 viewer_position, const int view_distance) {
		_terrain = memnew(VoxelTerrain);
		_terrain->set_generator(Ref<VoxelGenerator>(memnew(TerrainColorGenerator)));
		_terrain->set_mesher(make_mesher(Mode{ VoxelMesherCubes::COLOR_RAW, VoxelBuffer::DEPTH_8_BIT, true, false }));
		_terrain->set_generate_collisions(false);
		_terrain->set_bounds(bounds);
		tree.get_root()->add_child(_terrain);
		ZN_TEST_ASSERT(_terrain->get_mesh_block_size() == TERRAIN_BLOCK_SIZE);

		VoxelEngine &engine = VoxelEngine::get_singleton();
		_viewer_id = engine.add_viewer();
		const unsigned int distance = view_distance;
		engine.set_viewer_distances(_viewer_id, VoxelEngine::Viewer::Distances{ distance, distance });
		engine.set_viewer_requires_visuals(_viewer_id, true);
		engine.set_viewer_requires_collisions(_viewer_id, false);
		set_viewer_position(viewer_position);
	}

	~TerrainTester() {
		VoxelEngine::get_singleton().remove_viewer(_viewer_id);
		_terrain->get_parent()->remove_child(_terrain);
		memdelete(_terrain);
	}

	void set_viewer_position(const Vector3 position) {
		VoxelEngine &engine = VoxelEngine::get_singleton();
		engine.set_viewer_position(_viewer_id, position);
		// Otherwise tasks can be dropped because the previous position is too far
		engine.sync_viewers_task_priority_data();
	}

	// Waits until the terrain has exactly the faces of the given voxels
	void check_faces(const Box3i voxels_box, const Box3i bounds) {
		StdVector<Face> expected_faces;
		add_expected_faces(
				voxels_box,
				[&bounds](const Vector3i pos) { return bounds.contains(pos) ? get_terrain_color(pos) : g_colors[0]; },
				expected_faces
		);
		std::sort(expected_faces.begin(), expected_faces.end());
		ZN_TEST_ASSERT(expected_faces.size() > 0);

		for (unsigned int i = 0; i < 20'000 && !is_idle(); ++i) {
			Thread::sleep_usec(1000);
		}
		const StdVector<Face> faces = get_faces();
		ZN_TEST_ASSERT(faces == expected_faces);
	}

private:
	// Needs several updates in a row without tasks, because finished ones can start others
	bool is_idle() {
		_terrain->notification(Node::NOTIFICATION_PROCESS);
		VoxelEngine::get_singleton().process();
		const VoxelEngine::Stats stats = VoxelEngine::get_singleton().get_stats();
		const bool has_tasks = stats.meshing_tasks != 0 || stats.streaming_tasks != 0 || stats.generation_tasks != 0 ||
				stats.main_thread_tasks != 0;
		_idle_update_count = has_tasks ? 0 : _idle_update_count + 1;
		if (_idle_update_count < 10) {
			return false;
		}
		_idle_update_count = 0;
		return true;
	}

	StdVector<Face> get_faces() const {
		StdVector<Vector3i> block_positions;
		_terrain->get_meshed_block_positions(block_positions);
		StdVector<Face> faces;
		unsigned int triangle_count = 0;
		for (const Vector3i block_position : block_positions) {
			// All colors are opaque, so there is one surface
			const Array arrays = _terrain->get_mesh_block_surface(block_position);
			if (arrays.size() == 0) {
				continue;
			}
			add_mesh_faces(arrays, 0, Ref<Image>(), block_position * TERRAIN_BLOCK_SIZE, 1, faces, triangle_count);
		}
		std::sort(faces.begin(), faces.end());
		return faces;
	}

	VoxelTerrain *_terrain = nullptr;
	ViewerID _viewer_id;
	unsigned int _idle_update_count = 0;
};

} // namespace

// Outside of the bounds is air, so nothing is missing there
void test_cubes_chunk_borders_terrain_bounds() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Box3i bounds(Vector3i(-32, -32, -32), Vector3i(64, 64, 64));
	TerrainTester tester(*tree, bounds, Vector3(1, 1, 1), 64);
	tester.check_faces(bounds, bounds);
}

// The faces of all voxels in the view distance are there, also if what is next to them is not meshed
void test_cubes_chunk_borders_terrain_view() {
	SceneTree *tree = get_scene_tree();
	if (tree == nullptr) {
		return;
	}
	const Box3i bounds(Vector3i(-512, -512, -512), Vector3i(1024, 1024, 1024));
	TerrainTester tester(*tree, bounds, Vector3(1, 1, 1), 32);
	tester.check_faces(Box3i(Vector3i(-32, -32, -32), Vector3i(64, 64, 64)), bounds);
	// Two chunks along X and one chunk down
	tester.set_viewer_position(Vector3(33, -1, 1));
	tester.check_faces(Box3i(Vector3i(0, -48, -32), Vector3i(64, 64, 64)), bounds);
}

} // namespace zylann::voxel::tests
