#include "test_raycast.h"
#include "../../edition/raycast.h"
#include "../../generators/graph/voxel_generator_graph.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/cubes/voxel_mesher_cubes.h"
#include "../../storage/voxel_data.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/testing/test_macros.h"

namespace zylann::voxel::tests {

void test_raycast_sdf() {
	const unsigned int approx_steps = 5;

	// Very basic test with a flat plane
	{
		const float plane_height = 5.f;

		VoxelData data;
		data.set_bounds(Box3i::from_min_max(Vector3iUtil::create(-100), Vector3iUtil::create(100)));

		{
			std::shared_ptr<VoxelBuffer> vb_p = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			VoxelBuffer &vb = *vb_p;

			vb.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
			for (int rz = 0; rz < vb.get_size().z; ++rz) {
				for (int rx = 0; rx < vb.get_size().x; ++rx) {
					for (int ry = 0; ry < vb.get_size().y; ++ry) {
						const float gy = ry;
						const float sd = gy - plane_height;
						vb.set_voxel_f(sd, Vector3i(rx, ry, rz), VoxelBuffer::CHANNEL_SDF);
					}
				}
			}

			VoxelDataBlock block(vb_p, 0);
			block.set_edited(true);

			data.try_set_block(Vector3i(0, 0, 0), block);
		}

		{
			// Raycast from integer coordinates
			const Vector3 ray_origin(5, plane_height + 2, 5);
			Ref<VoxelRaycastResult> hit = raycast_sdf(data, ray_origin, Vector3i(0, -1, 0), 10.0, approx_steps, true);
			ZN_TEST_ASSERT(hit.is_valid());
			ZN_TEST_ASSERT(Math::is_equal_approx(hit->distance_along_ray, 2.f));
			ZN_TEST_ASSERT(hit->normal.is_equal_approx(Vector3(0, 1, 0)));
		}
		{
			// Raycast from decimal coordinates
			const Vector3 ray_origin(5.2, plane_height + 2.2, 5.2);
			Ref<VoxelRaycastResult> hit = raycast_sdf(data, ray_origin, Vector3i(0, -1, 0), 10.0, approx_steps, true);
			ZN_TEST_ASSERT(hit.is_valid());
			ZN_TEST_ASSERT(Math::is_equal_approx(hit->distance_along_ray, 2.2f));
			ZN_TEST_ASSERT(hit->normal.is_equal_approx(Vector3(0, 1, 0)));
		}
	}

	// Very basic test with a sphere
	{
		const int sphere_radius = 5;

		VoxelData data;
		data.set_bounds(Box3i::from_min_max(Vector3iUtil::create(-100), Vector3iUtil::create(100)));

		{
			std::shared_ptr<VoxelBuffer> vb_p = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
			VoxelBuffer &vb = *vb_p;

			vb.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
			for (int rz = 0; rz < vb.get_size().z; ++rz) {
				for (int rx = 0; rx < vb.get_size().x; ++rx) {
					for (int ry = 0; ry < vb.get_size().y; ++ry) {
						const float sd = math::length(Vector3f(rx, ry, rz)) - static_cast<float>(sphere_radius);
						vb.set_voxel_f(sd, Vector3i(rx, ry, rz), VoxelBuffer::CHANNEL_SDF);
					}
				}
			}

			VoxelDataBlock block(vb_p, 0);
			block.set_edited(true);

			data.try_set_block(Vector3i(0, 0, 0), block);
		}

		{
			// Raycast in diagonal across all axes

			const Vector3 ray_origin(sphere_radius, sphere_radius, sphere_radius);
			const Vector3 ray_dir = Vector3(-1, -1, -1).normalized();
			Ref<VoxelRaycastResult> hit = raycast_sdf(data, ray_origin, ray_dir, 10.0, approx_steps, true);
			ZN_TEST_ASSERT(hit.is_valid());

			const float expected_distance = ray_origin.distance_to(Vector3(1, 1, 1).normalized() * sphere_radius);
			const float found_distance = hit->distance_along_ray;
			ZN_TEST_ASSERT(math::abs(expected_distance - found_distance) < 0.05f);

			const Vector3 expected_normal = Vector3(1, 1, 1).normalized();
			ZN_TEST_ASSERT(hit->normal.is_equal_approx(expected_normal));
		}
	}
}

void test_raycast_blocky() {
	VoxelData data;
	data.set_bounds(Box3i::from_min_max(Vector3iUtil::create(-100), Vector3iUtil::create(100)));

	const float slab_height = 0.3f;

	// const int air_id = 0;
	const int cube_id = 1;
	const int slab_id = 2;

	const int floor_height = 2;

	const uint32_t collision_mask = 0xffffffff;

	const Vector3i slab_position(5, floor_height, 5);

	Ref<VoxelMesherBlocky> mesher;
	{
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
		{
			Ref<VoxelBlockyModelCube> slab;
			slab.instantiate();
			slab->set_height(slab_height);
			library->add_model(slab);
		}

		library->bake();

		mesher.instantiate();
		mesher->set_library(library);
	}

	{
		std::shared_ptr<VoxelBuffer> vb_p = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
		VoxelBuffer &vb = *vb_p;

		vb.create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
		vb.fill_area(
				cube_id,
				Vector3i(0, 0, 0),
				Vector3i(vb.get_size().x, floor_height, vb.get_size().z),
				VoxelBuffer::CHANNEL_TYPE
		);
		vb.set_voxel(slab_id, slab_position, VoxelBuffer::CHANNEL_TYPE);

		VoxelDataBlock block(vb_p, 0);
		block.set_edited(true);

		data.try_set_block(Vector3i(0, 0, 0), block);
	}

	{
		// Raycast the ground away from the slab

		const Vector3 ray_origin(slab_position.x + 1.5, slab_position.y + 2, slab_position.z);
		const Vector3 ray_dir(0, -1, 0);

		Ref<VoxelRaycastResult> hit = raycast_blocky(data, **mesher, ray_origin, ray_dir, 10, collision_mask);

		ZN_TEST_ASSERT(hit.is_valid());

		const Vector3i expected_hit_position(math::floor(ray_origin.x), floor_height - 1, math::floor(ray_origin.z));
		ZN_TEST_ASSERT(hit->position == expected_hit_position);

		ZN_TEST_ASSERT(hit->previous_position == expected_hit_position + Vector3i(0, 1, 0));

		ZN_TEST_ASSERT(hit->normal == Vector3i(0, 1, 0));
	}

	{
		// Raycast the slab

		const Vector3 ray_origin(slab_position.x, slab_position.y + 2, slab_position.z);
		const Vector3 ray_dir(0, -1, 0);

		Ref<VoxelRaycastResult> hit = raycast_blocky(data, **mesher, ray_origin, ray_dir, 10, collision_mask);

		ZN_TEST_ASSERT(hit.is_valid());

		ZN_TEST_ASSERT(hit->position == slab_position);

		ZN_TEST_ASSERT(hit->previous_position == slab_position + Vector3i(0, 1, 0));

		ZN_TEST_ASSERT(hit->normal == Vector3i(0, 1, 0));

		const float expected_distance = ray_origin.y - (static_cast<float>(slab_position.y) + slab_height);
		ZN_TEST_ASSERT(Math::is_equal_approx(hit->distance_along_ray, expected_distance));
	}
}

void test_raycast_blocky_no_cache_graph() {
	using namespace pg;

	Ref<VoxelGeneratorGraph> graph;
	graph.instantiate();

	const int floor_height = 5;

	const int air_id = 0;
	const int cube_id = 1;

	// Make flat world with ground below Y=5
	{
		Ref<VoxelGraphFunction> main = graph->get_main_function();

		const uint32_t n_in_y = main->create_node(VoxelGraphFunction::NODE_INPUT_Y);
		const uint32_t n_select = main->create_node(VoxelGraphFunction::NODE_SELECT);
		const uint32_t n_out_type = main->create_node(VoxelGraphFunction::NODE_OUTPUT_TYPE);

		const int threshold_param_index = 0;
		main->set_node_param(n_select, threshold_param_index, floor_height);
		main->set_node_default_input(n_select, 0, cube_id);
		main->set_node_default_input(n_select, 1, air_id);

		main->add_connection(n_in_y, 0, n_select, 2);
		main->add_connection(n_select, 0, n_out_type, 0);

		const CompilationResult result = graph->compile(false);
		ZN_TEST_ASSERT(result.success);
	}

	VoxelData data;
	data.set_bounds(Box3i::from_min_max(Vector3iUtil::create(-100), Vector3iUtil::create(100)));
	data.set_generator(graph);
	data.set_streaming_enabled(false);
	data.set_full_load_completed(true);

	Ref<VoxelMesherBlocky> mesher;
	{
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
	}

	const Vector3 ray_origin(10.0, 20.0, 15.0);
	const Vector3 ray_dir(0, -1, 0);

	const uint32_t collision_mask = 0xffffffff;

	const int v1 = graph->generate_single(Vector3i(0, floor_height, 0), VoxelBuffer::CHANNEL_TYPE).i;
	const int v0 = graph->generate_single(Vector3i(0, floor_height - 1, 0), VoxelBuffer::CHANNEL_TYPE).i;

	ZN_TEST_ASSERT(v1 == air_id);
	ZN_TEST_ASSERT(v0 == cube_id);

	Ref<VoxelRaycastResult> hit = raycast_blocky(data, **mesher, ray_origin, ray_dir, 20, collision_mask);

	ZN_TEST_ASSERT(hit.is_valid());
	ZN_TEST_ASSERT(hit->position == Vector3i(10, floor_height - 1, 15));
}

namespace {

const int TEST_BOXES_MODEL_ID = 1;

// Makes a library with an empty model, and a model having the given collision boxes
Ref<VoxelMesherBlocky> make_mesher_with_collision_boxes(Span<const AABB> boxes) {
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();

	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	library->add_model(air);

	Ref<VoxelBlockyModelCube> model;
	model.instantiate();
	model->set_collision_aabbs(boxes);
	library->add_model(model);

	library->bake();

	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

void set_single_voxel(
		VoxelData &data,
		const Vector3i position,
		const int id,
		const VoxelBuffer::ChannelId channel = VoxelBuffer::CHANNEL_TYPE
) {
	data.set_bounds(Box3i::from_min_max(Vector3iUtil::create(-100), Vector3iUtil::create(100)));

	std::shared_ptr<VoxelBuffer> vb = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	vb->create(Vector3iUtil::create(1 << constants::DEFAULT_BLOCK_SIZE_PO2));
	vb->set_voxel(id, position, channel);

	VoxelDataBlock block(vb, 0);
	block.set_edited(true);
	data.try_set_block(Vector3i(0, 0, 0), block);
}

} // namespace

void test_raycast_blocky_nearest_box() {
	// Stairs: a slab at the bottom, and a step covering the half of the voxel towards +X
	const AABB slab(Vector3(0, 0, 0), Vector3(1, 0.5, 1));
	const AABB step(Vector3(0.5, 0.5, 0), Vector3(0.5, 0.5, 1));

	FixedArray<FixedArray<AABB, 2>, 2> orders;
	orders[0][0] = slab;
	orders[0][1] = step;
	orders[1][0] = step;
	orders[1][1] = slab;

	const Vector3i voxel_position(5, 5, 5);
	const uint32_t collision_mask = 0xffffffff;

	VoxelData data;
	set_single_voxel(data, voxel_position, TEST_BOXES_MODEL_ID);

	for (unsigned int i = 0; i < orders.size(); ++i) {
		Ref<VoxelMesherBlocky> mesher = make_mesher_with_collision_boxes(to_span_const(orders[i]));

		{
			// From above, through the step then the slab
			const Vector3 ray_origin = Vector3(voxel_position) + Vector3(0.75, 3, 0.5);
			Ref<VoxelRaycastResult> hit =
					raycast_blocky(data, **mesher, ray_origin, Vector3(0, -1, 0), 10, collision_mask);

			ZN_TEST_ASSERT(hit.is_valid());
			ZN_TEST_ASSERT(hit->position == voxel_position);
			ZN_TEST_ASSERT(Math::is_equal_approx(hit->distance_along_ray, 2.f));
			ZN_TEST_ASSERT(hit->normal.is_equal_approx(Vector3(0, 1, 0)));
		}
		{
			// Going down towards +X, through the side of the step then the top of the slab
			const Vector3 target = Vector3(voxel_position) + Vector3(0.5, 0.6, 0.5);
			const Vector3 ray_dir = Vector3(1, -1, 0).normalized();
			const Vector3 ray_origin = target - ray_dir * 2;
			Ref<VoxelRaycastResult> hit = raycast_blocky(data, **mesher, ray_origin, ray_dir, 10, collision_mask);

			ZN_TEST_ASSERT(hit.is_valid());
			ZN_TEST_ASSERT(hit->position == voxel_position);
			ZN_TEST_ASSERT(Math::abs(hit->distance_along_ray - 2.f) < 0.001f);
			ZN_TEST_ASSERT(hit->normal.is_equal_approx(Vector3(-1, 0, 0)));
		}
	}
}

void test_raycast_blocky_transformed_terrain() {
	const AABB box(Vector3(0, 0, 0), Vector3(1, 1, 1));
	Ref<VoxelMesherBlocky> mesher = make_mesher_with_collision_boxes(Span<const AABB>(&box, 1));

	const Vector3i voxel_position(5, 5, 5);
	const uint32_t collision_mask = 0xffffffff;

	VoxelData data;
	set_single_voxel(data, voxel_position, TEST_BOXES_MODEL_ID);

	const Basis rotation(Vector3(1, 2, 3).normalized(), 0.7);

	FixedArray<Basis, 4> bases;
	// Uniform scale
	bases[0] = rotation * Basis::from_scale(Vector3(2, 2, 2));
	// Different scale on each axis of the terrain
	bases[1] = rotation * Basis::from_scale(Vector3(0.5, 2, 3));
	// Scaled after being turned, as under a scaled parent. Voxels are skewed.
	bases[2] = Basis::from_scale(Vector3(0.5, 2, 3)) * rotation;
	// Mirrored
	bases[3] = rotation * Basis::from_scale(Vector3(2, -2, 2));

	// Hits the top face of the voxel at an angle
	const Vector3 origin_local = Vector3(voxel_position) + Vector3(0.2, 3, 0.3);
	const Vector3 target_local = Vector3(voxel_position) + Vector3(0.6, 1, 0.5);

	for (unsigned int i = 0; i < bases.size(); ++i) {
		const Transform3D to_world(bases[i], Vector3(10, -20, 30));

		const Vector3 origin_world = to_world.xform(origin_local);
		const Vector3 target_world = to_world.xform(target_local);
		const float expected_distance = origin_world.distance_to(target_world);
		const Vector3 dir_world = (target_world - origin_world).normalized();

		Ref<VoxelRaycastResult> hit = raycast_generic_world(
				data, mesher, to_world, origin_world, dir_world, expected_distance * 2.f, collision_mask, 0, true
		);

		ZN_TEST_ASSERT(hit.is_valid());
		ZN_TEST_ASSERT(hit->position == voxel_position);
		ZN_TEST_ASSERT(Math::abs(hit->distance_along_ray - expected_distance) < 0.001f);

		// The normal has length 1, is perpendicular to both sides of the face, and points towards the ray's origin
		const Vector3 normal = hit->normal;
		ZN_TEST_ASSERT(Math::abs(normal.length() - 1.f) < 0.001f);
		ZN_TEST_ASSERT(Math::abs(normal.dot(to_world.basis.xform(Vector3(1, 0, 0)))) < 0.001f);
		ZN_TEST_ASSERT(Math::abs(normal.dot(to_world.basis.xform(Vector3(0, 0, 1)))) < 0.001f);
		ZN_TEST_ASSERT(normal.dot(dir_world) < 0.f);
	}
}

void test_raycast_cubes() {
	Ref<VoxelMesherCubes> mesher;
	mesher.instantiate();

	const Vector3i voxel_position(5, 5, 5);
	const Vector3 voxel_center = Vector3(voxel_position) + Vector3(0.5, 0.5, 0.5);
	const uint32_t collision_mask = 0xffffffff;

	VoxelData data;
	set_single_voxel(data, voxel_position, 1, VoxelBuffer::CHANNEL_COLOR);

	const Basis rotation(Vector3(1, 2, 3).normalized(), 0.7);

	FixedArray<Transform3D, 4> transforms;
	transforms[0] = Transform3D();
	// Uniform scale
	transforms[1] = Transform3D(Basis::from_scale(Vector3(2, 2, 2)), Vector3(10, -20, 30));
	// Different scale on each axis of the terrain
	transforms[2] = Transform3D(rotation * Basis::from_scale(Vector3(0.5, 2, 3)), Vector3(10, -20, 30));
	// Mirrored
	transforms[3] = Transform3D(rotation * Basis::from_scale(Vector3(2, -2, 2)), Vector3(10, -20, 30));

	for (unsigned int transform_index = 0; transform_index < transforms.size(); ++transform_index) {
		const Transform3D to_world = transforms[transform_index];

		for (unsigned int side = 0; side < 6; ++side) {
			const unsigned int axis = side / 2;
			Vector3i side_normal;
			side_normal[axis] = (side % 2) == 0 ? -1 : 1;

			Vector3 tangent0;
			Vector3 tangent1;
			tangent0[(axis + 1) % 3] = 1;
			tangent1[(axis + 2) % 3] = 1;

			// Hits the side at an angle
			const Vector3 target_local = voxel_center + Vector3(side_normal) * 0.5 + tangent0 * 0.1 + tangent1 * 0.2;
			const Vector3 origin_local = target_local + Vector3(side_normal) * 2.2 + tangent0 * 0.6 - tangent1 * 0.4;

			const Vector3 origin_world = to_world.xform(origin_local);
			const Vector3 target_world = to_world.xform(target_local);
			const float expected_distance = origin_world.distance_to(target_world);
			const Vector3 dir_world = (target_world - origin_world).normalized();

			Ref<VoxelRaycastResult> hit = raycast_generic_world(
					data, mesher, to_world, origin_world, dir_world, expected_distance * 2.f, collision_mask, 0, true
			);

			ZN_TEST_ASSERT(hit.is_valid());
			ZN_TEST_ASSERT(hit->position == voxel_position);
			ZN_TEST_ASSERT(hit->previous_position == voxel_position + side_normal);
			ZN_TEST_ASSERT(Math::abs(hit->distance_along_ray - expected_distance) < 0.001f);

			// The axes of these terrains stay perpendicular, so the normal is along the transformed axis
			const Vector3 expected_normal = to_world.basis.xform(Vector3(side_normal)).normalized();
			ZN_TEST_ASSERT(hit->normal.distance_to(expected_normal) < 0.001f);
		}
	}

	// The voxel containing the origin of the ray is not tested, so a ray leaving it does not hit it
	{
		Ref<VoxelRaycastResult> hit = raycast_generic_world(
				data, mesher, Transform3D(), voxel_center, Vector3(0, -1, 0), 10.f, collision_mask, 0, true
		);
		ZN_TEST_ASSERT(hit.is_null());
	}
}

} // namespace zylann::voxel::tests
