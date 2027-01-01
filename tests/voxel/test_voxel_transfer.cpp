#include "test_voxel_transfer.h"
#include "../../constants/voxel_constants.h"
#include "../../generators/voxel_generator.h"
#include "../../storage/connected_voxels.h"
#include "../../storage/metadata/voxel_metadata_variant.h"
#include "../../storage/voxel_area_reader.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_transfer.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/memory/memory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>
#include <limits>
#include <thread>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr unsigned int CHANNEL = VoxelBuffer::CHANNEL_TYPE;
constexpr unsigned int ALL_CHANNELS = VoxelBuffer::ALL_CHANNELS_MASK;

using Status = VoxelTransfer::Status;

int rand_range(RandomPCG &rng, const int min_value, const int max_value) {
	return min_value + static_cast<int>(rng.rand(max_value - min_value + 1));
}

Vector3i rand_position(RandomPCG &rng, const Box3i &box) {
	const int x = rand_range(rng, 0, box.size.x - 1);
	const int y = rand_range(rng, 0, box.size.y - 1);
	const int z = rand_range(rng, 0, box.size.z - 1);
	return box.position + Vector3i(x, y, z);
}

std::shared_ptr<VoxelBuffer> make_block_voxels() {
	std::shared_ptr<VoxelBuffer> voxels = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels->create(Vector3iUtil::create(BLOCK_SIZE));
	return voxels;
}

void add_block(VoxelData &data, const Vector3i bpos, std::shared_ptr<VoxelBuffer> voxels) {
	ZN_TEST_ASSERT(data.try_set_block(bpos, VoxelDataBlock(voxels, 0)));
}

void add_air_blocks(VoxelData &data, const Box3i &blocks_box) {
	blocks_box.for_each_cell([&data](const Vector3i bpos) { add_block(data, bpos, make_block_voxels()); });
}

std::shared_ptr<VoxelBuffer> get_block(VoxelData &data, const Vector3i bpos) {
	SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i::from_position(bpos));
	return data.try_get_block_voxels(bpos);
}

void set_voxel(VoxelData &data, const Vector3i position, const uint64_t value, const unsigned int channel = CHANNEL) {
	ZN_TEST_ASSERT(data.try_set_voxel(value, position, channel));
}

uint64_t get_voxel(VoxelData &data, const Vector3i position, const unsigned int channel = CHANNEL) {
	std::shared_ptr<VoxelBuffer> voxels = get_block(data, data.voxel_to_block(position));
	ZN_TEST_ASSERT(voxels != nullptr);
	return voxels->get_voxel(position & (BLOCK_SIZE - 1), channel);
}

void set_random_metadata(RandomPCG &rng, VoxelMetadata &metadata) {
	if (rng.rand(2) == 0) {
		metadata.set_u64(rng.rand());
	} else {
		// A type with its own memory
		Array array;
		array.append(static_cast<int64_t>(rng.rand()));
		array.append("text");
		godot::set_as_variant(metadata, array);
	}
}

// Copy of all that is loaded
struct Snapshot {
	StdUnorderedMap<Vector3i, std::shared_ptr<VoxelBuffer>> blocks;

	Snapshot(VoxelData &data) {
		data.for_each_block_position([this](const Vector3i bpos) { blocks[bpos] = nullptr; });
		for (auto &it : blocks) {
			const std::shared_ptr<VoxelBuffer> voxels = get_block(data, it.first);
			if (voxels != nullptr) {
				it.second = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_DEFAULT);
				voxels->copy_to(*it.second, true);
			}
		}
	}

	VoxelBuffer &get_block_at(const Vector3i position) {
		const auto it = blocks.find(position >> constants::DEFAULT_BLOCK_SIZE_PO2);
		ZN_TEST_ASSERT(it != blocks.end() && it->second != nullptr);
		return *it->second;
	}

	void set_voxel(const Vector3i position, const uint64_t value, const unsigned int channel) {
		get_block_at(position).set_voxel(value, position & (BLOCK_SIZE - 1), channel);
	}
};

bool is_same(const VoxelBuffer &a, const VoxelBuffer &b) {
	if (a.get_size() != b.get_size()) {
		return false;
	}
	for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
		if (a.get_channel_depth(channel) != b.get_channel_depth(channel)) {
			return false;
		}
		if (a.get_channel_compression(channel) == VoxelBuffer::COMPRESSION_UNIFORM &&
			b.get_channel_compression(channel) == VoxelBuffer::COMPRESSION_UNIFORM) {
			if (a.get_voxel(Vector3i(), channel) != b.get_voxel(Vector3i(), channel)) {
				return false;
			}
			continue;
		}
		if (!Box3i(Vector3i(), a.get_size()).all_cells_match([&a, &b, channel](const Vector3i position) {
				return a.get_voxel(position, channel) == b.get_voxel(position, channel);
			})) {
			return false;
		}
	}
	const FlatMapMoveOnly<Vector3i, VoxelMetadata> &a_metadata = a.get_voxel_metadata();
	if (a_metadata.size() != b.get_voxel_metadata().size()) {
		return false;
	}
	for (unsigned int i = 0; i < a_metadata.size(); ++i) {
		const VoxelMetadata *other = b.get_voxel_metadata(a_metadata.get_key_at_index(i));
		if (other == nullptr || !other->equals(a_metadata.get_value_at_index(i))) {
			return false;
		}
	}
	return true;
}

