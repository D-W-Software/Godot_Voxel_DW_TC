#include "test_blocky_face_sorter.h"
#include "../../meshers/blocky/blocky_face_sorter.h"
#include "../../meshers/blocky/voxel_blocky_fluid.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_blocky_model_fluid.h"
#include "../../meshers/blocky/voxel_blocky_model_mesh.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../storage/voxel_buffer.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/print_string.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/profiling_clock.h"
#include "../../util/testing/test_macros.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace zylann::voxel::tests {

namespace {

using blocky::FaceSorter;

// Mesh made of axis-aligned quads, each having its own 4 vertices and 6 indices
struct QuadMesh {
	StdVector<Vector3f> positions;
	StdVector<int> indices;
	StdVector<Box3f> quads;

	void add_quad(const Vector3f min, const Vector3f max) {
		unsigned int axis = 0;
		while (axis < 2 && min[axis] != max[axis]) {
			++axis;
		}
		const unsigned int u = (axis + 1) % 3;
		const unsigned int v = (axis + 2) % 3;
		const int first = positions.size();
		Vector3f p = min;
		positions.push_back(p);
		p[u] = max[u];
		positions.push_back(p);
		p[v] = max[v];
		positions.push_back(p);
		p[u] = min[u];
		positions.push_back(p);
		for (const int i : { 0, 2, 1, 0, 3, 2 }) {
			indices.push_back(first + i);
		}
		quads.push_back(Box3f::from_min_max(min, max));
	}

