#include "test_volume_meshes.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../meshers/mesh_block_task.h"
#include "../../storage/voxel_data.h"
#include "../../terrain/volume/voxel_volume.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/array_mesh.h"
#include "../../util/godot/classes/physics_server_3d.h"
#include "../../util/godot/classes/standard_material_3d.h"
#include "../../util/godot/core/packed_byte_array.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/io/log.h"
#include "../../util/string/format.h"
#include "../../util/tasks/threaded_task.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/semaphore.h"
#include "../../util/thread/thread.h"
#include <atomic>

namespace zylann::voxel::tests {

namespace {

Ref<VoxelMesherBlocky> make_cube_mesher() {
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	Ref<VoxelBlockyModelCube> cube;
	cube.instantiate();
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->add_model(air);
	library->add_model(cube);
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	return mesher;
}

// Has a volume outside of the scene tree. Frames are only simulated.
class VolumeTester {
public:
	VolumeTester(const Ref<VoxelMesher> mesher, const int chunk_size) : volume(memnew(VoxelVolume)) {
		// Tests run without a screen
		volume->set_build_meshes_when_headless(true);
		volume->set_chunk_size(chunk_size);
		volume->set_mesher(mesher);
		tool = volume->get_voxel_tool();
		tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
		tool->set_value(1);
	}

	~VolumeTester() {
		memdelete(volume);
	}

	// Like the start of a frame
	void start_frame() {
		volume->process_changes();
	}

	void wait_for_batch() {
		for (unsigned int i = 0; volume->get_meshes().is_building(); ++i) {
			ZN_TEST_ASSERT_MSG(i < 20000, "Meshing does not finish");
			VoxelEngine::get_singleton().process();
			Thread::sleep_usec(500);
		}
	}

	void finish_meshing() {
		for (unsigned int i = 0; !volume->is_meshed(); ++i) {
			ZN_TEST_ASSERT_MSG(i < 100, "Too many batches");
			start_frame();
			wait_for_batch();
		}
	}

	void set_voxel(const int x, const int y, const int z, const int value) {
		tool->set_voxel(Vector3i(x, y, z), value);
	}

	// Meshes requested since the last call
	int take_request_count() {
		const uint64_t count = volume->get_meshes().get_mesh_request_count();
		const int difference = static_cast<int>(count - _prev_request_count);
		_prev_request_count = count;
		return difference;
	}

	unsigned int get_chunk_count() const {
		return volume->get_meshes().get_chunks().size();
	}

	VoxelVolume *volume;
	Ref<VoxelTool> tool;

private:
	uint64_t _prev_request_count = 0;
};

// Keeps threads of `VoxelEngine` busy, so that edits can be made before or while tasks run
class ThreadBlocker {
public:
	// Returns once the threads are blocked
	void block(const unsigned int thread_count) {
		_running_count = 0;
		_blocked_count = thread_count;
		for (unsigned int i = 0; i < thread_count; ++i) {
			VoxelEngine::get_singleton().push_async_task(ZN_NEW(Task(*this)));
		}
		for (unsigned int i = 0; _running_count < thread_count; ++i) {
			ZN_TEST_ASSERT_MSG(i < 20000, "Threads don't run the tasks");
			Thread::sleep_usec(500);
		}
	}

	void unblock() {
		for (; _blocked_count > 0; --_blocked_count) {
			_semaphore.post();
		}
		// The threads use this object until then
		while (_running_count > 0) {
			Thread::sleep_usec(100);
		}
	}

private:
	class Task : public IThreadedTask {
	public:
		Task(ThreadBlocker &blocker) : _blocker(blocker) {}

		void run(ThreadedTaskContext &ctx) override {
			++_blocker._running_count;
			_blocker._semaphore.wait();
			--_blocker._running_count;
		}

	private:
		ThreadBlocker &_blocker;
	};