bool is_same(const Snapshot &a, const Snapshot &b) {
	if (a.blocks.size() != b.blocks.size()) {
		return false;
	}
	for (const auto &it : a.blocks) {
		const auto other = b.blocks.find(it.first);
		if (other == b.blocks.end() || (it.second == nullptr) != (other->second == nullptr)) {
			return false;
		}
		if (it.second != nullptr && !is_same(*it.second, *other->second)) {
			return false;
		}
	}
	return true;
}

ConnectedVoxels find(
		VoxelData &data,
		const Vector3i start,
		const unsigned int max_id = 5,
		const ConnectedVoxelsLimits &limits = ConnectedVoxelsLimits()
) {
	VoxelConnectionTable table;
	table.voxels.resize(max_id + 1);
	for (unsigned int id = 1; id <= max_id; ++id) {
		table.voxels[id].belongs = true;
		table.voxels[id].sides = VoxelConnectionTable::ALL_SIDES;
	}
	ConnectedVoxels result;
	find_connected_voxels(data, CHANNEL, start, table, limits, nullptr, result);
	return result;
}

VoxelTransfer lift(VoxelData &data, const ConnectedVoxels &voxels, VoxelBuffer &dst, const uint64_t replacement = 0) {
	VoxelTransfer result;
	// Something that must not be there afterwards
	result.conflicts.push_back(Vector3i(1, 2, 3));
	lift_voxels(data, voxels, ALL_CHANNELS, replacement, dst, result);
	return result;
}

VoxelTransfer place(
		VoxelData &data,
		const Vector3i origin,
		const VoxelBuffer &src,
		const VoxelIdSet &replaceable_ids = VoxelIdSet()
) {
	VoxelTransfer check;
	check.conflicts.push_back(Vector3i(1, 2, 3));
	const Snapshot before(data);
	place_voxels(data, origin, src, CHANNEL, ALL_CHANNELS, replaceable_ids, true, check);
	ZN_TEST_ASSERT(is_same(before, Snapshot(data)));

	VoxelTransfer result;
	result.conflicts.push_back(Vector3i(1, 2, 3));
	place_voxels(data, origin, src, CHANNEL, ALL_CHANNELS, replaceable_ids, false, result);
	// The check must tell exactly what happens
	ZN_TEST_ASSERT(check.status == result.status);
	ZN_TEST_ASSERT(check.box == result.box);
	ZN_TEST_ASSERT(check.conflicts == result.conflicts);
	ZN_TEST_ASSERT(check.changed_blocks.size() == 0);
	ZN_TEST_ASSERT(check.blocks_to_mesh.size() == 0);
	if (result.status != VoxelTransfer::STATUS_OK) {
		ZN_TEST_ASSERT(is_same(before, Snapshot(data)));
		ZN_TEST_ASSERT(result.changed_blocks.size() == 0);
		ZN_TEST_ASSERT(result.blocks_to_mesh.size() == 0);
	}
	return result;
}

bool has_same_positions(const StdVector<Vector3i> &list, const StdUnorderedSet<Vector3i> &expected) {
	const StdUnorderedSet<Vector3i> set(list.begin(), list.end());
	// The list must have each position once
	return list.size() == expected.size() && set == expected;
}

// Compares the blocks of a result with those found voxel by voxel
void check_edited_blocks(const VoxelTransfer &result, const StdVector<Vector3i> &positions, const Vector3i motion) {
	StdUnorderedSet<Vector3i> changed_blocks;
	StdUnorderedSet<Vector3i> blocks_to_mesh;
	for (const Vector3i found_position : positions) {
		const Vector3i position = found_position + motion;
		changed_blocks.insert(position >> constants::DEFAULT_BLOCK_SIZE_PO2);
		Box3i(position - Vector3i(1, 1, 1), Vector3i(3, 3, 3))
				.for_each_cell([&blocks_to_mesh](const Vector3i neighbor) {
					blocks_to_mesh.insert(neighbor >> constants::DEFAULT_BLOCK_SIZE_PO2);
				});
	}
	ZN_TEST_ASSERT(has_same_positions(result.changed_blocks, changed_blocks));
	ZN_TEST_ASSERT(has_same_positions(result.blocks_to_mesh, blocks_to_mesh));
}

void add_ids(VoxelIdSet &set, const StdVector<int32_t> &ids) {
	ZN_TEST_ASSERT(set.add(to_span(ids)));
}

// Two blocks beside each other, with a bar of 20 voxels through both, some metadata and some color
struct BarWorld {
	VoxelData data;
	Vector3i start = Vector3i(2, 5, 6);
	static constexpr int LENGTH = 20;