	void add_box(const Vector3f min, const Vector3f max) {
		for (unsigned int axis = 0; axis < 3; ++axis) {
			Vector3f side_max = max;
			side_max[axis] = min[axis];
			add_quad(min, side_max);
			Vector3f side_min = min;
			side_min[axis] = max[axis];
			add_quad(side_min, max);
		}
	}
};

// Reference: tells if a line of sight starting at the camera goes through quad `a`, then through quad `b`.
// Points of `a`, relative to the camera and scaled by `s`, are in `b`. If that works for some `s > 1`, `a` covers `b`.
bool covers(const Box3f &a, const Box3f &b, const Vector3f camera) {
	static constexpr double EPSILON = 0.000001;
	double s_min = 1.0;
	double s_max = std::numeric_limits<double>::infinity();
	bool parallel = false;
	double parallel_s = 0.0;

	for (unsigned int axis = 0; axis < 3; ++axis) {
		const double a0 = double(a.min[axis]) - camera[axis];
		const double a1 = double(a.max[axis]) - camera[axis];
		const double b0 = double(b.min[axis]) - camera[axis];
		const double b1 = double(b.max[axis]) - camera[axis];
		const bool a_flat = a0 == a1;
		const bool b_flat = b0 == b1;
		if ((a_flat && a0 == 0.0) || (b_flat && b0 == 0.0)) {
			// Seen from the side, so nothing is visible
			return false;
		}
		if (a_flat && b_flat) {
			parallel = true;
			parallel_s = b0 / a0;
			continue;
		}
		// a0 * s < b1 and -a1 * s < -b0
		const double factors[2] = { a0, -a1 };
		const double limits[2] = { b1, -b0 };
		for (unsigned int i = 0; i < 2; ++i) {
			if (factors[i] > 0.0) {
				s_max = math::min(s_max, limits[i] / factors[i]);
			} else if (factors[i] < 0.0) {
				s_min = math::max(s_min, limits[i] / factors[i]);
			} else if (limits[i] <= 0.0) {
				return false;
			}
		}
	}

	if (parallel) {
		return parallel_s > s_min + EPSILON && parallel_s < s_max - EPSILON;
	}
	return s_min + EPSILON < s_max;
}

// Checks that indices have the same triangles as the mesh, both triangles of quads being next to each other.
// Returns the order of quads.
StdVector<unsigned int> get_quad_order(const QuadMesh &mesh, const StdVector<int> &indices) {
	ZN_TEST_ASSERT(indices.size() == mesh.indices.size());
	StdVector<unsigned int> order;
	StdVector<bool> found;
	found.resize(mesh.quads.size(), false);
	for (unsigned int i = 0; i < indices.size(); i += 6) {
		const unsigned int quad_index = indices[i] / 4;
		ZN_TEST_ASSERT(!found[quad_index]);
		found[quad_index] = true;
		for (unsigned int j = 0; j < 6; ++j) {
			ZN_TEST_ASSERT(indices[i + j] == mesh.indices[quad_index * 6 + j]);
		}
		order.push_back(quad_index);
	}
	return order;
}

unsigned int count_errors(const QuadMesh &mesh, const StdVector<unsigned int> &order, const Vector3f camera) {
	unsigned int count = 0;
	for (unsigned int i = 0; i < order.size(); ++i) {
		for (unsigned int j = i + 1; j < order.size(); ++j) {
			if (covers(mesh.quads[order[i]], mesh.quads[order[j]], camera)) {
				++count;
			}
		}
	}
	return count;
}

unsigned int count_errors_with_center_distances(const QuadMesh &mesh, const Vector3f camera) {
	StdVector<unsigned int> order;
	for (unsigned int i = 0; i < mesh.quads.size(); ++i) {
		order.push_back(i);
	}
	std::stable_sort(order.begin(), order.end(), [&mesh, camera](const unsigned int a, const unsigned int b) {
		const Vector3f ca = (mesh.quads[a].min + mesh.quads[a].max) * 0.5f;
		const Vector3f cb = (mesh.quads[b].min + mesh.quads[b].max) * 0.5f;
		return math::distance_squared(ca, camera) > math::distance_squared(cb, camera);
	});
	return count_errors(mesh, order, camera);
}

float get_random_float(RandomPCG &rng, const float min, const float max) {
	return math::lerp(min, max, rng.randf());
}

Vector3f get_random_position(RandomPCG &rng, const float min, const float max) {
	const float x = get_random_float(rng, min, max);
	const float y = get_random_float(rng, min, max);
	const float z = get_random_float(rng, min, max);
	return Vector3f(x, y, z);
}

// Gets a random position between planes, sometimes exactly on them, or far away
Vector3f get_random_position_in_box(RandomPCG &rng, const Box3f &box) {
	Vector3f pos;
	for (unsigned int axis = 0; axis < 3; ++axis) {
		const bool min_infinite = std::isinf(box.min[axis]);
		const bool max_infinite = std::isinf(box.max[axis]);
		const float extent = rng.rand() % 2 == 0 ? 2.f : 100.f;
		const float min = min_infinite ? (max_infinite ? -extent : box.max[axis] - extent) : box.min[axis];
		const float max = max_infinite ? (min_infinite ? extent : box.min[axis] + extent) : box.max[axis];
		const uint32_t r = rng.rand() % 8;
		if (r == 0 && !min_infinite) {
			pos[axis] = min;
		} else if (r == 1 && !max_infinite) {
			// The box includes its borders, but `sort` would choose the next box
			pos[axis] = max;
		} else {
			pos[axis] = math::clamp(get_random_float(rng, min, max), min, max);
		}
	}
	return pos;
}

bool is_strictly_inside(const Box3f &box, const Vector3f pos) {
	return pos.x < box.max.x && pos.y < box.max.y && pos.z < box.max.z && box.contains(pos);
}

// Checks orders obtained from cameras around and inside of a mesh located between 0 and `size`, and that they remain
// right as long as the camera doesn't cross planes.
void check_sorting(const QuadMesh &mesh, const float size, RandomPCG &rng, const unsigned int camera_count) {
	FaceSorter sorter;
	sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
	ZN_TEST_ASSERT(sorter.is_sorting_needed());

	StdVector<int> indices;
	StdVector<int> other_indices;

	for (unsigned int i = 0; i < camera_count; ++i) {
		const float margin = i % 2 == 0 ? 0.f : (i % 4 == 1 ? 2.f : 50.f);
		const Vector3f camera = get_random_position(rng, -margin, size + margin);
		const Box3f box = sorter.sort(camera, indices);
		ZN_TEST_ASSERT(box.contains(camera));
		const StdVector<unsigned int> order = get_quad_order(mesh, indices);
		ZN_TEST_ASSERT(count_errors(mesh, order, camera) == 0);

		for (unsigned int j = 0; j < 4; ++j) {
			const Vector3f other_camera = get_random_position_in_box(rng, box);
			ZN_TEST_ASSERT(box.contains(other_camera));
			ZN_TEST_ASSERT(count_errors(mesh, order, other_camera) == 0);
			if (is_strictly_inside(box, other_camera)) {
				sorter.sort(other_camera, other_indices);
				ZN_TEST_ASSERT(other_indices == indices);
			}
		}
	}
}

// Splits a box several times with planes, leaves some parts empty, and shrinks others
void add_random_boxes(
		QuadMesh &mesh,
		RandomPCG &rng,
		const Vector3f min,
		const Vector3f max,
		const unsigned int depth
) {
	const uint32_t r = rng.rand() % 8;
	if (depth > 0 && r < 6) {
		const unsigned int axis = rng.rand() % 3;
		const float split = min[axis] + (max[axis] - min[axis]) * static_cast<float>(1 + rng.rand() % 7) / 8.f;
		Vector3f split_max = max;
		Vector3f split_min = min;
		split_max[axis] = split;
		split_min[axis] = split;
		add_random_boxes(mesh, rng, min, split_max, depth - 1);
		add_random_boxes(mesh, rng, split_min, max, depth - 1);
		return;
	}
	if (r == 6) {
		return;
	}
	const Vector3f shrink = (max - min) * (static_cast<float>(rng.rand() % 3) * 0.125f);
	mesh.add_box(min + shrink, max - shrink);
	if (rng.rand() % 4 == 0) {
		// Something inside of it
		const Vector3f inner_shrink = (max - min) * 0.375f;
		mesh.add_box(min + inner_shrink, max - inner_shrink);
	}
}

QuadMesh make_random_mesh(RandomPCG &rng, const int size, const bool models) {
	QuadMesh mesh;
	for (int z = 0; z < size; ++z) {
		for (int x = 0; x < size; ++x) {
			for (int y = 0; y < size; ++y) {
				if (rng.rand() % 2 == 0) {
					continue;
				}
				const Vector3f pos(x, y, z);
				if (models) {
					add_random_boxes(mesh, rng, pos, pos + Vector3f(1.f), 3);
				} else {
					mesh.add_box(pos, pos + Vector3f(1.f));
				}
			}
		}
	}
	// Something to sort in every case
	mesh.add_box(Vector3f(0.f), Vector3f(1.f));
	return mesh;
}

void sort_mesh(const QuadMesh &mesh, const Vector3f camera, StdVector<unsigned int> &out_order) {
	FaceSorter sorter;
	sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
	StdVector<int> indices;
	sorter.sort(camera, indices);
	out_order = get_quad_order(mesh, indices);
}

} // namespace