	Semaphore _semaphore;
	std::atomic_uint32_t _running_count = { 0 };
	unsigned int _blocked_count = 0;
};

} // namespace

void test_volume_meshes_request_counts() {
	for (const int cs : { 8, 16 }) {
		VolumeTester tester(make_cube_mesher(), cs);
		ZN_TEST_ASSERT(tester.volume->is_meshed());

		// 2x2x2 chunks, all with voxels
		tester.tool->do_box(Vector3i(0, 0, 0), Vector3i(2 * cs - 1, 2 * cs - 1, 2 * cs - 1));
		ZN_TEST_ASSERT(!tester.volume->is_meshed());
		tester.finish_meshing();
		ZN_TEST_ASSERT(tester.take_request_count() == 8);
		ZN_TEST_ASSERT(tester.get_chunk_count() == 8);

		struct Case {
			Vector3i position;
			int count;
		};
		const int last = cs - 1;
		const Case cases[] = {
			{ Vector3i(2, 2, 2), 1 }, // Inside
			{ Vector3i(1, 2, 2), 1 }, // One away from the border, nothing reads it
			{ Vector3i(0, 2, 2), 1 }, // At the border, there are no voxels on the other side
			{ Vector3i(last, 2, 2), 2 },	   { Vector3i(cs, 2, 2), 2 },	{ Vector3i(last, last, 2), 4 },
			{ Vector3i(last, last, last), 8 }, { Vector3i(cs, cs, cs), 8 },
		};
		for (const Case &c : cases) {
			for (const int value : { 0, 1 }) {
				tester.set_voxel(c.position.x, c.position.y, c.position.z, value);
				tester.finish_meshing();
				ZN_TEST_ASSERT(tester.take_request_count() == c.count);
			}
		}

		// Several edits in the same frame
		tester.set_voxel(3, 3, 3, 0);
		tester.set_voxel(4, 3, 3, 0);
		tester.set_voxel(3, 3, 3, 1);
		tester.finish_meshing();
		ZN_TEST_ASSERT(tester.take_request_count() == 1);

		// Nothing changed
		tester.start_frame();
		ZN_TEST_ASSERT(tester.take_request_count() == 0);

		// Removing everything needs no task
		tester.volume->clear();
		ZN_TEST_ASSERT(!tester.volume->is_meshed());
		ZN_TEST_ASSERT(tester.get_chunk_count() == 8);
		tester.start_frame();
		ZN_TEST_ASSERT(tester.volume->is_meshed());
		ZN_TEST_ASSERT(tester.get_chunk_count() == 0);
		ZN_TEST_ASSERT(tester.take_request_count() == 0);
	}
}

void test_volume_meshes_edit_during_meshing() {
	VolumeTester tester(make_cube_mesher(), 16);
	// 3 chunks in a row
	tester.tool->do_box(Vector3i(0, 0, 0), Vector3i(47, 3, 3));
	tester.start_frame();
	ZN_TEST_ASSERT(tester.volume->get_meshes().is_building());

	// Affects the first chunk only
	tester.set_voxel(2, 2, 2, 0);
	tester.wait_for_batch();
	// Nothing appears yet
	ZN_TEST_ASSERT(tester.get_chunk_count() == 0);
	ZN_TEST_ASSERT(!tester.volume->is_meshed());
	ZN_TEST_ASSERT(tester.take_request_count() == 3);

	tester.start_frame();
	ZN_TEST_ASSERT(tester.take_request_count() == 1);
	// This can't delay the batch again
	tester.set_voxel(2, 2, 2, 1);
	tester.wait_for_batch();
	ZN_TEST_ASSERT(tester.get_chunk_count() == 3);
	ZN_TEST_ASSERT(!tester.volume->is_meshed());

	tester.finish_meshing();
	ZN_TEST_ASSERT(tester.take_request_count() == 1);
	ZN_TEST_ASSERT(tester.get_chunk_count() == 3);

	// The library is baked during meshing. The volume is only told later, but the indices of materials can be wrong.
	{
		const Ref<VoxelMesherBlocky> mesher = make_cube_mesher();
		VolumeTester other_tester(mesher, 16);
		other_tester.set_voxel(2, 2, 2, 1);
		other_tester.start_frame();
		mesher->get_library()->bake();
		other_tester.wait_for_batch();
		ZN_TEST_ASSERT(other_tester.get_chunk_count() == 0);
		ZN_TEST_ASSERT(!other_tester.volume->is_meshed());
		other_tester.finish_meshing();
		ZN_TEST_ASSERT(other_tester.get_chunk_count() == 1);
	}

	// A chunk that is filled and emptied again while its batch is built, with voxels that were copied before
	for (const bool clear_all : { false, true }) {
		VolumeTester other_tester(make_cube_mesher(), 16);
		other_tester.set_voxel(2, 2, 2, 1);
		other_tester.start_frame();
		other_tester.set_voxel(2, 2, 2, 0);
		other_tester.set_voxel(4, 4, 4, 1);
		other_tester.wait_for_batch();
		other_tester.set_voxel(36, 4, 4, 1);
		other_tester.start_frame();
		if (clear_all) {
			other_tester.tool->set_value(0);
			other_tester.tool->do_box(Vector3i(-60, -60, -60), Vector3i(60, 60, 60));
		} else {
			other_tester.set_voxel(36, 4, 4, 0);
		}
		other_tester.wait_for_batch();
		ZN_TEST_ASSERT(other_tester.get_chunk_count() == 2);
		other_tester.finish_meshing();
		ZN_TEST_ASSERT(other_tester.get_chunk_count() == (clear_all ? 0u : 1u));
	}

	// Results of a batch that was replaced come while the new one is built
	{
		VolumeTester other_tester(make_cube_mesher(), 16);
		ThreadBlocker blocker;
		blocker.block(VoxelEngine::get_singleton().get_thread_count());
		other_tester.set_voxel(2, 2, 2, 1);
		other_tester.start_frame();
		other_tester.volume->set_mesher(make_cube_mesher());
		other_tester.start_frame();
		blocker.unblock();
		other_tester.finish_meshing();
		ZN_TEST_ASSERT(other_tester.take_request_count() == 2);
		ZN_TEST_ASSERT(other_tester.get_chunk_count() == 1);
	}

	// Tasks can be deleted without returning their results
	tester.set_voxel(20, 2, 2, 0);
	tester.start_frame();
	VoxelEngine::get_singleton().wait_and_clear_all_tasks(false);
	ZN_TEST_ASSERT(!tester.volume->get_meshes().is_building());
	ZN_TEST_ASSERT(!tester.volume->is_meshed());
	tester.finish_meshing();
	ZN_TEST_ASSERT(tester.take_request_count() == 2);
}

namespace {

// All that the renderer gets for a chunk. Empty if nothing is visible.
Array get_mesh_contents(const Ref<Mesh> mesh, const Ref<Mesh> shadow_occluder_mesh) {
	Array contents;
	for (const Ref<Mesh> &m : { mesh, shadow_occluder_mesh }) {
		if (m.is_null()) {
			continue;
		}
		contents.append(m == mesh ? "mesh" : "shadow occluder");
		for (int i = 0; i < m->get_surface_count(); ++i) {
			contents.append(m->surface_get_arrays(i));
			contents.append(m->surface_get_material(i));
		}
	}
	return contents;
}

// Calculates what a volume has to show, from a copy of its voxels in a single buffer, and remembers it for the time
// after each edit
class MeshHistory {
public:
	using Moment = StdUnorderedMap<Vector3i, Array>;