	BarWorld() {
		data.set_bounds(Box3i(Vector3i(-64, -64, -64), Vector3i(128, 128, 128)));
		add_air_blocks(data, Box3i(Vector3i(-1, -1, -1), Vector3i(4, 3, 3)));
		for (int i = 0; i < LENGTH; ++i) {
			set_voxel(data, start + Vector3i(i, 0, 0), 1 + i % 3);
			set_voxel(data, start + Vector3i(i, 0, 0), 100 + i, VoxelBuffer::CHANNEL_COLOR);
		}
		data.set_voxel_metadata(start, "first");
		data.set_voxel_metadata(start + Vector3i(LENGTH - 1, 0, 0), "last");
		// Not part of the bar
		data.set_voxel_metadata(start + Vector3i(0, 1, 0), "air");
	}
};

} // namespace

// Lifts random shapes, places them back, and places them elsewhere. Compared with the same done voxel by voxel.
void test_voxel_transfer_random_worlds() {
	RandomPCG rng;
	rng.seed(351);
	unsigned int ok_count = 0;
	unsigned int overlap_count = 0;
	unsigned int moved_metadata_count = 0;

	for (unsigned int world_index = 0; world_index < 14; ++world_index) {
		VoxelData data;
		const Box3i blocks_box(Vector3i(-2, -1, -1), Vector3i(3, 3, 2));
		const Box3i voxels_box(blocks_box.position * BLOCK_SIZE, blocks_box.size * BLOCK_SIZE);
		data.set_bounds(voxels_box);
		// At most this many of 100 voxels are solid. Above 31, large parts hang together.
		const unsigned int density = rand_range(rng, 15, 45);
		const unsigned int metadata_rarity = rand_range(rng, 2, 40);
		const unsigned int extra_channels = rng.rand(8);

		blocks_box.for_each_cell([&](const Vector3i bpos) {
			std::shared_ptr<VoxelBuffer> voxels = make_block_voxels();
			const bool is_solid = rng.rand(10) == 0;
			if (is_solid) {
				voxels->fill(rand_range(rng, 1, 5), CHANNEL);
			}
			const Box3i block_box(Vector3i(), Vector3iUtil::create(BLOCK_SIZE));
			block_box.for_each_cell([&](const Vector3i position) {
				if (!is_solid && rng.rand(100) < density) {
					voxels->set_voxel(rand_range(rng, 1, 7), position, CHANNEL);
				}
				if ((extra_channels & 1) != 0) {
					voxels->set_voxel(rng.rand(256), position, VoxelBuffer::CHANNEL_COLOR);
				}
				if ((extra_channels & 2) != 0) {
					voxels->set_voxel(rng.rand(65536), position, VoxelBuffer::CHANNEL_SDF);
				}
				if (rng.rand(metadata_rarity) == 0) {
					set_random_metadata(rng, *voxels->get_or_create_voxel_metadata(position));
				}
			});
			if ((extra_channels & 4) != 0) {
				voxels->fill(rng.rand(256), VoxelBuffer::CHANNEL_DATA5);
			}
			add_block(data, bpos, voxels);
		});

		for (unsigned int lift_index = 0; lift_index < 5; ++lift_index) {
			Vector3i start = rand_position(rng, voxels_box);
			for (unsigned int i = 0; i < 1000 && (get_voxel(data, start) == 0 || get_voxel(data, start) > 5); ++i) {
				start = rand_position(rng, voxels_box);
			}
			const ConnectedVoxels found = find(data, start);
			ZN_TEST_ASSERT(found.status == ConnectedVoxels::STATUS_FINISHED);

			const Snapshot before(data);
			const uint64_t replacement = rng.rand(3) == 0 ? 7 : 0;
			VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
			const VoxelTransfer lifted = lift(data, found, buffer, replacement);
			ZN_TEST_ASSERT(lifted.status == VoxelTransfer::STATUS_OK);
			ZN_TEST_ASSERT(lifted.box == found.box);
			ZN_TEST_ASSERT(lifted.conflicts.size() == 0);
			check_edited_blocks(lifted, found.positions, Vector3i());

			// The same voxel by voxel
			Snapshot expected_world(data);
			for (auto &it : expected_world.blocks) {
				before.blocks.find(it.first)->second->copy_to(*it.second, true);
			}
			VoxelBuffer expected_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
			expected_buffer.create(found.box.size);
			for (const Vector3i position : found.positions) {
				VoxelBuffer &block = expected_world.get_block_at(position);
				const Vector3i block_position = position & (BLOCK_SIZE - 1);
				const Vector3i buffer_position = position - found.box.position;
				for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
					expected_buffer.set_voxel(block.get_voxel(block_position, channel), buffer_position, channel);
					const uint64_t remaining_value = channel == CHANNEL
							? replacement
							: VoxelBuffer::get_default_raw_value(
									  static_cast<VoxelBuffer::ChannelId>(channel), block.get_channel_depth(channel)
							  );
					block.set_voxel(remaining_value, block_position, channel);
				}
				const VoxelMetadata *metadata = block.get_voxel_metadata(block_position);
				if (metadata != nullptr) {
					expected_buffer.get_or_create_voxel_metadata(buffer_position)->copy_from(*metadata);
					block.erase_voxel_metadata(block_position);
					++moved_metadata_count;
				}
			}
			ZN_TEST_ASSERT(is_same(buffer, expected_buffer));
			ZN_TEST_ASSERT(is_same(expected_world, Snapshot(data)));

			// Elsewhere. The voxels that were lifted are not there anymore.
			{
				Vector3i origin = found.box.position +
						Vector3i(rand_range(rng, -20, 20), rand_range(rng, -20, 20), rand_range(rng, -20, 20));
				if (rng.rand(4) != 0) {
					// Mostly within the bounds
					const Vector3i free_size = voxels_box.size - found.box.size + Vector3i(1, 1, 1);
					origin = rand_position(rng, Box3i(voxels_box.position, free_size));
				}
				VoxelIdSet replaceable_ids;
				if (rng.rand(2) == 0) {
					add_ids(replaceable_ids, { 6, 7, rand_range(rng, 1, 5) });
				}
				const Snapshot before_place(data);
				Snapshot expected(data);
				unsigned int expected_conflict_count = 0;
				const bool is_inside = voxels_box.contains(Box3i(origin, buffer.get_size()));
				if (is_inside) {
					for (const Vector3i found_position : found.positions) {
						const Vector3i buffer_position = found_position - found.box.position;
						const Vector3i position = origin + buffer_position;
						const uint64_t previous_value = get_voxel(data, position);
						if (previous_value != 0 && !replaceable_ids.contains(previous_value)) {
							++expected_conflict_count;
						}
						VoxelBuffer &block = expected.get_block_at(position);
						const Vector3i block_position = position & (BLOCK_SIZE - 1);
						for (unsigned int channel = 0; channel < VoxelBuffer::MAX_CHANNELS; ++channel) {
							block.set_voxel(buffer.get_voxel(buffer_position, channel), block_position, channel);
						}
						block.erase_voxel_metadata(block_position);
						const VoxelMetadata *metadata = buffer.get_voxel_metadata(buffer_position);
						if (metadata != nullptr) {
							block.get_or_create_voxel_metadata(block_position)->copy_from(*metadata);
						}
					}
				}
				const VoxelTransfer placed = place(data, origin, buffer, replaceable_ids);
				ZN_TEST_ASSERT(placed.conflicts.size() == expected_conflict_count);
				for (const Vector3i position : placed.conflicts) {
					const uint64_t value = get_voxel(data, position);
					ZN_TEST_ASSERT(value != 0 && !replaceable_ids.contains(value));
					ZN_TEST_ASSERT(buffer.get_voxel(position - origin, CHANNEL) != 0);
				}
				if (!is_inside) {
					ZN_TEST_ASSERT(placed.status == VoxelTransfer::STATUS_OUT_OF_BOUNDS);
				} else if (expected_conflict_count != 0) {
					ZN_TEST_ASSERT(placed.status == VoxelTransfer::STATUS_OVERLAP);
					++overlap_count;
				} else {
					ZN_TEST_ASSERT(placed.status == VoxelTransfer::STATUS_OK);
					check_edited_blocks(placed, found.positions, origin - found.box.position);
					ZN_TEST_ASSERT(is_same(expected, Snapshot(data)));
					++ok_count;
					// Put back what was there
					for (const auto &it : before_place.blocks) {
						std::shared_ptr<VoxelBuffer> block = get_block(data, it.first);
						it.second->copy_to(*block, true);
						ZN_TEST_ASSERT(is_same(*block, *it.second));
					}
				}
				// Only read
				ZN_TEST_ASSERT(is_same(buffer, expected_buffer));
			}

			// Back to where they were
			VoxelIdSet replaceable_ids;
			add_ids(replaceable_ids, { 7 });
			const VoxelTransfer placed = place(data, lifted.box.position, buffer, replaceable_ids);
			ZN_TEST_ASSERT(placed.status == VoxelTransfer::STATUS_OK);
			ZN_TEST_ASSERT(placed.box == found.box);
			ZN_TEST_ASSERT(is_same(before, Snapshot(data)));
		}
	}

	// Otherwise this test has not tested much
	ZN_TEST_ASSERT(ok_count > 10);
	ZN_TEST_ASSERT(overlap_count > 10);
	ZN_TEST_ASSERT(moved_metadata_count > 1000);
}