void test_blocky_face_sorter_reference() {
	const Box3f x0 = Box3f::from_min_max(Vector3f(0, 0, 0), Vector3f(0, 1, 1));
	const Box3f x1 = Box3f::from_min_max(Vector3f(1, 0, 0), Vector3f(1, 1, 1));
	const Box3f y1 = Box3f::from_min_max(Vector3f(0, 1, 0), Vector3f(1, 1, 1));
	const Box3f far_x1 = Box3f::from_min_max(Vector3f(1, 5, 0), Vector3f(1, 6, 1));

	// Parallel
	ZN_TEST_ASSERT(covers(x0, x1, Vector3f(-1, 0.5, 0.5)));
	ZN_TEST_ASSERT(!covers(x1, x0, Vector3f(-1, 0.5, 0.5)));
	ZN_TEST_ASSERT(covers(x1, x0, Vector3f(2, 0.5, 0.5)));
	ZN_TEST_ASSERT(!covers(x0, x1, Vector3f(0.5, 0.5, 0.5)));
	ZN_TEST_ASSERT(!covers(x1, x0, Vector3f(0.5, 0.5, 0.5)));
	ZN_TEST_ASSERT(!covers(x0, far_x1, Vector3f(-1, 0.5, 0.5)));
	ZN_TEST_ASSERT(covers(x0, far_x1, Vector3f(-0.1, 0.5, 0.5)));
	// Perpendicular
	ZN_TEST_ASSERT(covers(x0, y1, Vector3f(-1, 0.5, 0.5)));
	ZN_TEST_ASSERT(!covers(y1, x0, Vector3f(-1, 0.5, 0.5)));
	ZN_TEST_ASSERT(covers(y1, x0, Vector3f(0.5, 2, 0.5)));
	ZN_TEST_ASSERT(!covers(x0, y1, Vector3f(0.5, 2, 0.5)));
	// Next to each other as seen from there
	ZN_TEST_ASSERT(!covers(x0, y1, Vector3f(-1, 2, 0.5)));
	ZN_TEST_ASSERT(!covers(y1, x0, Vector3f(-1, 2, 0.5)));
	// Seen from the side
	ZN_TEST_ASSERT(!covers(x0, x1, Vector3f(0, 0.5, 0.5)));
}

void test_blocky_face_sorter_not_needed() {
	FaceSorter sorter;
	StdVector<int> indices;
	indices.push_back(42);

	const auto check_not_needed = [&sorter, &indices](const QuadMesh &mesh) {
		sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
		ZN_TEST_ASSERT(!sorter.is_sorting_needed());
		const Box3f box = sorter.sort(Vector3f(1, 2, 3), indices);
		ZN_TEST_ASSERT(indices.size() == 1 && indices[0] == 42);
		for (unsigned int axis = 0; axis < 3; ++axis) {
			ZN_TEST_ASSERT(sorter.get_planes(axis).size() == 0);
			ZN_TEST_ASSERT(std::isinf(box.min[axis]) && box.min[axis] < 0.f);
			ZN_TEST_ASSERT(std::isinf(box.max[axis]) && box.max[axis] > 0.f);
		}
	};

	QuadMesh mesh;
	check_not_needed(mesh);

	// Surface of an ocean
	for (int z = 0; z < 4; ++z) {
		for (int x = 0; x < 4; ++x) {
			mesh.add_quad(Vector3f(x, 3.9375f, z), Vector3f(x + 1, 3.9375f, z + 1));
			check_not_needed(mesh);
		}
	}

	// One face elsewhere is enough
	mesh.add_quad(Vector3f(0, 3, 0), Vector3f(1, 3, 1));
	sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
	ZN_TEST_ASSERT(sorter.is_sorting_needed());

	// Nothing remains from the previous mesh
	check_not_needed(QuadMesh());
}

