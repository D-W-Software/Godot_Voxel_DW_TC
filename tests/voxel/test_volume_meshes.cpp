#include "test_volume_meshes.h"
#include "../../edition/voxel_tool.h"
#include "../../engine/voxel_engine.h"
#include "../../meshers/blocky/voxel_blocky_library.h"
#include "../../meshers/blocky/voxel_blocky_model_cube.h"
#include "../../meshers/blocky/voxel_blocky_model_empty.h"
#include "../../meshers/blocky/voxel_mesher_blocky.h"
#include "../../terrain/volume/voxel_volume.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"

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

	// Tasks can be deleted without returning their results
	tester.set_voxel(20, 2, 2, 0);
	tester.start_frame();
	VoxelEngine::get_singleton().wait_and_clear_all_tasks(false);
	ZN_TEST_ASSERT(!tester.volume->get_meshes().is_building());
	ZN_TEST_ASSERT(!tester.volume->is_meshed());
	tester.finish_meshing();
	ZN_TEST_ASSERT(tester.take_request_count() == 2);
}

} // namespace zylann::voxel::tests