void test_voxel_transfer_lift_refusals() {
	struct L {
		static void check(VoxelData &data, const ConnectedVoxels &found, const Status expected_status) {
			VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
			buffer.create(Vector3i(2, 3, 4));
			buffer.set_voxel(5, Vector3i(1, 1, 1), CHANNEL);
			VoxelBuffer buffer_before(VoxelBuffer::ALLOCATOR_DEFAULT);
			buffer.copy_to(buffer_before, true);
			const Snapshot before(data);
			const VoxelTransfer result = lift(data, found, buffer);
			ZN_TEST_ASSERT(result.status == expected_status);
			ZN_TEST_ASSERT(is_same(before, Snapshot(data)));
			ZN_TEST_ASSERT(is_same(buffer, buffer_before));
			ZN_TEST_ASSERT((result.conflicts.size() != 0) == (expected_status == VoxelTransfer::STATUS_VOXELS_CHANGED));
		}
	};
	{
		// The search was stopped
		BarWorld world;
		ConnectedVoxelsLimits limits;
		limits.max_voxel_count = 10;
		const ConnectedVoxels found = find(world.data, world.start, 5, limits);
		ZN_TEST_ASSERT(found.positions.size() == 10);
		L::check(world.data, found, VoxelTransfer::STATUS_SEARCH_NOT_FINISHED);
	}
	{
		// Nothing was searched
		BarWorld world;
		L::check(world.data, ConnectedVoxels(), VoxelTransfer::STATUS_SEARCH_NOT_FINISHED);
	}
	// Any voxel has changed
	for (int i = 0; i < BarWorld::LENGTH; ++i) {
		BarWorld world;
		const ConnectedVoxels found = find(world.data, world.start);
		const Vector3i changed_position = world.start + Vector3i(i, 0, 0);
		set_voxel(world.data, changed_position, i % 2 == 0 ? 0 : 4);
		L::check(world.data, found, VoxelTransfer::STATUS_VOXELS_CHANGED);

		VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		const VoxelTransfer result = lift(world.data, found, buffer);
		ZN_TEST_ASSERT(result.conflicts.size() == 1);
		ZN_TEST_ASSERT(result.conflicts[0] == changed_position);
	}
	// Any block is not loaded anymore
	for (int i = 0; i < 2; ++i) {
		BarWorld world;
		const ConnectedVoxels found = find(world.data, world.start);
		world.data.unload_blocks(Box3i(Vector3i(i, 0, 0), Vector3i(1, 1, 1)), 0, nullptr);
		L::check(world.data, found, VoxelTransfer::STATUS_NOT_LOADED);
	}
	{
		// The bounds are smaller
		BarWorld world;
		const ConnectedVoxels found = find(world.data, world.start);
		world.data.set_bounds(Box3i(Vector3i(), Vector3i(16, 16, 16)));
		L::check(world.data, found, VoxelTransfer::STATUS_OUT_OF_BOUNDS);
	}
	{
		// Air can be part of a search
		BarWorld world;
		VoxelConnectionTable table;
		table.voxels.resize(1);
		table.voxels[0].belongs = true;
		table.voxels[0].sides = VoxelConnectionTable::ALL_SIDES;
		ConnectedVoxelsLimits limits;
		limits.max_distance = 2;
		ConnectedVoxels found;
		find_connected_voxels(world.data, CHANNEL, Vector3i(0, 0, 0), table, limits, nullptr, found);
		ZN_TEST_ASSERT(found.status == ConnectedVoxels::STATUS_FINISHED);
		L::check(world.data, found, VoxelTransfer::STATUS_CONTAINS_AIR);
	}
	{
		// A few voxels in a huge box
		BarWorld world;
		world.data.set_bounds(Box3i(Vector3i(-2048, -2048, -2048), Vector3i(4096, 4096, 4096)));
		ConnectedVoxels found = find(world.data, world.start);
		const Vector3i far_position(1000, 1000, 1000);
		found.positions.push_back(far_position);
		found.ids.push_back(1);
		found.distances.push_back(1);
		found.box = Box3i::from_min_max(world.start, far_position + Vector3i(1, 1, 1));
		L::check(world.data, found, VoxelTransfer::STATUS_TOO_LARGE);
	}
}