void test_blocky_face_sorter_planes() {
	FaceSorter sorter;
	{
		// Layers only depend on the height
		QuadMesh mesh;
		for (const float y : { 5.f, 2.f, 3.5f }) {
			mesh.add_quad(Vector3f(0, y, 0), Vector3f(1, y, 1));
			mesh.add_quad(Vector3f(7, y, 0), Vector3f(8, y, 1));
		}
		sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
		ZN_TEST_ASSERT(sorter.get_planes(0).size() == 0);
		ZN_TEST_ASSERT(sorter.get_planes(2).size() == 0);
		const Span<const float> planes = sorter.get_planes(1);
		ZN_TEST_ASSERT(planes.size() == 3);
		ZN_TEST_ASSERT(planes[0] == 2.f && planes[1] == 3.5f && planes[2] == 5.f);
		const Box3f box = sorter.get_valid_box(Vector3f(-20.f, 3.f, 100.f));
		ZN_TEST_ASSERT(box.min.y == 2.f && box.max.y == 3.5f);
		ZN_TEST_ASSERT(
				std::isinf(box.min.x) && std::isinf(box.max.x) && std::isinf(box.min.z) && std::isinf(box.max.z)
		);
	}
	{
		// No planes where there are no faces, also below zero
		QuadMesh mesh;
		mesh.add_box(Vector3f(-3, 0, 0), Vector3f(-2, 1, 1));
		mesh.add_box(Vector3f(7, 0, 0), Vector3f(8, 1, 1));
		sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
		const Span<const float> planes = sorter.get_planes(0);
		ZN_TEST_ASSERT(planes.size() == 4);
		ZN_TEST_ASSERT(planes[0] == -3.f && planes[1] == -2.f && planes[2] == 7.f && planes[3] == 8.f);
		ZN_TEST_ASSERT(sorter.get_planes(1).size() == 2);
		ZN_TEST_ASSERT(sorter.get_planes(2).size() == 2);

		RandomPCG rng;
		rng.seed(131183);
		check_sorting(mesh, 8.f, rng, 200);
	}
}

void test_blocky_face_sorter_cubes() {
	RandomPCG rng;
	rng.seed(131183);
	for (unsigned int i = 0; i < 20; ++i) {
		const int size = 1 + i % 4;
		check_sorting(make_random_mesh(rng, size, false), size, rng, 40);
	}
}

void test_blocky_face_sorter_models() {
	RandomPCG rng;
	rng.seed(131183);
	unsigned int center_error_count = 0;
	for (unsigned int i = 0; i < 40; ++i) {
		const int size = 1 + i % 3;
		const QuadMesh mesh = make_random_mesh(rng, size, true);
		check_sorting(mesh, size, rng, 40);
		center_error_count += count_errors_with_center_distances(mesh, get_random_position(rng, -1.f, size + 1.f));
	}
	// Makes sure these meshes are not too easy
	ZN_TEST_ASSERT(center_error_count > 0);
}

void test_blocky_face_sorter_parallel_faces() {
	RandomPCG rng;
	rng.seed(131183);
	for (unsigned int axis = 0; axis < 3; ++axis) {
		// Faces of any size, several being in the same planes
		QuadMesh mesh;
		for (unsigned int i = 0; i < 100; ++i) {
			Vector3f min = get_random_position(rng, 0.f, 8.f);
			Vector3f max = min + get_random_position(rng, 0.1f, 6.f);
			min[axis] = static_cast<float>(rng.rand() % 64) / 8.f;
			max[axis] = min[axis];
			mesh.add_quad(min, max);
		}
		check_sorting(mesh, 8.f, rng, 100);
	}

	// Faces in the same plane keep their order
	QuadMesh mesh;
	mesh.add_quad(Vector3f(0, 1, 0), Vector3f(1, 1, 1));
	mesh.add_quad(Vector3f(0, 0, 0), Vector3f(1, 0, 1));
	mesh.add_quad(Vector3f(0, 1, 0), Vector3f(1, 1, 1));
	StdVector<unsigned int> order;
	sort_mesh(mesh, Vector3f(0.5, 2, 0.5), order);
	ZN_TEST_ASSERT(order[0] == 1 && order[1] == 0 && order[2] == 2);
	sort_mesh(mesh, Vector3f(0.5, -2, 0.5), order);
	ZN_TEST_ASSERT(order[0] == 0 && order[1] == 2 && order[2] == 1);
	// Also when there are faces in other directions
	mesh.add_quad(Vector3f(0, 0, 0), Vector3f(0, 1, 1));
	sort_mesh(mesh, Vector3f(0.5, 2, 0.5), order);
	ZN_TEST_ASSERT(std::find(order.begin(), order.end(), 0) < std::find(order.begin(), order.end(), 2));
	sort_mesh(mesh, Vector3f(0.5, -2, 0.5), order);
	ZN_TEST_ASSERT(std::find(order.begin(), order.end(), 0) < std::find(order.begin(), order.end(), 2));
}