	// Chunks are in a cube around the origin
	MeshHistory(const Ref<VoxelMesher> mesher, const VoxelFormat format, const int chunk_size, const int extent) :
			_mesher(mesher),
			_format(format),
			_chunk_size(chunk_size),
			_chunks_box(
					Box3i::from_min_max(Vector3iUtil::create(-extent), Vector3iUtil::create(extent))
							.downscaled(chunk_size)
			),
			_voxels(VoxelBuffer::ALLOCATOR_DEFAULT) {
		_voxels.create(_chunks_box.size * chunk_size + Vector3iUtil::create(2), &_format);
		_moments.push_back(Moment());
	}

	void fill_box(const Box3i box, const int value) {
		const Vector3i origin = get_origin();
		_voxels.fill_area(value, box.position - origin, box.position + box.size - origin, VoxelBuffer::CHANNEL_TYPE);
		Moment moment = _moments.back();
		box.padded(1).downscaled(_chunk_size).clipped(_chunks_box).for_each_cell([this, &moment](const Vector3i pos) {
			moment[pos] = build(pos);
		});
		_moments.push_back(std::move(moment));
	}

	// Looks for a moment that had exactly these meshes, and was not before the one found by the last call
	bool advance_to(const VolumeMeshes &meshes) {
		Moment shown;
		for (auto it = meshes.get_chunks().begin(); it != meshes.get_chunks().end(); ++it) {
			ZN_TEST_ASSERT(_chunks_box.contains(it->first));
			if (it->second->shadow_occluder.is_valid()) {
				_has_shown_occluders = true;
			}
			shown[it->first] = get_mesh_contents(it->second->get_mesh(), it->second->shadow_occluder.get_mesh());
		}
		for (unsigned int i = _shown_index; i < _moments.size(); ++i) {
			if (is_equal(shown, _moments[i])) {
				if (i != _shown_index) {
					++_shown_count;
				}
				_shown_index = i;
				return true;
			}
		}
		return false;
	}

	bool is_latest_shown() const {
		return is_equal(_moments[_shown_index], _moments.back());
	}

	// How often the meshes changed
	unsigned int get_shown_count() const {
		return _shown_count;
	}

	bool has_shown_occluders() const {
		return _has_shown_occluders;
	}

private:
	Vector3i get_origin() const {
		return _chunks_box.position * _chunk_size - Vector3i(1, 1, 1);
	}

	Array build(const Vector3i chunk_position) const {
		VoxelBuffer chunk(VoxelBuffer::ALLOCATOR_DEFAULT);
		chunk.create(Vector3iUtil::create(_chunk_size + 2), &_format);
		const Vector3i begin = (chunk_position - _chunks_box.position) * _chunk_size;
		chunk.copy_channel_from(_voxels, begin, begin + chunk.get_size(), Vector3i(), VoxelBuffer::CHANNEL_TYPE);
		VoxelMesher::Output output;
		const VoxelMesher::Input input{ chunk, nullptr, chunk_position * _chunk_size, 0, false, false, false };
		_mesher->build(output, input);
		StdVector<uint16_t> material_indices;
		Ref<Mesh> mesh =
				build_mesh(to_span(output.surfaces), output.primitive_type, output.mesh_flags, material_indices);
		for (unsigned int i = 0; i < material_indices.size(); ++i) {
			mesh->surface_set_material(i, _mesher->get_material_by_index(material_indices[i]));
		}
		return get_mesh_contents(mesh, build_mesh(output.shadow_occluder));
	}

	static bool is_equal(const Moment &a, const Moment &b) {
		return contains(a, b) && contains(b, a);
	}

	static bool contains(const Moment &a, const Moment &b) {
		for (auto it = b.begin(); it != b.end(); ++it) {
			if (it->second.is_empty()) {
				continue;
			}
			auto found = a.find(it->first);
			if (found == a.end() || found->second != it->second) {
				return false;
			}
		}
		return true;
	}