void test_voxel_transfer_place_refusals() {
	BarWorld world;
	VoxelData &data = world.data;
	VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(lift(data, find(data, world.start), buffer).status == VoxelTransfer::STATUS_OK);
	const int length = BarWorld::LENGTH;
	ZN_TEST_ASSERT(buffer.get_size() == Vector3i(length, 1, 1));

	// `place` makes sure that nothing changes in all of these cases

	// Any voxel is in the way
	for (int i = 0; i < length; ++i) {
		const Vector3i position = world.start + Vector3i(i, 0, 0);
		set_voxel(data, position, 9);
		const VoxelTransfer result = place(data, world.start, buffer);
		ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OVERLAP);
		ZN_TEST_ASSERT(result.conflicts.size() == 1);
		ZN_TEST_ASSERT(result.conflicts[0] == position);
		set_voxel(data, position, 0);
	}

	// Loaded blocks end at 48 and -16. Bounds end at 64 and -64.
	ZN_TEST_ASSERT(place(data, Vector3i(48 - length + 1, 0, 0), buffer).status == VoxelTransfer::STATUS_NOT_LOADED);
	ZN_TEST_ASSERT(place(data, Vector3i(-17, 0, 0), buffer).status == VoxelTransfer::STATUS_NOT_LOADED);
	ZN_TEST_ASSERT(place(data, Vector3i(64 - length + 1, 0, 0), buffer).status == VoxelTransfer::STATUS_OUT_OF_BOUNDS);
	ZN_TEST_ASSERT(place(data, Vector3i(0, 64, 0), buffer).status == VoxelTransfer::STATUS_OUT_OF_BOUNDS);
	ZN_TEST_ASSERT(place(data, Vector3i(0, 0, -65), buffer).status == VoxelTransfer::STATUS_OUT_OF_BOUNDS);

	// At the ends of the range of integers
	const int32_t max_int = std::numeric_limits<int32_t>::max();
	const int32_t min_int = std::numeric_limits<int32_t>::min();
	for (const int32_t x : { min_int, max_int - length, max_int - 1, max_int }) {
		ZN_TEST_ASSERT(place(data, Vector3i(x, 0, 0), buffer).status == VoxelTransfer::STATUS_OUT_OF_BOUNDS);
		ZN_TEST_ASSERT(place(data, Vector3i(0, x, x), buffer).status == VoxelTransfer::STATUS_OUT_OF_BOUNDS);
	}

	// Nothing but air
	VoxelBuffer air(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(place(data, Vector3i(), air).status == VoxelTransfer::STATUS_EMPTY);
	air.create(Vector3i(3, 3, 3));
	ZN_TEST_ASSERT(place(data, Vector3i(), air).status == VoxelTransfer::STATUS_EMPTY);
	air.decompress_channel(CHANNEL);
	air.set_voxel(5, Vector3i(1, 1, 1), VoxelBuffer::CHANNEL_COLOR);
	ZN_TEST_ASSERT(place(data, Vector3i(), air).status == VoxelTransfer::STATUS_EMPTY);

	// Too large
	VoxelBuffer large(VoxelBuffer::ALLOCATOR_DEFAULT);
	large.create(Vector3i(1024, 1024, 65));
	ZN_TEST_ASSERT(place(data, Vector3i(), large).status == VoxelTransfer::STATUS_TOO_LARGE);

	// Only voxels that are not air have to fit. Around one voxel, this buffer reaches out of the bounds.
	VoxelBuffer spacious(VoxelBuffer::ALLOCATOR_DEFAULT);
	spacious.create(Vector3i(300, 3, 300));
	spacious.set_voxel(3, Vector3i(150, 1, 150), CHANNEL);
	set_voxel(data, Vector3i(1, 1, 0), 9);
	const VoxelTransfer result = place(data, Vector3i(-150, 0, -150), spacious);
	ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
	ZN_TEST_ASSERT(result.box == Box3i(Vector3i(0, 1, 0), Vector3i(1, 1, 1)));
	ZN_TEST_ASSERT(get_voxel(data, Vector3i(0, 1, 0)) == 3);
	ZN_TEST_ASSERT(get_voxel(data, Vector3i(1, 1, 0)) == 9);

	// A uniform buffer
	VoxelBuffer uniform(VoxelBuffer::ALLOCATOR_DEFAULT);
	uniform.create(Vector3i(2, 2, 2));
	uniform.fill(4, CHANNEL);
	ZN_TEST_ASSERT(place(data, Vector3i(10, 10, 10), uniform).status == VoxelTransfer::STATUS_OK);
	ZN_TEST_ASSERT(get_voxel(data, Vector3i(11, 11, 11)) == 4);
	ZN_TEST_ASSERT(get_voxel(data, Vector3i(12, 11, 11)) == 0);

	// The structure still fits where it was
	ZN_TEST_ASSERT(place(data, world.start, buffer).status == VoxelTransfer::STATUS_OK);
}