void test_blocky_face_sorter_overlays() {
	{
		// The base covers something that the overlay doesn't cover
		QuadMesh mesh;
		mesh.add_quad(Vector3f(0.f, 0.f, 0.5f), Vector3f(1.f, 1.f, 0.5f));
		mesh.add_quad(Vector3f(0.f, 0.f, 0.5f), Vector3f(0.4f, 1.f, 0.5f));
		mesh.add_quad(Vector3f(0.5f, 0.f, 0.3f), Vector3f(1.f, 1.f, 0.3f));
		mesh.add_quad(Vector3f(0.f, 0.1f, 0.1f), Vector3f(0.9f, 0.1f, 0.2f));
		StdVector<unsigned int> order;
		sort_mesh(mesh, Vector3f(0.8f, 0.5f, 2.f), order);
		ZN_TEST_ASSERT(std::find(order.begin(), order.end(), 0) < std::find(order.begin(), order.end(), 1));
	}

	RandomPCG rng;
	rng.seed(131183);
	for (unsigned int i = 0; i < 60; ++i) {
		QuadMesh mesh;
		add_random_boxes(mesh, rng, Vector3f(0.f), Vector3f(1.f), 3);
		mesh.add_box(Vector3f(0.f), Vector3f(1.f));

		// Up to 2 overlays on each face, which can overlap each other. They must have the same winding.
		struct Overlay {
			unsigned int base;
			unsigned int quad;
		};
		StdVector<Overlay> overlays;
		const unsigned int base_count = mesh.quads.size();
		for (unsigned int base = 0; base < base_count; ++base) {
			const Box3f quad = mesh.quads[base];
			const unsigned int count = rng.rand() % 3;
			for (unsigned int j = 0; j < count; ++j) {
				Vector3f min = quad.min;
				Vector3f max = quad.max;
				for (unsigned int axis = 0; axis < 3; ++axis) {
					const float size = quad.max[axis] - quad.min[axis];
					min[axis] += size * (static_cast<float>(rng.rand() % 3) * 0.25f);
					max[axis] = min[axis] + size * 0.5f;
				}
				overlays.push_back({ base, static_cast<unsigned int>(mesh.quads.size()) });
				mesh.add_quad(min, max);
			}
		}

		check_sorting(mesh, 1.f, rng, 20);

		StdVector<unsigned int> order;
		StdVector<unsigned int> ranks;
		ranks.resize(mesh.quads.size());
		for (unsigned int camera_index = 0; camera_index < 20; ++camera_index) {
			sort_mesh(mesh, get_random_position(rng, -1.f, 2.f), order);
			for (unsigned int j = 0; j < order.size(); ++j) {
				ranks[order[j]] = j;
			}
			for (const Overlay overlay : overlays) {
				ZN_TEST_ASSERT(ranks[overlay.base] < ranks[overlay.quad]);
			}
		}
	}
}

// Disjoint faces placed freely inside a voxel can overlap in cycles, so orders are not always right (see the limits of
// `FaceSorter`). They should be most of the time.
void test_blocky_face_sorter_inseparable_faces() {
	static constexpr unsigned int MESH_COUNT = 100;
	static constexpr unsigned int CAMERAS_PER_MESH = 20;

	RandomPCG rng;
	rng.seed(131183);

	for (const unsigned int quad_count : { 3u, 10u }) {
		unsigned int wrong_count = 0;
		for (unsigned int mesh_index = 0; mesh_index < MESH_COUNT; ++mesh_index) {
			QuadMesh mesh;
			while (mesh.quads.size() < quad_count) {
				const Vector3f a = get_random_position(rng, 0.01f, 0.99f);
				const Vector3f b = get_random_position(rng, 0.01f, 0.99f);
				const Vector3f min = math::min(a, b);
				Vector3f max = math::max(a, b);
				const unsigned int axis = rng.rand() % 3;
				max[axis] = min[axis];
				bool intersects = false;
				for (const Box3f &quad : mesh.quads) {
					intersects = intersects ||
							(min.x <= quad.max.x && min.y <= quad.max.y && min.z <= quad.max.z && max.x >= quad.min.x &&
							 max.y >= quad.min.y && max.z >= quad.min.z);
				}
				if (!intersects) {
					mesh.add_quad(min, max);
				}
			}
			StdVector<unsigned int> order;
			for (unsigned int i = 0; i < CAMERAS_PER_MESH; ++i) {
				const Vector3f camera = get_random_position(rng, -1.f, 2.f);
				sort_mesh(mesh, camera, order);
				if (count_errors(mesh, order, camera) > 0) {
					++wrong_count;
				}
			}
		}
		const float wrong_ratio = static_cast<float>(wrong_count) / (MESH_COUNT * CAMERAS_PER_MESH);
		print_line(String("Blocky face sorter: {0} random faces in a voxel, wrong for {1}% of cameras")
						   .format(varray(quad_count, 100.f * wrong_ratio)));
		ZN_TEST_ASSERT(wrong_ratio < 0.1f);
	}
}

