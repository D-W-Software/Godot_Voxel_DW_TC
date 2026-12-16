#include "test_voxel_terrain_visibility_range.h"
#include "../../terrain/fixed_lod/voxel_mesh_block_vt.h"
#include "../../terrain/fixed_lod/voxel_terrain.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

// Fork patch: `VoxelTerrain.mesh_visibility_range`
void test_voxel_terrain_mesh_visibility_range_property() {
	VoxelTerrain *terrain = memnew(VoxelTerrain);
	ZN_TEST_ASSERT(terrain->get_mesh_visibility_range() == 0);
	terrain->set_mesh_visibility_range(6);
	ZN_TEST_ASSERT(terrain->get_mesh_visibility_range() == 6);
	terrain->set_mesh_visibility_range(0);
	ZN_TEST_ASSERT(terrain->get_mesh_visibility_range() == 0);
	memdelete(terrain);
}

namespace {

Ref<ArrayMesh> make_triangle_mesh() {
	PackedVector3Array vertices;
	vertices.push_back(Vector3(0, 0, 0));
	vertices.push_back(Vector3(1, 0, 0));
	vertices.push_back(Vector3(0, 0, 1));
	Array arrays;
	arrays.resize(ArrayMesh::ARRAY_MAX);
	arrays[ArrayMesh::ARRAY_VERTEX] = vertices;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(ArrayMesh::PRIMITIVE_TRIANGLES, arrays);
	return mesh;
}

void set_block_mesh(VoxelMeshBlockVT &block, Ref<Mesh> mesh, Ref<Mesh> shadow_occluder_mesh) {
	block.set_mesh(
			mesh,
			GeometryInstance3D::GI_MODE_DISABLED,
			RenderingServerEnums::SHADOW_CASTING_SETTING_ON,
			1,
			shadow_occluder_mesh
#ifdef TOOLS_ENABLED
			,
			RenderingServerEnums::SHADOW_CASTING_SETTING_SHADOWS_ONLY
#endif
	);
}

} // namespace

// The range is kept by the block whether or not it has instances yet, and is applied to the instances it creates
// later (mesh and shadow occluder) as well as to existing ones.
void test_voxel_mesh_block_visibility_range() {
	Ref<ArrayMesh> mesh = make_triangle_mesh();

	VoxelMeshBlockVT block(Vector3i(1, 0, 2), 16);
	ZN_TEST_ASSERT(block.get_visibility_range_end() == 0.f);

	// Set before the block has a mesh
	block.set_visibility_range_end(64.f);
	ZN_TEST_ASSERT(block.get_visibility_range_end() == 64.f);
	set_block_mesh(block, mesh, mesh);
	ZN_TEST_ASSERT(block.has_mesh());
	ZN_TEST_ASSERT(block.shadow_occluder.is_valid());
	ZN_TEST_ASSERT(block.get_visibility_range_end() == 64.f);

	// Changed while it has one, then turned off
	block.set_visibility_range_end(128.f);
	ZN_TEST_ASSERT(block.get_visibility_range_end() == 128.f);
	block.set_visibility_range_end(0.f);
	ZN_TEST_ASSERT(block.get_visibility_range_end() == 0.f);

	// Remeshed without a shadow occluder
	set_block_mesh(block, mesh, Ref<Mesh>());
	ZN_TEST_ASSERT(block.has_mesh());
	ZN_TEST_ASSERT(!block.shadow_occluder.is_valid());

	block.drop_mesh();
	ZN_TEST_ASSERT(!block.has_mesh());
}

} // namespace zylann::voxel::tests