void test_voxel_transfer_formats() {
	const Vector3i position(3, 3, 3);
	{
		// 8 bits in the volume
		VoxelData data;
		VoxelFormat format;
		format.depths[CHANNEL] = VoxelBuffer::DEPTH_8_BIT;
		data.set_format(format);
		data.set_bounds(Box3i(Vector3i(-64, -64, -64), Vector3i(128, 128, 128)));
		std::shared_ptr<VoxelBuffer> block = make_block_voxels();
		format.configure_buffer(*block);
		add_block(data, Vector3i(), block);
		set_voxel(data, position, 200);

		VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		const Snapshot before(data);
		ZN_TEST_ASSERT(lift(data, find(data, position, 255), buffer).status == VoxelTransfer::STATUS_OK);
		ZN_TEST_ASSERT(buffer.get_channel_depth(CHANNEL) == VoxelBuffer::DEPTH_8_BIT);
		ZN_TEST_ASSERT(place(data, position, buffer).status == VoxelTransfer::STATUS_OK);
		ZN_TEST_ASSERT(is_same(before, Snapshot(data)));

		// A buffer with 16 bits could have values that don't fit
		VoxelBuffer wide_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		wide_buffer.create(Vector3i(1, 1, 1));
		wide_buffer.set_voxel(300, Vector3i(), CHANNEL);
		ZN_TEST_ASSERT(place(data, Vector3i(8, 8, 8), wide_buffer).status == VoxelTransfer::STATUS_FORMAT_DIFFERS);
	}
	{
		// Another depth doesn't matter in a channel that is not used. The voxel gets the default value of the block.
		VoxelData data;
		data.set_bounds(Box3i(Vector3i(-64, -64, -64), Vector3i(128, 128, 128)));
		add_air_blocks(data, Box3i(Vector3i(), Vector3i(1, 1, 1)));
		VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		buffer.create(Vector3i(1, 1, 1));
		buffer.set_channel_depth(VoxelBuffer::CHANNEL_SDF, VoxelBuffer::DEPTH_8_BIT);
		buffer.clear_channel(
				VoxelBuffer::CHANNEL_SDF, VoxelBuffer::get_default_sdf_raw_value(VoxelBuffer::DEPTH_8_BIT)
		);
		buffer.set_voxel(2, Vector3i(), CHANNEL);
		set_voxel(data, position, 1234, VoxelBuffer::CHANNEL_SDF);
		ZN_TEST_ASSERT(place(data, position, buffer).status == VoxelTransfer::STATUS_OK);
		ZN_TEST_ASSERT(
				get_voxel(data, position, VoxelBuffer::CHANNEL_SDF) ==
				VoxelBuffer::get_default_sdf_raw_value(VoxelBuffer::DEPTH_16_BIT)
		);

		buffer.set_voxel(5, Vector3i(), VoxelBuffer::CHANNEL_SDF);
		ZN_TEST_ASSERT(place(data, Vector3i(8, 8, 8), buffer).status == VoxelTransfer::STATUS_FORMAT_DIFFERS);
	}
	{
		// A block that doesn't have the format of the volume
		VoxelData data;
		data.set_bounds(Box3i(Vector3i(-64, -64, -64), Vector3i(128, 128, 128)));
		std::shared_ptr<VoxelBuffer> block = make_block_voxels();
		block->set_channel_depth(VoxelBuffer::CHANNEL_COLOR, VoxelBuffer::DEPTH_16_BIT);
		add_block(data, Vector3i(), block);
		set_voxel(data, position, 1);
		const ConnectedVoxels found = find(data, position);
		VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		ZN_TEST_ASSERT(lift(data, found, buffer).status == VoxelTransfer::STATUS_OK);
		ZN_TEST_ASSERT(place(data, position, buffer).status == VoxelTransfer::STATUS_OK);

		set_voxel(data, position, 1000, VoxelBuffer::CHANNEL_COLOR);
		const Snapshot before(data);
		ZN_TEST_ASSERT(lift(data, found, buffer).status == VoxelTransfer::STATUS_FORMAT_DIFFERS);
		ZN_TEST_ASSERT(is_same(before, Snapshot(data)));
	}
	{
		// Channels that are not moved remain in the volume
		BarWorld world;
		const unsigned int channels_mask = ALL_CHANNELS & ~(1 << VoxelBuffer::CHANNEL_COLOR);
		VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		VoxelTransfer result;
		lift_voxels(world.data, find(world.data, world.start), channels_mask, 0, buffer, result);
		ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
		ZN_TEST_ASSERT(get_voxel(world.data, world.start) == 0);
		ZN_TEST_ASSERT(get_voxel(world.data, world.start, VoxelBuffer::CHANNEL_COLOR) == 100);
		ZN_TEST_ASSERT(buffer.get_voxel(Vector3i(), VoxelBuffer::CHANNEL_COLOR) == 0);
		const Vector3i origin = world.start + Vector3i(0, 0, 3);
		set_voxel(world.data, origin, 77, VoxelBuffer::CHANNEL_COLOR);
		place_voxels(world.data, origin, buffer, CHANNEL, channels_mask, VoxelIdSet(), false, result);
		ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
		ZN_TEST_ASSERT(get_voxel(world.data, origin) == 1);
		ZN_TEST_ASSERT(get_voxel(world.data, origin, VoxelBuffer::CHANNEL_COLOR) == 77);
	}
}