// No order is right for these, but nothing should be lost
void test_blocky_face_sorter_unsortable() {
	RandomPCG rng;
	rng.seed(131183);
	StdVector<unsigned int> order;
	{
		// Faces crossing each other inside a voxel
		QuadMesh mesh;
		mesh.add_quad(Vector3f(0.5, 0, 0), Vector3f(0.5, 1, 1));
		mesh.add_quad(Vector3f(0, 0.5, 0), Vector3f(1, 0.5, 1));
		mesh.add_quad(Vector3f(0, 0, 0.5), Vector3f(1, 1, 0.5));
		mesh.add_box(Vector3f(0, 0, 0), Vector3f(1, 1, 1));
		for (unsigned int i = 0; i < 50; ++i) {
			sort_mesh(mesh, get_random_position(rng, -1.f, 2.f), order);
		}
	}
	{
		// Positions out of the supported range
		QuadMesh mesh;
		const float inf = std::numeric_limits<float>::infinity();
		mesh.add_box(Vector3f(-1e20f), Vector3f(1e20f));
		mesh.add_box(Vector3f(-inf), Vector3f(3000.f));
		mesh.add_quad(Vector3f(NAN, 0, 0), Vector3f(NAN, 1, 1));
		sort_mesh(mesh, Vector3f(0.5f), order);
		sort_mesh(mesh, Vector3f(NAN), order);
		sort_mesh(mesh, Vector3f(inf), order);
		sort_mesh(mesh, Vector3f(-inf), order);
	}
	{
		// Triangles that are not part of quads
		const Vector3f positions[] = { Vector3f(0, 0, 0), Vector3f(1, 0, 0), Vector3f(0, 1, 0), Vector3f(0, 0, 1) };
		const int indices[] = { 0, 1, 2, 0, 1, 3, 0, 2, 3 };
		FaceSorter sorter;
		sorter.set_mesh(Span<const Vector3f>(positions, 4), Span<const int>(indices, 9));
		ZN_TEST_ASSERT(sorter.is_sorting_needed());
		StdVector<int> sorted_indices;
		// The camera sees the face at z=0 through the two others
		sorter.sort(Vector3f(-1, -1, 5), sorted_indices);
		ZN_TEST_ASSERT(sorted_indices.size() == 9);
		ZN_TEST_ASSERT(sorted_indices[0] == 0 && sorted_indices[1] == 1 && sorted_indices[2] == 2);
		// The camera sees the two others through the face at z=0
		sorter.sort(Vector3f(0.3, 0.3, -5), sorted_indices);
		ZN_TEST_ASSERT(sorted_indices[6] == 0 && sorted_indices[7] == 1 && sorted_indices[8] == 2);
	}
}