	Ref<VoxelMesher> _mesher;
	const VoxelFormat _format;
	const int _chunk_size;
	const Box3i _chunks_box;
	VoxelBuffer _voxels;
	StdVector<Moment> _moments;
	unsigned int _shown_index = 0;
	unsigned int _shown_count = 0;
	bool _has_shown_occluders = false;
};

Ref<VoxelMesherBlocky> make_mesher_with_materials_and_shadow_occluders() {
	Ref<VoxelBlockyModelEmpty> air;
	air.instantiate();
	Ref<VoxelBlockyLibrary> library;
	library.instantiate();
	library->add_model(air);
	for (int i = 0; i < 2; ++i) {
		Ref<StandardMaterial3D> material;
		material.instantiate();
		Ref<VoxelBlockyModelCube> cube;
		cube.instantiate();
		cube->set_material_override(0, material);
		library->add_model(cube);
	}
	library->bake();
	Ref<VoxelMesherBlocky> mesher;
	mesher.instantiate();
	mesher->set_library(library);
	for (int side = 0; side < VoxelMesherBlocky::SIDE_COUNT; ++side) {
		mesher->set_shadow_occluder_side(static_cast<VoxelMesherBlocky::Side>(side), true);
	}
	return mesher;
}

} // namespace

// Meshes that are visible at the same time must belong together, whatever is edited while they are built
void test_volume_meshes_show_single_moments() {
	static constexpr int EXTENT = 16;
	for (const int chunk_size : { 8, 16 }) {
		const Ref<VoxelMesherBlocky> mesher = make_mesher_with_materials_and_shadow_occluders();
		VolumeTester tester(mesher, chunk_size);
		MeshHistory history(mesher, tester.volume->get_storage().get_format(), chunk_size, EXTENT);
		RandomPCG random(chunk_size);

		const auto fill_box = [&tester, &history](const Box3i box, const int value) {
			tester.tool->set_value(value);
			tester.tool->do_box(box.position, box.position + box.size - Vector3i(1, 1, 1));
			history.fill_box(box, value);
		};
		const auto edit = [&random, &fill_box]() {
			// Often a single voxel
			const int max_size = random.rand() % 3 == 0 ? 12 : 1;
			Box3i box;
			for (int axis = 0; axis < 3; ++axis) {
				box.size[axis] = 1 + random.rand() % max_size;
				box.position[axis] = static_cast<int>(random.rand() % (2 * EXTENT - box.size[axis] + 1)) - EXTENT;
			}
			fill_box(box, random.rand() % 3);
		};
		const auto check = [&tester, &history]() {
			ZN_TEST_ASSERT_MSG(history.advance_to(tester.volume->get_meshes()), "Meshes don't match each other");
		};

		// 8 full chunks. They have shadow occluders where they touch.
		fill_box(Box3i(Vector3iUtil::create(-chunk_size), Vector3iUtil::create(2 * chunk_size)), 1);
		ThreadBlocker blocker;
		const unsigned int thread_count = VoxelEngine::get_singleton().get_thread_count();
		unsigned int edits_during_meshing = 0;
		for (int frame = 0; frame < 150; ++frame) {
			// Tasks copy voxels after the edits below, before and after them in one thread, or mostly before them
			const unsigned int mode = random.rand() % 3;
			if (mode < 2) {
				blocker.block(thread_count - mode);
			}
			tester.start_frame();
			check();
			for (unsigned int i = random.rand() % 3; i > 0; --i) {
				if (tester.volume->get_meshes().is_building()) {
					++edits_during_meshing;
				}
				edit();
			}
			blocker.unblock();
			Thread::sleep_usec(random.rand() % 2000);
			VoxelEngine::get_singleton().process();
			check();
		}
		tester.finish_meshing();
		check();
		ZN_TEST_ASSERT(history.is_latest_shown());
		// Otherwise nothing was tested
		ZN_TEST_ASSERT(edits_during_meshing > 10);
		ZN_TEST_ASSERT(history.get_shown_count() > 10);
		ZN_TEST_ASSERT(history.has_shown_occluders());
	}
}

// With most renderers, threads also create the mesh resources. Without a renderer, as in tests, only one thread at a
// time can do this, so there is a single chunk in each batch.
void test_volume_meshes_threaded_resources() {
	const Ref<VoxelMesherBlocky> mesher = make_mesher_with_materials_and_shadow_occluders();
	VolumeTester tester(mesher, 16);
	MeshHistory history(mesher, tester.volume->get_storage().get_format(), 16, 16);
	const auto fill_box = [&tester, &history](const Box3i box, const int value) {
		tester.tool->set_value(value);
		tester.tool->do_box(box.position, box.position + box.size - Vector3i(1, 1, 1));
		history.fill_box(box, value);
	};

	// Two chunks that touch, so they have shadow occluders
	fill_box(Box3i(Vector3i(-16, -2, 0), Vector3i(16, 11, 16)), 1);
	tester.finish_meshing();
	ZN_TEST_ASSERT(history.advance_to(tester.volume->get_meshes()) && history.is_latest_shown());
	ZN_TEST_ASSERT(tester.get_chunk_count() == 2);
	tester.take_request_count();
	ZN_TEST_ASSERT(history.has_shown_occluders());

	struct ThreadedBuilding {
		const bool was_enabled = VoxelEngine::get_singleton().is_threaded_graphics_resource_building_enabled();
		ThreadedBuilding() {
			VoxelEngine::get_singleton().set_threaded_graphics_resource_building_enabled(true);
		}
		~ThreadedBuilding() {
			VoxelEngine::get_singleton().set_threaded_graphics_resource_building_enabled(was_enabled);
		}
	};
	ThreadedBuilding threaded_building;

	// Two materials, and an edit while the mesh is built
	fill_box(Box3i(Vector3i(-13, 8, 3), Vector3i(2, 4, 2)), 2);
	// Creates meshes too, so it must happen before the task starts
	history.fill_box(Box3i(Vector3i(-11, 8, 5), Vector3i(1, 1, 1)), 0);
	tester.start_frame();
	tester.set_voxel(-11, 8, 5, 0);
	tester.wait_for_batch();
	ZN_TEST_ASSERT(history.advance_to(tester.volume->get_meshes()) && !history.is_latest_shown());
	ZN_TEST_ASSERT(tester.take_request_count() == 1);
	tester.finish_meshing();
	ZN_TEST_ASSERT(history.advance_to(tester.volume->get_meshes()) && history.is_latest_shown());
	ZN_TEST_ASSERT(tester.take_request_count() == 1);

	// A batch that is not needed anymore
	fill_box(Box3i(Vector3i(-12, 4, 4), Vector3i(1, 1, 1)), 0);
	tester.start_frame();
	tester.volume->set_mesher(Ref<VoxelMesher>());
	VoxelEngine::get_singleton().wait_and_clear_all_tasks(false);
	ZN_TEST_ASSERT(tester.get_chunk_count() == 0);
}

namespace {

// Can be stopped in the middle of a task
class GatedMesher : public VoxelMesherBlocky {
public:
	void build(VoxelMesher::Output &output, const VoxelMesher::Input &input) override {
		++started_count;
		while (is_closed) {
			Thread::sleep_usec(100);
		}
		VoxelMesherBlocky::build(output, input);
		++finished_count;
	}