// Scripts can have the buffer of a block that is in the terrain. Nothing may be read from it after it was changed.
void test_voxel_transfer_buffer_in_use() {
	BarWorld world;
	VoxelData &data = world.data;
	const Vector3i row(0, 3, 3);
	for (int i = 0; i < 4; ++i) {
		set_voxel(data, row + Vector3i(i, 0, 0), 11 + i);
		set_voxel(data, row + Vector3i(i, 0, 0), 21 + i, VoxelBuffer::CHANNEL_COLOR);
		data.set_voxel_metadata(row + Vector3i(i, 0, 0), i);
	}
	// Only the row remains
	VoxelBuffer bar(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(lift(data, find(data, world.start), bar).status == VoxelTransfer::STATUS_OK);

	const std::shared_ptr<VoxelBuffer> block = get_block(data, Vector3i());
	VoxelIdSet replaceable_ids;
	add_ids(replaceable_ids, { 11, 12, 13, 14 });
	const VoxelTransfer result = place(data, Vector3i(1, 0, 0), *block, replaceable_ids);
	ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
	ZN_TEST_ASSERT(result.box == Box3i(row + Vector3i(1, 0, 0), Vector3i(4, 1, 1)));
	ZN_TEST_ASSERT(get_voxel(data, row) == 11);
	for (int i = 0; i < 4; ++i) {
		const Vector3i position = row + Vector3i(1 + i, 0, 0);
		ZN_TEST_ASSERT(get_voxel(data, position) == static_cast<uint64_t>(11 + i));
		ZN_TEST_ASSERT(get_voxel(data, position, VoxelBuffer::CHANNEL_COLOR) == static_cast<uint64_t>(21 + i));
		ZN_TEST_ASSERT(data.get_voxel_metadata(position) == Variant(i));
	}
}

// Without streaming, blocks that are not stored have no edits, so voxels can be placed there
void test_voxel_transfer_without_streaming() {
	VoxelData data;
	data.set_bounds(Box3i(Vector3i(-64, -64, -64), Vector3i(128, 128, 128)));
	data.set_streaming_enabled(false);

	VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	buffer.create(Vector3i(20, 1, 1));
	buffer.fill(3, CHANNEL);
	buffer.get_or_create_voxel_metadata(Vector3i(19, 0, 0))->set_u64(42);

	const Vector3i origin(5, 5, 5);
	ZN_TEST_ASSERT(place(data, origin, buffer).status == VoxelTransfer::STATUS_NOT_LOADED);
	data.set_full_load_completed(true);

	VoxelTransfer result;
	place_voxels(data, origin, buffer, CHANNEL, ALL_CHANNELS, VoxelIdSet(), false, result);
	ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
	for (int i = 0; i < 20; ++i) {
		ZN_TEST_ASSERT(get_voxel(data, origin + Vector3i(i, 0, 0)) == 3);
	}
	const std::shared_ptr<VoxelBuffer> block = get_block(data, Vector3i(1, 0, 0));
	const VoxelMetadata *metadata = block->get_voxel_metadata(Vector3i(8, 5, 5));
	ZN_TEST_ASSERT(metadata != nullptr && metadata->get_u64() == 42);
}

// Other threads see all voxels of a structure or none, and their edits beside it are not lost
void test_voxel_transfer_during_edits() {
	BarWorld world;
	VoxelData &data = world.data;
	const Box3i bar_box(world.start, Vector3i(BarWorld::LENGTH, 1, 1));
	const Box3i bar_blocks_box = bar_box.downscaled(BLOCK_SIZE);
	static constexpr int MOVE_COUNT = 1000;

	std::atomic_bool is_done = { false };
	std::atomic_int bad_read_count = { 0 };
	std::atomic_int read_count = { 0 };
	std::atomic_int edit_count = { 0 };

	std::thread reader([&]() {
		while (!is_done) {
			unsigned int voxel_count = 0;
			{
				SpatialLock3D::Read srlock(data.get_spatial_lock(0), BoxBounds3i(bar_blocks_box));
				bar_box.for_each_cell([&data, &voxel_count](const Vector3i position) {
					const std::shared_ptr<VoxelBuffer> voxels =
							data.try_get_block_voxels(data.voxel_to_block(position));
					voxel_count += voxels->get_voxel(position & (BLOCK_SIZE - 1), CHANNEL) != 0 ? 1 : 0;
				});
			}
			if (voxel_count != 0 && voxel_count != BarWorld::LENGTH) {
				++bad_read_count;
			}
			++read_count;
			Thread::sleep_usec(1);
		}
	});

	const Box3i edits_box(Vector3i(0, 8, 0), Vector3i(32, 8, 16));
	const int edits_volume = static_cast<int>(Vector3iUtil::get_volume_u64(edits_box.size));
	std::thread editor([&]() {
		while (!is_done || edit_count < edits_volume) {
			const int i = edit_count % edits_volume;
			const Vector3i position = edits_box.position + Vector3i(i % 32, (i / 32) % 8, i / 256);
			data.try_set_voxel(1 + edit_count % 1000, position, CHANNEL);
			++edit_count;
			VoxelSingleValue defval;
			defval.i = 0;
			// Unlike `get_voxel` of this file, this locks the block
			if (data.get_voxel(position, CHANNEL, defval).i != static_cast<uint64_t>(1 + (edit_count - 1) % 1000)) {
				++bad_read_count;
			}
		}
	});

	// Waits for the other threads, so they really run at the same time
	while (read_count == 0 || edit_count == 0) {
		Thread::sleep_usec(100);
	}
	VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	const ConnectedVoxels found = find(data, world.start);
	for (int i = 0; i < MOVE_COUNT; ++i) {
		VoxelTransfer result;
		lift_voxels(data, found, ALL_CHANNELS, 0, buffer, result);
		ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
		place_voxels(data, world.start, buffer, CHANNEL, ALL_CHANNELS, VoxelIdSet(), false, result);
		ZN_TEST_ASSERT(result.status == VoxelTransfer::STATUS_OK);
	}
	is_done = true;
	reader.join();
	editor.join();
	ZN_TEST_ASSERT(bad_read_count == 0);
	ZN_TEST_ASSERT(find(data, world.start).positions == found.positions);
}

} // namespace zylann::voxel::tests