namespace {

Ref<ArrayMesh> make_array_mesh(const QuadMesh &src) {
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedInt32Array indices;
	for (const Vector3f p : src.positions) {
		positions.push_back(to_vec3(p));
		normals.push_back(Vector3(0, 1, 0));
		uvs.push_back(Vector2());
	}
	for (const int i : src.indices) {
		indices.push_back(i);
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = positions;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	arrays[Mesh::ARRAY_INDEX] = indices;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	return mesh;
}

// Returns the distance at which a line goes through a triangle, or -1. Lines passing near edges are ignored.
double intersect_triangle(
		const Vector3f origin,
		const Vector3f direction,
		const Vector3f a,
		const Vector3f b,
		const Vector3f c
) {
	const Vector3T<double> o(origin.x, origin.y, origin.z);
	const Vector3T<double> d(direction.x, direction.y, direction.z);
	const Vector3T<double> pa(a.x, a.y, a.z);
	const Vector3T<double> ab = Vector3T<double>(b.x, b.y, b.z) - pa;
	const Vector3T<double> ac = Vector3T<double>(c.x, c.y, c.z) - pa;
	const Vector3T<double> h = math::cross(d, ac);
	const double det = math::dot(ab, h);
	if (std::abs(det) < 0.000001) {
		return -1.0;
	}
	const Vector3T<double> s = o - pa;
	const double u = math::dot(s, h) / det;
	const Vector3T<double> q = math::cross(s, ab);
	const double v = math::dot(d, q) / det;
	if (u < 0.0001 || v < 0.0001 || u + v > 0.9999) {
		return -1.0;
	}
	return math::dot(ac, q) / det;
}

} // namespace

// Compares the order of the output of the mesher with what lines of sight go through. This includes slopes of fluids.
void test_blocky_face_sorter_mesher() {
	enum ModelID { AIR, GLASS, PANE, WATER_0, WATER_1, WATER_2, MODEL_COUNT };

	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	{
		Ref<VoxelBlockyModelEmpty> air;
		air.instantiate();
		library->add_model(air);
	}
	{
		Ref<VoxelBlockyModelCube> glass;
		glass.instantiate();
		glass->set_transparency_index(1);
		library->add_model(glass);
	}
	{
		// Post with an arm on each side
		QuadMesh pane_mesh;
		pane_mesh.add_box(Vector3f(0.4f, 0.f, 0.4f), Vector3f(0.6f, 1.f, 0.6f));
		pane_mesh.add_box(Vector3f(0.f, 0.1f, 0.45f), Vector3f(0.4f, 0.9f, 0.55f));
		pane_mesh.add_box(Vector3f(0.6f, 0.1f, 0.45f), Vector3f(1.f, 0.9f, 0.55f));
		Ref<VoxelBlockyModelMesh> pane;
		pane.instantiate();
		pane->set_mesh(make_array_mesh(pane_mesh));
		pane->set_transparency_index(2);
		library->add_model(pane);
	}
	{
		Ref<VoxelBlockyFluid> fluid;
		fluid.instantiate();
		for (int level = 0; level < 3; ++level) {
			Ref<VoxelBlockyModelFluid> water;
			water.instantiate();
			water->set_fluid(fluid);
			water->set_level(level);
			water->set_transparency_index(3);
			library->add_model(water);
		}
	}
	library->bake();

	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);

	RandomPCG rng;
	rng.seed(131183);

	static constexpr int SIZE = 4;
	unsigned int compared_count = 0;
	unsigned int slope_count = 0;

	for (unsigned int block_index = 0; block_index < 20; ++block_index) {
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		voxels.create(Vector3iUtil::create(SIZE + 2));
		for (int z = 0; z < SIZE + 2; ++z) {
			for (int x = 0; x < SIZE + 2; ++x) {
				for (int y = 0; y < SIZE + 2; ++y) {
					const uint32_t r = rng.rand() % (static_cast<uint32_t>(MODEL_COUNT) + 3);
					const uint32_t id = r < static_cast<uint32_t>(MODEL_COUNT) ? r : static_cast<uint32_t>(AIR);
					voxels.set_voxel(id, Vector3i(x, y, z), VoxelBuffer::CHANNEL_TYPE);
				}
			}
		}

		VoxelMesher::Output output;
		const VoxelMesher::Input input{ voxels, nullptr, Vector3i(), 0, false };
		mesher->build(output, input);

		// All in the same surface, since models have no material
		ZN_TEST_ASSERT(output.surfaces.size() == 1);
		const PackedVector3Array packed_positions = output.surfaces[0].arrays[Mesh::ARRAY_VERTEX];
		const PackedInt32Array packed_indices = output.surfaces[0].arrays[Mesh::ARRAY_INDEX];
		StdVector<Vector3f> positions;
		StdVector<int> indices;
		for (int i = 0; i < packed_positions.size(); ++i) {
			positions.push_back(to_vec3f(packed_positions[i]));
		}
		for (int i = 0; i < packed_indices.size(); ++i) {
			indices.push_back(packed_indices[i]);
		}

		FaceSorter sorter;
		sorter.set_mesh(to_span(positions), to_span(indices));
		ZN_TEST_ASSERT(sorter.is_sorting_needed());

		StdVector<int> sorted_indices;
		StdVector<double> distances;

		for (unsigned int camera_index = 0; camera_index < 20; ++camera_index) {
			const float margin = camera_index % 2 == 0 ? 0.f : 3.f;
			const Vector3f camera = get_random_position(rng, -margin, SIZE + margin);
			sorter.sort(camera, sorted_indices);
			ZN_TEST_ASSERT(sorted_indices.size() == indices.size());

			for (unsigned int line_index = 0; line_index < 20; ++line_index) {
				const Vector3f direction = get_random_position(rng, 0.f, SIZE) - camera;

				// Nearest face so far. Each next one must be nearer.
				double nearest = std::numeric_limits<double>::infinity();
				int nearest_vertex = -1;
				for (unsigned int i = 0; i < sorted_indices.size(); i += 3) {
					const Vector3f a = positions[sorted_indices[i]];
					const Vector3f b = positions[sorted_indices[i + 1]];
					const Vector3f c = positions[sorted_indices[i + 2]];
					const double distance = intersect_triangle(camera, direction, a, b, c);
					if (distance <= 0.0) {
						continue;
					}
					// The mesher gives 4 vertices to each quad. The order inside of them is not defined.
					const int vertex = sorted_indices[i] / 4;
					if (vertex != nearest_vertex) {
						ZN_TEST_ASSERT(distance < nearest + 0.0001);
						++compared_count;
					}
					nearest = math::min(nearest, distance);
					nearest_vertex = vertex;
					if (std::abs(b.y - a.y) > 0.01f && std::abs(b.x - a.x) + std::abs(c.x - a.x) > 0.01f &&
						std::abs(b.z - a.z) + std::abs(c.z - a.z) > 0.01f) {
						++slope_count;
					}
				}
			}
		}
	}