	std::atomic_bool is_closed = { false };
	std::atomic_uint32_t started_count = { 0 };
	std::atomic_uint32_t finished_count = { 0 };
};

void wait_for_count(const std::atomic_uint32_t &count, const unsigned int expected_count) {
	for (unsigned int i = 0; count < expected_count; ++i) {
		ZN_TEST_ASSERT_MSG(i < 20000, "Tasks don't get that far");
		Thread::sleep_usec(500);
	}
}

// By chunk
StdUnorderedMap<Vector3i, Array> get_shown_meshes(const VoxelVolume &volume) {
	StdUnorderedMap<Vector3i, Array> meshes;
	const VolumeMeshes::Chunks &chunks = volume.get_meshes().get_chunks();
	for (auto it = chunks.begin(); it != chunks.end(); ++it) {
		meshes[it->first] = get_mesh_contents(it->second->get_mesh(), it->second->shadow_occluder.get_mesh());
	}
	return meshes;
}

} // namespace

// Everything that can happen to a volume, at each stage of its tasks
void test_volume_meshes_changes_during_tasks() {
	enum Stage { //
		STAGE_WAITING,
		STAGE_RUNNING,
		STAGE_FINISHED,
		STAGE_COUNT
	};
	enum Change {
		CHANGE_FREE,
		CHANGE_NO_MESHER,
		CHANGE_OTHER_MESHER,
		CHANGE_CHUNK_SIZE,
		CHANGE_FORMAT,
		CHANGE_LOAD,
		CHANGE_CLEAR,
		CHANGE_DISABLE,
		CHANGE_ENABLE_AGAIN,
		CHANGE_COUNT
	};

	PackedByteArray loaded_bytes;
	{
		VolumeTester source(Ref<VoxelMesher>(), 16);
		source.tool->do_box(Vector3i(10, -3, 2), Vector3i(20, 4, 5));
		loaded_bytes = source.volume->save_to_bytes();
	}

	for (int stage = 0; stage < STAGE_COUNT; ++stage) {
		for (int change = 0; change < CHANGE_COUNT; ++change) {
			Ref<GatedMesher> mesher;
			mesher.instantiate();
			mesher->set_library(make_cube_mesher()->get_library());
			{
				UniquePtr<VolumeTester> tester = make_unique_instance<VolumeTester>(mesher, 16);
				VoxelVolume &volume = *tester->volume;
				tester->tool->do_box(Vector3i(-6, -6, -6), Vector3i(20, 5, 5));
				const unsigned int task_count = 12;

				ThreadBlocker blocker;
				if (stage == STAGE_WAITING) {
					blocker.block(VoxelEngine::get_singleton().get_thread_count());
				}
				mesher->is_closed = stage == STAGE_RUNNING;
				tester->start_frame();
				ZN_TEST_ASSERT(tester->take_request_count() == static_cast<int>(task_count));
				if (stage == STAGE_RUNNING) {
					wait_for_count(mesher->started_count, 1);
				} else if (stage == STAGE_FINISHED) {
					// Nothing is applied until the engine processes
					wait_for_count(mesher->finished_count, task_count);
				}
				ZN_TEST_ASSERT(volume.get_meshes().is_building());

				switch (change) {
					case CHANGE_FREE:
						tester = nullptr;
						break;
					case CHANGE_NO_MESHER:
						volume.set_mesher(Ref<VoxelMesher>());
						break;
					case CHANGE_OTHER_MESHER:
						volume.set_mesher(make_cube_mesher());
						break;
					case CHANGE_CHUNK_SIZE:
						volume.set_chunk_size(8);
						break;
					case CHANGE_FORMAT: {
						Ref<zylann::voxel::godot::VoxelFormat> format;
						format.instantiate();
						format->set_channel_depth(
								zylann::voxel::godot::VoxelBuffer::CHANNEL_TYPE,
								zylann::voxel::godot::VoxelBuffer::DEPTH_8_BIT
						);
						volume.clear();
						volume.set_format(format);
						tester->tool->do_box(Vector3i(0, 0, 0), Vector3i(17, 2, 2));
					} break;
					case CHANGE_LOAD:
						ZN_TEST_ASSERT(volume.load_from_bytes(loaded_bytes) == OK);
						ZN_TEST_ASSERT(volume.get_voxel_count() == 11 * 8 * 4);
						break;
					case CHANGE_CLEAR:
						volume.clear();
						break;
					case CHANGE_DISABLE:
						volume.set_build_meshes_when_headless(false);
						break;
					case CHANGE_ENABLE_AGAIN:
						volume.set_build_meshes_when_headless(false);
						volume.set_build_meshes_when_headless(true);
						break;
				}

				if (stage == STAGE_WAITING) {
					blocker.unblock();
				}
				mesher->is_closed = false;

				if (tester != nullptr) {
					tester->finish_meshing();
					const bool is_empty_expected =
							change == CHANGE_NO_MESHER || change == CHANGE_CLEAR || change == CHANGE_DISABLE;
					ZN_TEST_ASSERT((tester->get_chunk_count() == 0) == is_empty_expected);

					// A volume that never was anything else
					VolumeTester expected(volume.get_mesher(), volume.get_chunk_size());
					expected.volume->set_build_meshes_when_headless(volume.get_build_meshes_when_headless());
					expected.volume->set_format(volume.get_format());
					ZN_TEST_ASSERT(expected.volume->load_from_bytes(volume.save_to_bytes()) == OK);
					expected.finish_meshing();
					ZN_TEST_ASSERT(get_shown_meshes(volume) == get_shown_meshes(*expected.volume));
				}
			}

			// No task remains that uses the mesher
			for (unsigned int i = 0; mesher->get_reference_count() > 1; ++i) {
				ZN_TEST_ASSERT_MSG(i < 20000, "A task is left");
				VoxelEngine::get_singleton().process();
				Thread::sleep_usec(500);
			}
		}
	}
}

// Like in volumes without a screen
void test_volume_meshes_disabled() {
	const Ref<VoxelMesherBlocky> mesher = make_cube_mesher();
	VolumeTester tester(mesher, 16);
	VoxelVolume &volume = *tester.volume;
	volume.set_build_meshes_when_headless(false);
	// There is nothing to wait for
	ZN_TEST_ASSERT(volume.is_meshed());

	// Each change has to be followed by `meshed`, like with meshes, but it takes only one frame
	struct Checker {
		static void check_frame(VolumeTester &t) {
			ZN_TEST_ASSERT(!t.volume->is_meshed());
			t.start_frame();
			ZN_TEST_ASSERT(t.volume->is_meshed());
			ZN_TEST_ASSERT(t.take_request_count() == 0);
			ZN_TEST_ASSERT(t.get_chunk_count() == 0);
		}
	};
	tester.tool->do_box(Vector3i(0, 0, 0), Vector3i(20, 3, 3));
	Checker::check_frame(tester);
	volume.set_chunk_size(8);
	Checker::check_frame(tester);
	volume.remesh_all_blocks();
	Checker::check_frame(tester);
	volume.set_mesher(make_cube_mesher());
	Checker::check_frame(tester);
	tester.set_voxel(1, 1, 1, 0);
	Checker::check_frame(tester);

	volume.set_build_meshes_when_headless(true);
	ZN_TEST_ASSERT(!volume.is_meshed());
	tester.finish_meshing();
	ZN_TEST_ASSERT(tester.take_request_count() == 3);
	ZN_TEST_ASSERT(tester.get_chunk_count() == 3);
	// Nothing changes
	volume.set_build_meshes_when_headless(true);
	ZN_TEST_ASSERT(volume.is_meshed());

	// Meshes disappear at once
	volume.set_build_meshes_when_headless(false);
	Checker::check_frame(tester);

	// The same when the size of chunks changes, because meshes of the other size would be at wrong positions
	volume.set_build_meshes_when_headless(true);
	tester.finish_meshing();
	ZN_TEST_ASSERT(tester.get_chunk_count() == 3);
	volume.set_chunk_size(16);
	ZN_TEST_ASSERT(tester.get_chunk_count() == 0);
	tester.finish_meshing();
	ZN_TEST_ASSERT(tester.get_chunk_count() == 2);
}

namespace {

using ShapeBoxes = StdUnorderedMap<Vector3i, StdVector<AABB>>;

// By chunk. Also checks that the physics server has the same.
ShapeBoxes get_shape_boxes(const VoxelVolume &volume) {
	ShapeBoxes shapes;
	const VolumeBody *body = volume.get_meshes().get_body();
	if (body == nullptr) {
		return shapes;
	}
	PhysicsServer3D &ps = *PhysicsServer3D::get_singleton();
	const unsigned int shape_count = body->get_shape_count();
	ZN_TEST_ASSERT(ps.body_get_shape_count(body->get_rid()) == static_cast<int>(shape_count));
	StdVector<bool> used_shapes;
	used_shapes.resize(shape_count, false);
	unsigned int box_count = 0;
	const VolumeBody::Chunks &chunks = body->get_chunks();
	for (auto it = chunks.begin(); it != chunks.end(); ++it) {
		for (const VolumeBody::ChunkBox &chunk_box : it->second) {
			ZN_TEST_ASSERT(chunk_box.shape_index < shape_count);
			ZN_TEST_ASSERT(!used_shapes[chunk_box.shape_index]);
			used_shapes[chunk_box.shape_index] = true;
			const RID shape_rid = ps.body_get_shape(body->get_rid(), chunk_box.shape_index);
			const Vector3 half_size = ps.shape_get_data(shape_rid);
			ZN_TEST_ASSERT(half_size == chunk_box.box.size * 0.5);
			const Transform3D transform = ps.body_get_shape_transform(body->get_rid(), chunk_box.shape_index);
			ZN_TEST_ASSERT(transform == Transform3D(Basis(), chunk_box.box.get_center()));
			shapes[it->first].push_back(chunk_box.box);
			++box_count;
		}
	}
	ZN_TEST_ASSERT(box_count == shape_count);
	return shapes;
}

} // namespace

void test_volume_shapes_request_counts() {
	struct Checker {
		static void check(VolumeTester &t, const int expected_shapes, const int expected_meshes) {
			const uint64_t prev_count = t.volume->get_meshes().get_shapes_request_count();
			t.finish_meshing();
			const int shapes = static_cast<int>(t.volume->get_meshes().get_shapes_request_count() - prev_count);
			const int meshes = t.take_request_count();
			if (shapes != expected_shapes || meshes != expected_meshes) {
				ZN_PRINT_ERROR(
						format("Got {} shapes and {} meshes, expected {} and {}",
							   shapes,
							   meshes,
							   expected_shapes,
							   expected_meshes)
				);
			}
			ZN_TEST_ASSERT(shapes == expected_shapes && meshes == expected_meshes);
		}
	};
	for (const bool with_meshes : { true, false }) {
		const int m = with_meshes ? 1 : 0;
		VolumeTester tester(make_cube_mesher(), 16);
		VoxelVolume &volume = *tester.volume;
		volume.set_build_meshes_when_headless(with_meshes);

		// There is no body unless it is wanted
		tester.tool->do_box(Vector3i(0, 0, 0), Vector3i(31, 31, 31));
		Checker::check(tester, 0, 8 * m);
		ZN_TEST_ASSERT(volume.get_meshes().get_body() == nullptr);
		ZN_TEST_ASSERT(!volume.get_body_rid().is_valid());

		volume.set_body_enabled(true);
		ZN_TEST_ASSERT(!volume.is_meshed());
		Checker::check(tester, 8, 0);
		ZN_TEST_ASSERT(volume.get_meshes().get_body()->get_shape_count() == 8);
		volume.set_body_enabled(true);
		ZN_TEST_ASSERT(volume.is_meshed());

		// At a corner where 8 chunks meet, which all show it. Only one has the shape.
		tester.set_voxel(15, 15, 15, 0);
		Checker::check(tester, 1, 8 * m);
		ZN_TEST_ASSERT(get_shape_boxes(volume)[Vector3i(0, 0, 0)].size() == 3);
		tester.set_voxel(5, 5, 5, 0);
		Checker::check(tester, 1, m);
		// A new chunk without voxels around it
		tester.set_voxel(70, 5, 5, 1);
		Checker::check(tester, 1, m);
		// It gets empty again, so there is nothing to build
		tester.set_voxel(70, 5, 5, 0);
		Checker::check(tester, 0, 0);
		ZN_TEST_ASSERT(get_shape_boxes(volume).size() == 8);

		// Meshes don't depend on it
		volume.set_collision_voxel_mask(2);
		Checker::check(tester, 8, 0);
		ZN_TEST_ASSERT(get_shape_boxes(volume).empty());
		volume.set_collision_voxel_mask(1);
		Checker::check(tester, 8, 0);
		ZN_TEST_ASSERT(get_shape_boxes(volume).size() == 8);

		volume.set_body_enabled(false);
		ZN_TEST_ASSERT(volume.is_meshed());
		ZN_TEST_ASSERT(volume.get_meshes().get_body() == nullptr);
		tester.set_voxel(5, 5, 5, 1);
		Checker::check(tester, 0, m);
	}
}

// Everything that can happen to a volume with a body, at each stage of its tasks
void test_volume_shapes_changes_during_tasks() {
	enum Stage { //
		STAGE_WAITING,
		STAGE_WAITING_WITHOUT_MESHES,
		STAGE_RUNNING,
		STAGE_FINISHED,
		STAGE_COUNT
	};
	enum Change {
		CHANGE_FREE,
		CHANGE_EDIT,
		CHANGE_NO_BODY,
		CHANGE_OTHER_BODY,
		CHANGE_MASK,
		CHANGE_MASK_AND_NO_BODY,
		CHANGE_NO_MESHER,
		CHANGE_OTHER_MESHER,
		CHANGE_CHUNK_SIZE,
		CHANGE_CLEAR,
		CHANGE_NO_MESHES,
		CHANGE_COUNT
	};
	for (int stage = 0; stage < STAGE_COUNT; ++stage) {
		for (int change = 0; change < CHANGE_COUNT; ++change) {
			Ref<GatedMesher> mesher;
			mesher.instantiate();
			mesher->set_library(make_cube_mesher()->get_library());
			UniquePtr<VolumeTester> tester = make_unique_instance<VolumeTester>(mesher, 16);
			VoxelVolume &volume = *tester->volume;
			volume.set_build_meshes_when_headless(stage != STAGE_WAITING_WITHOUT_MESHES);
			volume.set_body_enabled(true);
			// Has shapes to replace
			tester->tool->do_box(Vector3i(-6, -6, -6), Vector3i(20, 5, 5));
			tester->finish_meshing();
			ZN_TEST_ASSERT(get_shape_boxes(volume).size() == 12);
			tester->set_voxel(-1, -1, -1, 0);
			tester->set_voxel(0, 0, 0, 0);
			tester->set_voxel(20, 5, 5, 0);
			mesher->started_count = 0;
			mesher->finished_count = 0;
			tester->take_request_count();

			ThreadBlocker blocker;
			const bool is_waiting = stage == STAGE_WAITING || stage == STAGE_WAITING_WITHOUT_MESHES;
			if (is_waiting) {
				blocker.block(VoxelEngine::get_singleton().get_thread_count());
			}
			mesher->is_closed = stage == STAGE_RUNNING;
			tester->start_frame();
			if (stage == STAGE_RUNNING) {
				wait_for_count(mesher->started_count, 1);
			} else if (stage == STAGE_FINISHED) {
				// Nothing is applied until the engine processes
				wait_for_count(mesher->finished_count, tester->take_request_count());
			}
			ZN_TEST_ASSERT(volume.get_meshes().is_building());

			switch (change) {
				case CHANGE_FREE:
					tester = nullptr;
					break;
				case CHANGE_EDIT:
					tester->set_voxel(1, 1, 1, 0);
					break;
				case CHANGE_NO_BODY:
					volume.set_body_enabled(false);
					break;
				case CHANGE_OTHER_BODY:
					volume.set_body_enabled(false);
					volume.set_body_enabled(true);
					break;
				case CHANGE_MASK:
					volume.set_collision_voxel_mask(2);
					break;
				case CHANGE_MASK_AND_NO_BODY:
					// Meshes of the batch can't appear when it finishes, and nothing is left to build after it
					volume.set_collision_voxel_mask(2);
					if (is_waiting) {
						blocker.unblock();
					}
					mesher->is_closed = false;
					tester->wait_for_batch();
					ZN_TEST_ASSERT(!volume.is_meshed());
					volume.set_body_enabled(false);
					break;
				case CHANGE_NO_MESHER:
					volume.set_mesher(Ref<VoxelMesher>());
					break;
				case CHANGE_OTHER_MESHER:
					volume.set_mesher(make_cube_mesher());
					break;
				case CHANGE_CHUNK_SIZE:
					volume.set_chunk_size(8);
					// Things on the volume would fall through without shapes
					ZN_TEST_ASSERT(volume.get_meshes().get_body()->get_shape_count() == 12);
					break;
				case CHANGE_CLEAR:
					volume.clear();
					break;
				case CHANGE_NO_MESHES:
					volume.set_build_meshes_when_headless(false);
					break;
			}

			if (is_waiting) {
				blocker.unblock();
			}
			mesher->is_closed = false;

			if (tester != nullptr) {
				tester->finish_meshing();
				const ShapeBoxes shapes = get_shape_boxes(volume);
				const bool is_empty_expected = change == CHANGE_NO_BODY || change == CHANGE_MASK ||
						change == CHANGE_MASK_AND_NO_BODY || change == CHANGE_NO_MESHER || change == CHANGE_CLEAR;
				ZN_TEST_ASSERT(shapes.empty() == is_empty_expected);

				// A volume that never was anything else
				VolumeTester expected(volume.get_mesher(), volume.get_chunk_size());
				expected.volume->set_build_meshes_when_headless(volume.get_build_meshes_when_headless());
				expected.volume->set_collision_voxel_mask(volume.get_collision_voxel_mask());
				expected.volume->set_body_enabled(volume.is_body_enabled());
				ZN_TEST_ASSERT(expected.volume->load_from_bytes(volume.save_to_bytes()) == OK);
				expected.finish_meshing();
				ZN_TEST_ASSERT(get_shown_meshes(volume) == get_shown_meshes(*expected.volume));
				ZN_TEST_ASSERT(shapes == get_shape_boxes(*expected.volume));
			}
			tester = nullptr;

			// No task remains that uses the mesher
			for (unsigned int i = 0; mesher->get_reference_count() > 1; ++i) {
				ZN_TEST_ASSERT_MSG(i < 20000, "A task is left");
				VoxelEngine::get_singleton().process();
				Thread::sleep_usec(500);
			}
		}
	}
}

} // namespace zylann::voxel::tests