	// Makes sure the test saw something
	ZN_TEST_ASSERT(compared_count > 1000);
	ZN_TEST_ASSERT(slope_count > 100);
}

void test_blocky_face_sorter_bench() {
	static constexpr int SIZE = 16;
	static constexpr unsigned int PASSES = 10;

	const auto run = [](const String name, const QuadMesh &mesh, const unsigned int pass_count) {
		FaceSorter sorter;
		ProfilingClock clock;
		for (unsigned int i = 0; i < pass_count; ++i) {
			sorter.set_mesh(to_span(mesh.positions), to_span(mesh.indices));
		}
		const uint64_t set_mesh_us = clock.restart();

		StdVector<int> indices;
		indices.reserve(mesh.indices.size());
		unsigned int checksum = 0;
		clock.restart();
		for (unsigned int i = 0; i < pass_count; ++i) {
			const float t = static_cast<float>(i) / pass_count;
			sorter.sort(Vector3f(-4.f + 24.f * t, 7.3f, 20.f - 17.f * t), indices);
			checksum += indices[0];
		}
		const uint64_t sort_us = clock.restart();

		print_line(String("Blocky face sorter bench: {0}, {1} quads: set_mesh {2} us, sort {3} us (checksum {4})")
						   .format(
								   varray(name,
										  static_cast<int64_t>(mesh.quads.size()),
										  static_cast<float>(set_mesh_us) / pass_count,
										  static_cast<float>(sort_us) / pass_count,
										  checksum)
						   ));
	};

	QuadMesh glass;
	QuadMesh panes;
	QuadMesh checkerboard;
	QuadMesh layers;
	for (int z = 0; z < SIZE; ++z) {
		for (int x = 0; x < SIZE; ++x) {
			for (int y = 0; y < SIZE; ++y) {
				const Vector3f pos(x, y, z);
				glass.add_box(pos, pos + Vector3f(1.f));
				if ((x + y + z) % 2 == 0) {
					checkerboard.add_box(pos, pos + Vector3f(1.f));
				}
				panes.add_box(pos + Vector3f(0.f, 0.f, 0.4375f), pos + Vector3f(1.f, 1.f, 0.5625f));
				layers.add_quad(pos + Vector3f(0.f, 0.9375f, 0.f), pos + Vector3f(1.f, 0.9375f, 1.f));
			}
		}
	}
	run("stacked cubes without culling", glass, PASSES);
	run("cubes in a checkerboard", checkerboard, PASSES);
	run("stacked panes without culling", panes, PASSES);
	run("layers", layers, PASSES);

	// Detailed models: columns of flat boxes inside each voxel. Fewer voxels, because this is slow.
	static constexpr int DETAILED_SIZE = 8;
	for (const int box_count : { 1, 4, 10, 20 }) {
		QuadMesh detailed;
		const float step = 1.f / static_cast<float>(box_count);
		for (int z = 0; z < DETAILED_SIZE; ++z) {
			for (int x = 0; x < DETAILED_SIZE; ++x) {
				for (int y = 0; y < DETAILED_SIZE; ++y) {
					for (int i = 0; i < box_count; ++i) {
						const Vector3f min = Vector3f(x, y, z) + Vector3f(0.25f, (i + 0.25f) * step, 0.25f);
						detailed.add_box(min, min + Vector3f(0.5f, 0.5f * step, 0.5f));
					}
				}
			}
		}
		run(String("512 voxels with {0} faces inside").format(varray(box_count * 6)), detailed, 2);
	}
}

} // namespace zylann::voxel::tests
