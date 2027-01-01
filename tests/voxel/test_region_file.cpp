#include "test_region_file.h"
#include "../../engine/voxel_engine.h"
#include "../../streams/region/region_file.h"
#include "../../streams/region/voxel_stream_region_files.h"
#include "../../streams/voxel_block_serializer.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/godot/classes/directory.h"
#include "../../util/godot/classes/file_access.h"
#include "../../util/godot/core/array.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/godot/core/string.h"
#include "../../util/godot/file_utils.h"
#include "../../util/io/log.h"
#include "../../util/string/format.h"
#include "../../util/testing/test_directory.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include "file_write_blocker.h"
#include "test_util.h"
#include <atomic>
#include <limits>
#include <optional>

namespace zylann::voxel::tests {

void test_region_file() {
	const int block_size_po2 = 4;
	const int block_size = 1 << block_size_po2;
	const char *region_file_name = "test_region_file.vxr";
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	String region_file_path = test_dir.get_path().path_join(region_file_name);

	struct RandomBlockGenerator {
		RandomPCG rng;

		RandomBlockGenerator() {
			rng.seed(131183);
		}

		void generate(VoxelBuffer &buffer) {
			buffer.create(Vector3iUtil::create(block_size));
			const unsigned int channel_index = 0;
			buffer.set_channel_depth(channel_index, VoxelBuffer::DEPTH_16_BIT);

			const float r = rng.randf();

			if (r < 0.2f) {
				// Every so often, make a uniform block
				buffer.clear_channel(channel_index, rng.rand() % 256);

			} else if (r < 0.4f) {
				// Every so often, make a semi-uniform block
				buffer.clear_channel(channel_index, rng.rand() % 256);
				const int ymax = rng.rand() % buffer.get_size().y;
				for (int z = 0; z < buffer.get_size().z; ++z) {
					for (int x = 0; x < buffer.get_size().x; ++x) {
						for (int y = 0; y < ymax; ++y) {
							buffer.set_voxel(rng.rand() % 256, x, y, z, channel_index);
						}
					}
				}

			} else {
				// Make a block with enough data to take some significant space even if compressed
				for (int z = 0; z < buffer.get_size().z; ++z) {
					for (int x = 0; x < buffer.get_size().x; ++x) {
						for (int y = 0; y < buffer.get_size().y; ++y) {
							buffer.set_voxel(rng.rand() % 256, x, y, z, channel_index);
						}
					}
				}
			}
		}
	};

	RandomBlockGenerator generator;

	// Create a block of voxels
	VoxelBuffer voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
	generator.generate(voxel_buffer);

	{
		RegionFile region_file;

		// Configure region format
		RegionFormat region_format = region_file.get_format();
		region_format.block_size_po2 = block_size_po2;
		for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
			region_format.channel_depths[channel_index] = voxel_buffer.get_channel_depth(channel_index);
		}
		ZN_TEST_ASSERT(region_file.set_format(region_format));

		// Open file
		const Error open_error = region_file.open(region_file_path, true);
		ZN_TEST_ASSERT(open_error == OK);

		// Save block
		const Error save_error =
				region_file.save_block(Vector3i(1, 2, 3), voxel_buffer, CompressedData::COMPRESSION_LZ4);
		ZN_TEST_ASSERT(save_error == OK);

		// Read back
		VoxelBuffer loaded_voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		const Error load_error = region_file.load_block(Vector3i(1, 2, 3), loaded_voxel_buffer);
		ZN_TEST_ASSERT(load_error == OK);

		// Must be equal
		ZN_TEST_ASSERT(voxel_buffer.equals(loaded_voxel_buffer));
	}
	// Load again but using a new region file object
	{
		RegionFile region_file;

		// Open file
		const Error open_error = region_file.open(region_file_path, false);
		ZN_TEST_ASSERT(open_error == OK);

		// Read back
		VoxelBuffer loaded_voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		const Error load_error = region_file.load_block(Vector3i(1, 2, 3), loaded_voxel_buffer);
		ZN_TEST_ASSERT(load_error == OK);

		// Must be equal
		ZN_TEST_ASSERT(voxel_buffer.equals(loaded_voxel_buffer));
	}
	// Save many blocks
	{
		RegionFile region_file;

		// Open file
		const Error open_error = region_file.open(region_file_path, false);
		ZN_TEST_ASSERT(open_error == OK);

		RandomPCG rng;

		struct Chunk {
			VoxelBuffer voxels;
			Chunk() : voxels(VoxelBuffer::ALLOCATOR_DEFAULT) {}
		};

		StdUnorderedMap<Vector3i, Chunk> buffers;
		const Vector3i region_size = region_file.get_format().region_size;

		for (int i = 0; i < 1000; ++i) {
			const Vector3i pos = Vector3i( //
					rng.rand() % uint32_t(region_size.x), //
					rng.rand() % uint32_t(region_size.y), //
					rng.rand() % uint32_t(region_size.z) //
			);
			generator.generate(voxel_buffer);

			// Save block
			const Error save_error = region_file.save_block(pos, voxel_buffer, CompressedData::COMPRESSION_LZ4);
			ZN_TEST_ASSERT(save_error == OK);

			// Note, the same position can occur twice, we just overwrite
			buffers[pos].voxels = std::move(voxel_buffer);
		}

		// Read back
		for (auto it = buffers.begin(); it != buffers.end(); ++it) {
			VoxelBuffer loaded_voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
			const Error load_error = region_file.load_block(it->first, loaded_voxel_buffer);
			ZN_TEST_ASSERT(load_error == OK);
			ZN_TEST_ASSERT(it->second.voxels.equals(loaded_voxel_buffer));
		}

		const Error close_error = region_file.close();
		ZN_TEST_ASSERT(close_error == OK);

		// Open file
		const Error open_error2 = region_file.open(region_file_path, false);
		ZN_TEST_ASSERT(open_error2 == OK);

		// Read back again
		for (auto it = buffers.begin(); it != buffers.end(); ++it) {
			VoxelBuffer loaded_voxel_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
			const Error load_error = region_file.load_block(it->first, loaded_voxel_buffer);
			ZN_TEST_ASSERT(load_error == OK);
			ZN_TEST_ASSERT(it->second.voxels.equals(loaded_voxel_buffer));
		}
	}
}

// Test based on an issue from `I am the Carl` on Discord. It should only not crash or cause errors.
void test_voxel_stream_region_files() {
	const int block_size_po2 = 4;
	const int block_size = 1 << block_size_po2;

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());

	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_block_size_po2(block_size_po2);
	stream->set_directory(test_dir.get_path());

	RandomPCG rng;

	for (int cycle = 0; cycle < 1000; ++cycle) {
		VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
		buffer.create(block_size, block_size, block_size);

		// Make a block with enough data to take some significant space even if compressed
		for (int z = 0; z < buffer.get_size().z; ++z) {
			for (int x = 0; x < buffer.get_size().x; ++x) {
				for (int y = 0; y < buffer.get_size().y; ++y) {
					buffer.set_voxel(rng.rand() % 256, x, y, z, 0);
				}
			}
		}

		// Dividing coordinate so it saves multiple times the same block. That should not crash.
		VoxelStream::VoxelQueryData q{ buffer, Vector3(cycle / 16, 0, 0), 0, VoxelStream::RESULT_ERROR };
		stream->save_voxel_block(q);
	}
}

void test_voxel_stream_region_files_lods() {
	const uint32_t block_size_po2 = 4;
	const uint32_t block_size = 1 << block_size_po2;
	const uint8_t lod_count = 3;
	const uint32_t cycles = 1000;
	const Vector3i center_blocks = Vector3i();
	const uint32_t radius_blocks = 8;
	const uint32_t seed = 131183;

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());

	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_block_size_po2(block_size_po2);
	stream->set_directory(test_dir.get_path());

	struct L {
		static int randi(RandomPCG &rng, const int min, const int max) {
			return min + static_cast<int>(rng.rand() % (max - min));
		}
		static Vector3i get_random_position(RandomPCG &rng, const Vector3i center, const uint32_t radius) {
			return Vector3i(
					randi(rng, center.x - radius, center.x + radius),
					randi(rng, center.y - radius, center.y + radius),
					randi(rng, center.z - radius, center.z + radius)
			);
		}
		static void generate_block(RandomPCG &rng, VoxelBuffer &buffer, uint32_t index) {
			// Make a block with enough data to take some significant space even if compressed
			for (int z = 0; z < buffer.get_size().z; ++z) {
				for (int x = 0; x < buffer.get_size().x; ++x) {
					for (int y = 0; y < buffer.get_size().y; ++y) {
						buffer.set_voxel(rng.rand() % 10000, x, y, z, 0);
						// buffer.set_voxel((x + y + z + index) % 10000, x, y, z, 0);
					}
				}
			}
		}
	};

	struct SavedBlock {
		VoxelBuffer voxels;
		Vector3i pos;
		uint8_t lod;
		bool overwritten = false;
	};

	StdVector<SavedBlock> saved_blocks;

	{
		RandomPCG rng;
		rng.seed(seed);

		uint32_t index = 0;
		for (uint8_t lod_index = 0; lod_index < lod_count; ++lod_index) {
			for (uint32_t cycle = 0; cycle < cycles; ++cycle) {
				VoxelBuffer buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
				buffer.create(block_size, block_size, block_size);
				L::generate_block(rng, buffer, index);

				const Vector3i block_pos = L::get_random_position(rng, center_blocks, radius_blocks);

				VoxelStream::VoxelQueryData q{ buffer, block_pos, lod_index, VoxelStream::RESULT_ERROR };
				stream->save_voxel_block(q);

				for (SavedBlock &b : saved_blocks) {
					if (b.overwritten) {
						continue;
					}
					if (b.lod == lod_index && b.pos == block_pos) {
						b.overwritten = true;
						break;
					}
				}

				saved_blocks.push_back({ std::move(buffer), block_pos, lod_index, false });
				index += 1;
			}
		}
	}
	{
		for (uint32_t index = 0; index < saved_blocks.size(); ++index) {
			const SavedBlock &expected_block = saved_blocks[index];
			if (expected_block.overwritten) {
				continue;
			}

			VoxelBuffer found_buffer(VoxelBuffer::ALLOCATOR_DEFAULT);
			found_buffer.create(block_size, block_size, block_size);

			VoxelStream::VoxelQueryData q{
				found_buffer, expected_block.pos, expected_block.lod, VoxelStream::RESULT_ERROR
			};
			stream->load_voxel_block(q);

			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			if (!q.voxel_buffer.equals(expected_block.voxels)) {
				for (unsigned int i = 0; i < saved_blocks.size(); ++i) {
					if (i == index) {
						continue;
					}
					const SavedBlock &b = saved_blocks[i];
					if (b.voxels.equals(q.voxel_buffer)) {
						ZN_PRINT_VERBOSE(
								format("Loaded block #{} at {} lod {} found unequal, but is equal to #{} at {} lod {} "
									   "overwritten: {}",
									   index,
									   expected_block.pos,
									   static_cast<int>(expected_block.lod),
									   i,
									   b.pos,
									   static_cast<int>(b.lod),
									   b.overwritten)
						);
					}
				}
				print_channel_as_ascii(q.voxel_buffer, 0, 4);
			}

			ZN_TEST_ASSERT(q.voxel_buffer.equals(expected_block.voxels));
		}
	}
}

namespace {

const uint32_t TEST_SECTOR_SIZE = 512;
const Vector3i SMALL_REGION_SIZE(4, 4, 4);

RegionFormat make_test_region_format(const Vector3i region_size) {
	RegionFormat format;
	format.block_size_po2 = 3;
	format.region_size = region_size;
	const VoxelBuffer default_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	for (unsigned int i = 0; i < format.channel_depths.size(); ++i) {
		format.channel_depths[i] = default_voxels.get_channel_depth(i);
	}
	format.channel_depths[0] = VoxelBuffer::DEPTH_16_BIT;
	format.sector_size = TEST_SECTOR_SIZE;
	return format;
}

uint32_t get_test_header_size(const Vector3i region_size) {
	return 20 + Vector3iUtil::get_volume_u64(region_size) * sizeof(uint32_t);
}

// Makes a block that takes 1 to 3 sectors
void make_test_block(VoxelBuffer &voxels, const unsigned int sector_count, const int seed) {
	ZN_TEST_ASSERT(sector_count >= 1 && sector_count <= 3);
	RandomPCG rng;
	rng.seed(seed);
	voxels.create(Vector3iUtil::create(8));
	voxels.set_channel_depth(0, VoxelBuffer::DEPTH_16_BIT);
	// Random values can't be compressed
	unsigned int random_count = (TEST_SECTOR_SIZE * (sector_count - 1) + 100) / sizeof(uint16_t);
	for (int z = 0; z < 8; ++z) {
		for (int x = 0; x < 8; ++x) {
			for (int y = 0; y < 8; ++y) {
				voxels.set_voxel(random_count > 0 ? rng.rand() % 65536 : seed, x, y, z, 0);
				random_count -= random_count > 0 ? 1 : 0;
			}
		}
	}
	BlockSerializer::SerializeResult result =
			BlockSerializer::serialize_and_compress(voxels, CompressedData::COMPRESSION_LZ4);
	ZN_TEST_ASSERT(result.success);
	ZN_TEST_ASSERT((result.data.size() + 4 - 1) / TEST_SECTOR_SIZE + 1 == sector_count);
}

Error save_test_block(RegionFile &region, const Vector3i position, const unsigned int sector_count, const int seed) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	make_test_block(voxels, sector_count, seed);
	return region.save_block(position, voxels, CompressedData::COMPRESSION_LZ4);
}

// If the block can be loaded, it must be the right one
Error load_test_block(RegionFile &region, const Vector3i position, const unsigned int sector_count, const int seed) {
	VoxelBuffer loaded_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	loaded_voxels.create(Vector3iUtil::create(8));
	const Error error = region.load_block(position, loaded_voxels);
	if (error == OK) {
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		make_test_block(voxels, sector_count, seed);
		ZN_TEST_ASSERT(loaded_voxels.equals(voxels));
	}
	return error;
}

void open_test_region(RegionFile &region, const String &path, const Vector3i region_size, const bool create) {
	ZN_TEST_ASSERT(region.set_format(make_test_region_format(region_size)));
	ZN_TEST_ASSERT(region.open(path, create) == OK);
}

PackedByteArray read_file(const String &path) {
	return FileAccess::get_file_as_bytes(path);
}

void write_file(const String &path, const PackedByteArray &data) {
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	ZN_TEST_ASSERT(f.is_valid());
	f->store_buffer(data);
}

struct RegionTestBlock {
	Vector3i position;
	unsigned int sector_count;
	int seed;
};

// Saves a block while one of the sectors can't be written. Returns false if saving worked anyway.
bool test_region_file_failed_write(
		const String &path,
		const PackedByteArray &original_data,
		Span<const RegionTestBlock> blocks,
		const RegionTestBlock new_block,
		const unsigned int blocked_sector,
		const uint64_t blocked_size,
		const bool save_again
) {
	write_file(path, original_data);
	RegionFile region;
	open_test_region(region, path, SMALL_REGION_SIZE, false);

	bool saved;
	{
		FileWriteBlocker blocker(
				path, get_test_header_size(SMALL_REGION_SIZE) + blocked_sector * TEST_SECTOR_SIZE, blocked_size
		);
		saved = save_test_block(region, new_block.position, new_block.sector_count, new_block.seed) == OK;
		if (!saved) {
			ZN_TEST_ASSERT(!region.has_block(new_block.position));
			ZN_TEST_ASSERT(
					load_test_block(region, new_block.position, new_block.sector_count, new_block.seed) ==
					ERR_DOES_NOT_EXIST
			);
			for (const RegionTestBlock &block : blocks) {
				if (block.position != new_block.position) {
					// It may be unreadable at the moment, but it must not count as missing
					ZN_TEST_ASSERT(region.has_block(block.position));
					// Reading blocked sectors is slow on Windows, so only do it when there are few of them
					ZN_TEST_ASSERT(
							blocked_size > TEST_SECTOR_SIZE ||
							load_test_block(region, block.position, block.sector_count, block.seed) !=
									ERR_DOES_NOT_EXIST
					);
				}
			}
			// It can also be tried again too early
			for (int i = 0; i < 2; ++i) {
				ZN_TEST_ASSERT(
						save_test_block(region, new_block.position, new_block.sector_count, new_block.seed) != OK
				);
				ZN_TEST_ASSERT(!region.has_block(new_block.position));
			}
		}
	}

	if (save_again && !saved) {
		ZN_TEST_ASSERT(save_test_block(region, new_block.position, new_block.sector_count, new_block.seed) == OK);
	}
	ZN_TEST_ASSERT(region.flush());

	// With the same instance, and like after starting the program again
	RegionFile region2;
	open_test_region(region2, path, SMALL_REGION_SIZE, false);
	for (RegionFile *r : { &region, &region2 }) {
		for (const RegionTestBlock &block : blocks) {
			if (block.position != new_block.position) {
				ZN_TEST_ASSERT(load_test_block(*r, block.position, block.sector_count, block.seed) == OK);
			}
		}
		ZN_TEST_ASSERT(
				load_test_block(*r, new_block.position, new_block.sector_count, new_block.seed) ==
				(saved || save_again ? OK : ERR_DOES_NOT_EXIST)
		);
		ZN_TEST_ASSERT(r->close() == OK);
	}
	return saved;
}

VoxelStream::ResultCode get_stream_load_result(VoxelStreamRegionFiles &stream, const Vector3i position) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(16));
	VoxelStream::VoxelQueryData q{ voxels, position, 0, VoxelStream::RESULT_BLOCK_FOUND };
	stream.load_voxel_block(q);
	return q.result;
}

int load_stream_value(VoxelStreamRegionFiles &stream, const Vector3i position) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(16));
	VoxelStream::VoxelQueryData q{ voxels, position, 0, VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	ZN_TEST_ASSERT(q.result != VoxelStream::RESULT_ERROR);
	return q.result == VoxelStream::RESULT_BLOCK_NOT_FOUND ? -1 : voxels.get_voxel(Vector3i(1, 2, 3), 0);
}

bool save_stream_value(VoxelStreamRegionFiles &stream, const Vector3i position, const int value) {
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Vector3iUtil::create(16));
	voxels.set_voxel(value, Vector3i(1, 2, 3), 0);
	VoxelStream::VoxelQueryData q{ voxels, position, 0, VoxelStream::RESULT_BLOCK_FOUND };
	stream.save_voxel_block(q);
	return q.result == VoxelStream::RESULT_BLOCK_FOUND;
}

Ref<VoxelStreamRegionFiles> open_test_stream(const String &directory) {
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_directory(directory);
	return stream;
}

// More than the stream keeps open
const int TEST_REGION_COUNT = 12;

// First block of a region
Vector3i get_region_test_position(const int region_index) {
	return Vector3i(region_index * 16, 0, 0);
}

String get_region_test_path(const String &directory, const int region_index) {
	return directory.path_join(String("regions/lod0/r.{0}.0.0.vxr").format(varray(region_index)));
}

} // namespace

// Whichever sector can't be written while saving a block, the save must tell it, no other block may be lost, and saving
// must work once the sector can be written.
void test_region_file_failed_writes() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");

	const RegionTestBlock blocks[] = {
		{ Vector3i(0, 0, 0), 1, 1 }, //
		{ Vector3i(1, 0, 0), 2, 2 }, //
		{ Vector3i(2, 0, 0), 3, 3 }, //
		{ Vector3i(3, 0, 0), 1, 4 }, //
		{ Vector3i(0, 1, 0), 3, 5 }, //
		{ Vector3i(1, 1, 0), 2, 6 } //
	};
	unsigned int sector_count = 0;
	{
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, true);
		for (const RegionTestBlock &block : blocks) {
			ZN_TEST_ASSERT(save_test_block(region, block.position, block.sector_count, block.seed) == OK);
			sector_count += block.sector_count;
		}
		ZN_TEST_ASSERT(region.close() == OK);
	}
	const PackedByteArray original_data = read_file(path);

	const RegionTestBlock new_blocks[] = { // New block
										   { Vector3i(2, 2, 2), 3, 10 },
										   // Same size, in the middle and at the end
										   { Vector3i(1, 0, 0), 2, 11 },
										   { Vector3i(1, 1, 0), 2, 12 },
										   // Smaller
										   { Vector3i(2, 0, 0), 1, 13 },
										   { Vector3i(1, 1, 0), 1, 14 },
										   // Smaller, and all sectors that are moved replace removed ones. On Windows,
										   // only these can be read when they can't be written.
										   { Vector3i(0, 1, 0), 1, 18 },
										   // Larger
										   { Vector3i(0, 0, 0), 2, 15 },
										   { Vector3i(1, 0, 0), 3, 16 },
										   { Vector3i(1, 1, 0), 3, 17 }
	};
	for (const RegionTestBlock &new_block : new_blocks) {
		unsigned int failure_count = 0;
		for (unsigned int blocked_sector = 0; blocked_sector < sector_count + 3; ++blocked_sector) {
			for (const bool save_again : { true, false }) {
				if (test_region_file_failed_write(
							path,
							original_data,
							Span<const RegionTestBlock>(blocks, std::size(blocks)),
							new_block,
							blocked_sector,
							save_again ? uint64_t(TEST_SECTOR_SIZE) : FileWriteBlocker::TO_END,
							save_again
					)) {
					// This sector is not written
					break;
				}
				++failure_count;
			}
		}
		ZN_TEST_ASSERT(failure_count > 0);
	}
}

// The header is only written when flushing or closing, so these must tell if it failed
void test_region_file_failed_header() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");
	const Vector3i region_size(16, 16, 16);
	const Vector3i position(1, 2, 3);

	// The error comes at once if more is written than the buffer of the handle can store, otherwise only later
	for (const uint64_t blocked_begin : { 0, 4096, 16000 }) {
		RegionFile region;
		open_test_region(region, path, region_size, true);
		ZN_TEST_ASSERT(region.flush());
		ZN_TEST_ASSERT(save_test_block(region, position, 2, 1) == OK);
		{
			FileWriteBlocker blocker(path, blocked_begin, 100);
			ZN_TEST_ASSERT(!region.flush());
			ZN_TEST_ASSERT(!region.flush());
			ZN_TEST_ASSERT(region.has_block(position));
		}
		ZN_TEST_ASSERT(region.flush());
		RegionFile region2;
		open_test_region(region2, path, region_size, false);
		ZN_TEST_ASSERT(load_test_block(region2, position, 2, 1) == OK);
		ZN_TEST_ASSERT(region2.close() == OK);

		ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 1, 2) == OK);
		{
			FileWriteBlocker blocker(path, blocked_begin, 100);
			ZN_TEST_ASSERT(region.close() != OK);
		}
		ZN_TEST_ASSERT(DirAccess::remove_absolute(path) == OK);
	}
}

// If a new region file could not be completed, the next attempt must not find a damaged one
void test_region_file_failed_creation() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");
	const Vector3i region_size(16, 16, 16);

	for (const uint64_t blocked_begin : { 0, 10, 5000, 16000 }) {
		RegionFile region;
		ZN_TEST_ASSERT(region.set_format(make_test_region_format(region_size)));
		{
			FileWriteBlocker blocker(path, blocked_begin);
			ZN_TEST_ASSERT(region.open(path, true) != OK);
			ZN_TEST_ASSERT(!region.is_open());
		}
		ZN_TEST_ASSERT(!zylann::godot::file_exists(path));
		ZN_TEST_ASSERT(region.open(path, true) == OK);
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 1, 1) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
		RegionFile region2;
		open_test_region(region2, path, region_size, false);
		ZN_TEST_ASSERT(load_test_block(region2, Vector3i(), 1, 1) == OK);
		ZN_TEST_ASSERT(region2.close() == OK);
		ZN_TEST_ASSERT(DirAccess::remove_absolute(path) == OK);
	}

	// Incomplete files from before, or if the program ended meanwhile
	PackedByteArray data;
	{
		RegionFile region;
		open_test_region(region, path, region_size, true);
		ZN_TEST_ASSERT(region.close() == OK);
		data = read_file(path);
		ZN_TEST_ASSERT(uint32_t(data.size()) == get_test_header_size(region_size));
	}
	for (const int size : { 0, 5, 19, 4096, int(data.size()) - 1 }) {
		write_file(path, data.slice(0, size));
		RegionFile region;
		open_test_region(region, path, region_size, true);
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 1, 1) == OK);
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(), 1, 1) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
	}

	// A smaller file is not an incomplete one if it has another format
	{
		ZN_TEST_ASSERT(DirAccess::remove_absolute(path) == OK);
		RegionFile region;
		open_test_region(region, path, Vector3i(2, 2, 2), true);
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 1, 1) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
	}
	{
		RegionFile region;
		open_test_region(region, path, region_size, true);
		ZN_TEST_ASSERT(region.get_format().region_size == Vector3i(2, 2, 2));
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(), 1, 1) == OK);
	}
}

// Files that end too early must not crash, and blocks can still be saved in them
void test_region_file_truncated() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");
	const uint32_t header_size = get_test_header_size(SMALL_REGION_SIZE);
	PackedByteArray data;
	{
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, true);
		for (int i = 0; i < 3; ++i) {
			ZN_TEST_ASSERT(save_test_block(region, Vector3i(i, 0, 0), 2, i) == OK);
		}
		ZN_TEST_ASSERT(region.close() == OK);
		data = read_file(path);
	}

	{
		Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ_WRITE);
		ZN_TEST_ASSERT(f.is_valid());
		ZN_TEST_ASSERT(zylann::godot::flush_and_check(**f, data.size()));
		ZN_TEST_ASSERT(!zylann::godot::flush_and_check(**f, data.size() + 1));
	}

	// In the last block, where it begins, and before
	for (const uint32_t sectors_size : { TEST_SECTOR_SIZE * 5, TEST_SECTOR_SIZE * 4, TEST_SECTOR_SIZE * 4 - 700 }) {
		write_file(path, data.slice(0, header_size + sectors_size));
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, false);
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(0, 0, 0), 2, 0) == OK);
		const Error error = load_test_block(region, Vector3i(2, 0, 0), 2, 2);
		ZN_TEST_ASSERT(error != OK && error != ERR_DOES_NOT_EXIST);
		// This moves the others
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(0, 0, 0), 3, 10) == OK);
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(0, 0, 0), 3, 10) == OK);
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(2, 0, 0), 2, 2) != OK);
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(2, 0, 0), 2, 12) == OK);
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(2, 0, 0), 2, 12) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
	}
}

// Files of version 2 are converted when something is saved, which makes them longer
void test_region_file_failed_migration() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");
	// More than what is read at once when looking for errors at the beginning
	const int block_count = 8;
	const auto get_position = [](const int i) { return Vector3i(i % 4, i / 4, 0); };
	const Vector3i new_position(3, 3, 3);
	PackedByteArray data;
	{
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, true);
		for (int i = 0; i < block_count; ++i) {
			ZN_TEST_ASSERT(save_test_block(region, get_position(i), 2, i) == OK);
		}
		ZN_TEST_ASSERT(region.close() == OK);
		// It has no format, but is the same otherwise
		const PackedByteArray new_data = read_file(path);
		data = new_data.slice(0, 5);
		data.set(4, 2);
		data.append_array(new_data.slice(20));
	}

	for (const bool can_save : { false, true }) {
		write_file(path, data);
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, false);
		if (!can_save) {
			FileWriteBlocker blocker(path, data.size());
			for (int i = 0; i < 2; ++i) {
				ZN_TEST_ASSERT(save_test_block(region, new_position, 1, 100) != OK);
				ZN_TEST_ASSERT(load_test_block(region, Vector3i(0, 0, 0), 2, 0) != ERR_DOES_NOT_EXIST);
				ZN_TEST_ASSERT(!region.has_block(new_position));
			}
		}
		// Nothing was moved
		ZN_TEST_ASSERT(load_test_block(region, Vector3i(0, 0, 0), 2, 0) == OK);
		ZN_TEST_ASSERT(region.flush());
		ZN_TEST_ASSERT(save_test_block(region, new_position, 1, 100) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
		RegionFile region2;
		open_test_region(region2, path, SMALL_REGION_SIZE, false);
		for (int i = 0; i < block_count; ++i) {
			ZN_TEST_ASSERT(load_test_block(region2, get_position(i), 2, i) == OK);
		}
		ZN_TEST_ASSERT(load_test_block(region2, new_position, 1, 100) == OK);
		ZN_TEST_ASSERT(region2.close() == OK);
	}

	// If the beginning can't be written, or moving blocks fails, blocks must not be taken from wrong places
	for (const uint64_t blocked_begin : { 0, 5000 }) {
		write_file(path, data);
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, false);
		{
			FileWriteBlocker blocker(path, blocked_begin, 1);
			ZN_TEST_ASSERT(save_test_block(region, new_position, 1, 100) != OK);
		}
		for (int i = 0; i < block_count; ++i) {
			ZN_TEST_ASSERT(load_test_block(region, get_position(i), 2, i) != ERR_DOES_NOT_EXIST);
		}
		const PackedByteArray data_after_failure = read_file(path);
		if (blocked_begin == 0 || data_after_failure.size() == data.size()) {
			// Nothing was moved. This is always the case where files can't be made longer while a part is blocked.
			ZN_TEST_ASSERT(save_test_block(region, new_position, 1, 100) == OK);
			for (int i = 0; i < block_count; ++i) {
				ZN_TEST_ASSERT(load_test_block(region, get_position(i), 2, i) == OK);
			}
			ZN_TEST_ASSERT(load_test_block(region, new_position, 1, 100) == OK);
			ZN_TEST_ASSERT(region.close() == OK);
		} else {
			// Only a part was moved. Converting it again would damage more, and saving would seem to work.
			ZN_TEST_ASSERT(save_test_block(region, new_position, 1, 100) != OK);
			ZN_TEST_ASSERT(load_test_block(region, Vector3i(0, 0, 0), 2, 0) != OK);
			ZN_TEST_ASSERT(!region.flush());
			ZN_TEST_ASSERT(region.close() != OK);
			ZN_TEST_ASSERT(read_file(path) == data_after_failure);
		}
	}
}

// A region file that can't be opened may have blocks, so it must not be replaced with a new one, even if it can be
// opened again a moment later
void test_region_file_failed_opening() {
	if (!FileOpenBlocker::is_supported()) {
		ZN_PRINT_WARNING("Skipping test_region_file_failed_opening, this user can open every file");
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");
	{
		RegionFile region;
		open_test_region(region, path, SMALL_REGION_SIZE, true);
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 2, 1) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
	}
	const PackedByteArray data = read_file(path);

	struct Opening {
		RegionFile region;
		String path;
		Error error = OK;
		std::atomic_bool finished = { false };

		static void run(void *userdata) {
			Opening &self = *static_cast<Opening *>(userdata);
			self.error = self.region.open(self.path, true);
			self.finished = true;
		}
	};
	Opening opening;
	opening.path = path;
	ZN_TEST_ASSERT(opening.region.set_format(make_test_region_format(SMALL_REGION_SIZE)));
	Thread thread;
	{
		// To create a file, the directory is locked first. So if that is tried, it goes on after the file can be opened
		// again.
		VoxelFileLockerWrite directory_lock(zylann::godot::to_std_string(path.get_base_dir()));
		FileOpenBlocker blocker(path, false);
		thread.start(Opening::run, &opening);
		for (int i = 0; i < 5000 && !opening.finished; ++i) {
			Thread::sleep_usec(1000);
		}
	}
	thread.wait_to_finish();
	ZN_TEST_ASSERT(opening.error != OK && opening.error != ERR_FILE_NOT_FOUND);
	ZN_TEST_ASSERT(!opening.region.is_open());
	ZN_TEST_ASSERT(read_file(path) == data);

	ZN_TEST_ASSERT(opening.region.open(path, true) == OK);
	ZN_TEST_ASSERT(load_test_block(opening.region, Vector3i(), 2, 1) == OK);
	ZN_TEST_ASSERT(save_test_block(opening.region, Vector3i(1, 0, 0), 1, 2) == OK);
	ZN_TEST_ASSERT(opening.region.close() == OK);

	RegionFile region;
	open_test_region(region, path, SMALL_REGION_SIZE, false);
	ZN_TEST_ASSERT(load_test_block(region, Vector3i(), 2, 1) == OK);
	ZN_TEST_ASSERT(load_test_block(region, Vector3i(1, 0, 0), 1, 2) == OK);
	ZN_TEST_ASSERT(region.close() == OK);

	ZN_TEST_ASSERT(DirAccess::remove_absolute(path) == OK);
	ZN_TEST_ASSERT(region.open(path, false) == ERR_FILE_NOT_FOUND);
}

// The stream closes the region that was opened first when there are too many
void test_voxel_stream_region_files_close_oldest() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(test_dir.get_path());
	for (int i = 0; i < TEST_REGION_COUNT; ++i) {
		ZN_TEST_ASSERT(save_stream_value(**stream, get_region_test_position(i), i + 1));
	}
	// Those that are closed have their header, so others can find their block
	unsigned int closed_count = 0;
	for (int i = 0; i < TEST_REGION_COUNT; ++i) {
		Ref<VoxelStreamRegionFiles> stream2 = open_test_stream(test_dir.get_path());
		if (load_stream_value(**stream2, get_region_test_position(i)) == i + 1) {
			ZN_TEST_ASSERT(closed_count == uint32_t(i));
			++closed_count;
		}
	}
	ZN_TEST_ASSERT(closed_count > 0 && closed_count < TEST_REGION_COUNT);
}

// If a region can't be written when it has to be closed, its blocks must still be found, and `flush` tells it
void test_voxel_stream_region_files_failed_closing() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path().path_join("a");
	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		for (int i = 0; i < TEST_REGION_COUNT; ++i) {
			ZN_TEST_ASSERT(save_stream_value(**stream, get_region_test_position(i), i + 1));
		}
		ZN_TEST_ASSERT(stream->flush());
	}

	const Vector3i new_position = get_region_test_position(0) + Vector3i(1, 0, 0);
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
	ZN_TEST_ASSERT(save_stream_value(**stream, new_position, 100));
	{
		FileWriteBlocker blocker(get_region_test_path(directory, 0), 8192, 100);
		for (int repeat = 0; repeat < 2; ++repeat) {
			for (int i = 1; i < TEST_REGION_COUNT; ++i) {
				ZN_TEST_ASSERT(load_stream_value(**stream, get_region_test_position(i)) == i + 1);
			}
		}
		ZN_TEST_ASSERT(load_stream_value(**stream, new_position) == 100);
		ZN_TEST_ASSERT(!stream->flush());
	}
	ZN_TEST_ASSERT(stream->flush());
	ZN_TEST_ASSERT(load_stream_value(**open_test_stream(directory), new_position) == 100);

	// With another directory, there is no way back, so only the next flush can tell it
	ZN_TEST_ASSERT(save_stream_value(**stream, new_position + Vector3i(1, 0, 0), 101));
	{
		FileWriteBlocker blocker(get_region_test_path(directory, 0), 8192, 100);
		stream->set_directory(test_dir.get_path().path_join("b"));
	}
	ZN_TEST_ASSERT(!stream->flush());
	ZN_TEST_ASSERT(stream->flush());
}

// If none of the open regions can be written, others must still be opened
void test_voxel_stream_region_files_failed_closing_of_all() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path();
	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		for (int i = 0; i < TEST_REGION_COUNT; ++i) {
			ZN_TEST_ASSERT(save_stream_value(**stream, get_region_test_position(i), i + 1));
		}
		ZN_TEST_ASSERT(stream->flush());
	}

	// As many as the stream keeps open
	const int modified_region_count = 8;
	const Vector3i offset(1, 0, 0);
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
	for (int i = 0; i < modified_region_count; ++i) {
		ZN_TEST_ASSERT(save_stream_value(**stream, get_region_test_position(i) + offset, 100 + i));
	}
	// None of them was closed yet, so others can't find the new blocks
	for (int i = 0; i < modified_region_count; ++i) {
		ZN_TEST_ASSERT(load_stream_value(**open_test_stream(directory), get_region_test_position(i) + offset) == -1);
	}
	{
		// An array, because they must be removed in reverse order
		std::optional<FileWriteBlocker> blockers[modified_region_count];
		for (int i = 0; i < modified_region_count; ++i) {
			blockers[i].emplace(get_region_test_path(directory, i), 8192, 100);
		}
		for (int i = modified_region_count; i < TEST_REGION_COUNT; ++i) {
			ZN_TEST_ASSERT(load_stream_value(**stream, get_region_test_position(i)) == i + 1);
		}
		for (int i = 0; i < modified_region_count; ++i) {
			ZN_TEST_ASSERT(load_stream_value(**stream, get_region_test_position(i) + offset) == 100 + i);
		}
		ZN_TEST_ASSERT(!stream->flush());
	}
	ZN_TEST_ASSERT(stream->flush());
	stream = open_test_stream(directory);
	for (int i = 0; i < modified_region_count; ++i) {
		ZN_TEST_ASSERT(load_stream_value(**stream, get_region_test_position(i) + offset) == 100 + i);
	}
}

// If the metadata of the stream could not be written, saving a block must fail, and work later
void test_voxel_stream_region_files_failed_metadata() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path();
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
	{
		FileWriteBlocker blocker(directory.path_join("meta.vxrm"), 0);
		// Only once, because the incomplete file is removed, and on Windows another one can be written
		ZN_TEST_ASSERT(!save_stream_value(**stream, Vector3i(), 1));
	}
	ZN_TEST_ASSERT(!zylann::godot::file_exists(directory.path_join("meta.vxrm")));
	// Versions without that check left an empty file
	write_file(directory.path_join("meta.vxrm"), PackedByteArray());
	ZN_TEST_ASSERT(load_stream_value(**stream, Vector3i()) == -1);
	ZN_TEST_ASSERT(save_stream_value(**stream, Vector3i(), 1));
	ZN_TEST_ASSERT(stream->flush());
	ZN_TEST_ASSERT(load_stream_value(**open_test_stream(directory), Vector3i()) == 1);
}

// Metadata that can't be read must not be replaced when a block is saved, or when the settings are changed
void test_voxel_stream_region_files_failed_opening_of_metadata() {
	if (!FileOpenBlocker::is_supported()) {
		ZN_PRINT_WARNING("Skipping a test of metadata of region files, this user can open every file");
		return;
	}
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path();
	const String meta_path = directory.path_join("meta.vxrm");
	const Vector3i position(9, 0, 0);
	{
		Ref<VoxelStreamRegionFiles> stream;
		stream.instantiate();
		// Not the default, so using new metadata would look for blocks at wrong places
		stream->set_region_size_po2(3);
		stream->set_directory(directory);
		ZN_TEST_ASSERT(save_stream_value(**stream, position, 1));
		ZN_TEST_ASSERT(stream->flush());
	}
	const PackedByteArray data = read_file(meta_path);

	Ref<VoxelStreamRegionFiles> stream;
	{
		FileOpenBlocker blocker(meta_path, true);
		stream = open_test_stream(directory);
		ZN_TEST_ASSERT(!save_stream_value(**stream, position + Vector3i(1, 0, 0), 2));

		Dictionary settings;
		settings["block_size_po2"] = 4;
		settings["region_size_po2"] = 5;
		settings["sector_size"] = 1024;
		stream->convert_files(settings);
		ZN_TEST_ASSERT(stream->get_region_size_po2() != 5);
	}
	ZN_TEST_ASSERT(read_file(meta_path) == data);

	ZN_TEST_ASSERT(save_stream_value(**stream, position + Vector3i(1, 0, 0), 2));
	ZN_TEST_ASSERT(stream->flush());
	stream = open_test_stream(directory);
	ZN_TEST_ASSERT(stream->get_region_size_po2() == 3);
	ZN_TEST_ASSERT(load_stream_value(**stream, position) == 1);
	ZN_TEST_ASSERT(load_stream_value(**stream, position + Vector3i(1, 0, 0)) == 2);
}

// Only blocks that were never saved count as missing. If a file can't be read, loading them must fail, otherwise they
// would be generated again.
void test_voxel_stream_region_files_failed_loading() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path();
	const String region_path = get_region_test_path(directory, 0);
	const String meta_path = directory.path_join("meta.vxrm");
	const Vector3i position(1, 0, 0);

	ZN_TEST_ASSERT(
			get_stream_load_result(**open_test_stream(directory), position) == VoxelStream::RESULT_BLOCK_NOT_FOUND
	);
	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		ZN_TEST_ASSERT(save_stream_value(**stream, position, 1));
		ZN_TEST_ASSERT(stream->flush());
		// Other block, other region
		ZN_TEST_ASSERT(get_stream_load_result(**stream, Vector3i()) == VoxelStream::RESULT_BLOCK_NOT_FOUND);
		ZN_TEST_ASSERT(
				get_stream_load_result(**stream, get_region_test_position(1)) == VoxelStream::RESULT_BLOCK_NOT_FOUND
		);
	}

	if (FileOpenBlocker::is_supported()) {
		for (const String &path : { region_path, meta_path }) {
			Ref<VoxelStreamRegionFiles> stream;
			{
				FileOpenBlocker blocker(path, false);
				stream = open_test_stream(directory);
				ZN_TEST_ASSERT(get_stream_load_result(**stream, position) == VoxelStream::RESULT_ERROR);
				ZN_TEST_ASSERT(!save_stream_value(**stream, position, 2));
			}
			ZN_TEST_ASSERT(load_stream_value(**stream, position) == 1);
		}
	}

	const PackedByteArray region_data = read_file(region_path);
	const PackedByteArray meta_data = read_file(meta_path);

	// Damaged headers: not a region file, unknown version, and another size of regions
	const int offsets[] = { 0, 4, 6 };
	for (const int offset : offsets) {
		PackedByteArray damaged_data = region_data;
		damaged_data.set(offset, 8);
		write_file(region_path, damaged_data);
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		ZN_TEST_ASSERT(get_stream_load_result(**stream, position) == VoxelStream::RESULT_ERROR);
		ZN_TEST_ASSERT(!save_stream_value(**stream, position, 2));
		ZN_TEST_ASSERT(read_file(region_path) == damaged_data);
	}
	// Blocks begin after the header, so there can't be any in this file
	write_file(region_path, region_data.slice(0, 100));
	ZN_TEST_ASSERT(
			get_stream_load_result(**open_test_stream(directory), position) == VoxelStream::RESULT_BLOCK_NOT_FOUND
	);
	write_file(region_path, region_data);

	const PackedByteArray damaged_meta_data = meta_data.slice(0, meta_data.size() / 2);
	write_file(meta_path, damaged_meta_data);
	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		ZN_TEST_ASSERT(get_stream_load_result(**stream, position) == VoxelStream::RESULT_ERROR);
		ZN_TEST_ASSERT(!save_stream_value(**stream, position, 2));
		ZN_TEST_ASSERT(read_file(meta_path) == damaged_meta_data);
	}
	write_file(meta_path, meta_data);
	ZN_TEST_ASSERT(load_stream_value(**open_test_stream(directory), position) == 1);
}

namespace {

// Fails to save one block, or to load it again
class UnreliableRegionStream : public VoxelStreamRegionFiles {
public:
	void load_voxel_block(VoxelQueryData &query) override {
		if (fail_second_load && query.position_in_blocks == failing_position && ++_load_count == 2) {
			query.result = RESULT_ERROR;
			return;
		}
		VoxelStreamRegionFiles::load_voxel_block(query);
	}

	void save_voxel_block(VoxelQueryData &query) override {
		if (fail_saves && query.position_in_blocks == failing_position) {
			query.result = RESULT_ERROR;
			return;
		}
		VoxelStreamRegionFiles::save_voxel_block(query);
	}

	Vector3i failing_position;
	bool fail_second_load = false;
	bool fail_saves = false;

private:
	int _load_count = 0;
};

} // namespace

// Blocks that can't be read or saved while converting must be left out, not saved as empty blocks. The others must be
// converted, and the files from before must stay as they were.
void test_voxel_stream_region_files_failed_conversion() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path().path_join("a");
	const String old_directory = directory + String("_old");
	const Vector3i damaged_position(3, 0, 0);
	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		for (int i = 0; i < 4; ++i) {
			ZN_TEST_ASSERT(save_stream_value(**stream, Vector3i(i, 0, 0), i + 1));
		}
		ZN_TEST_ASSERT(save_stream_value(**stream, get_region_test_position(1), 10));
		ZN_TEST_ASSERT(save_stream_value(**stream, get_region_test_position(2), 20));
		ZN_TEST_ASSERT(stream->flush());
	}
	// The last block of the first region, and the header of the second one
	const PackedByteArray region_data = read_file(get_region_test_path(directory, 0));
	const PackedByteArray damaged_region_data = region_data.slice(0, region_data.size() - 512);
	write_file(get_region_test_path(directory, 0), damaged_region_data);
	PackedByteArray other_region_data = read_file(get_region_test_path(directory, 1));
	other_region_data.set(0, 8);
	write_file(get_region_test_path(directory, 1), other_region_data);

	Dictionary settings;
	settings["block_size_po2"] = 4;
	settings["region_size_po2"] = 5;
	settings["sector_size"] = 1024;
	open_test_stream(directory)->convert_files(settings);

	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		ZN_TEST_ASSERT(stream->get_region_size_po2() == 5);
		for (int i = 0; i < 3; ++i) {
			ZN_TEST_ASSERT(load_stream_value(**stream, Vector3i(i, 0, 0)) == i + 1);
		}
		ZN_TEST_ASSERT(get_stream_load_result(**stream, damaged_position) == VoxelStream::RESULT_BLOCK_NOT_FOUND);
		ZN_TEST_ASSERT(
				get_stream_load_result(**stream, get_region_test_position(1)) == VoxelStream::RESULT_BLOCK_NOT_FOUND
		);
		ZN_TEST_ASSERT(load_stream_value(**stream, get_region_test_position(2)) == 20);
	}
	ZN_TEST_ASSERT(read_file(get_region_test_path(old_directory, 0)) == damaged_region_data);
	ZN_TEST_ASSERT(read_file(get_region_test_path(old_directory, 1)) == other_region_data);

	for (const bool larger_blocks : { false, true }) {
		const String directory2 = test_dir.get_path().path_join(larger_blocks ? "c" : "b");
		{
			Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory2);
			for (int i = 0; i < 3; ++i) {
				ZN_TEST_ASSERT(save_stream_value(**stream, Vector3i(i, 0, 0), i + 1));
			}
			ZN_TEST_ASSERT(stream->flush());
		}
		Ref<UnreliableRegionStream> stream;
		stream.instantiate();
		stream->set_directory(directory2);
		if (larger_blocks) {
			// The first two blocks go into the same one, which can't be loaded to add the second
			settings["block_size_po2"] = 5;
			settings["region_size_po2"] = 4;
			settings["sector_size"] = 4096;
			stream->fail_second_load = true;
			stream->convert_files(settings);
			stream->fail_second_load = false;

			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels.create(Vector3iUtil::create(32));
			VoxelStream::VoxelQueryData q{ voxels, Vector3i(), 0, VoxelStream::RESULT_ERROR };
			stream->load_voxel_block(q);
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			ZN_TEST_ASSERT(voxels.get_voxel(Vector3i(1, 2, 3), 0) == 1);
			ZN_TEST_ASSERT(voxels.get_voxel(Vector3i(17, 2, 3), 0) == 0);
			q.position_in_blocks = Vector3i(1, 0, 0);
			stream->load_voxel_block(q);
			ZN_TEST_ASSERT(q.result == VoxelStream::RESULT_BLOCK_FOUND);
			ZN_TEST_ASSERT(voxels.get_voxel(Vector3i(1, 2, 3), 0) == 3);
		} else {
			stream->failing_position = Vector3i(1, 0, 0);
			stream->fail_saves = true;
			stream->convert_files(settings);
			ZN_TEST_ASSERT(load_stream_value(**stream, Vector3i(0, 0, 0)) == 1);
			ZN_TEST_ASSERT(load_stream_value(**stream, Vector3i(1, 0, 0)) == -1);
			ZN_TEST_ASSERT(load_stream_value(**stream, Vector3i(2, 0, 0)) == 3);
		}
		Ref<VoxelStreamRegionFiles> old_stream = open_test_stream(directory2 + String("_old"));
		for (int i = 0; i < 3; ++i) {
			ZN_TEST_ASSERT(load_stream_value(**old_stream, Vector3i(i, 0, 0)) == i + 1);
		}
	}
}

namespace {

const int CONVERSION_TEST_BLOCK_SIZE_PO2 = 3;
const int CONVERSION_TEST_LOD_COUNT = 3;

struct ConversionTestBlock {
	Vector3i position;
	int lod_index;
};

// Several regions of 4 blocks across, at negative and positive positions. The first blocks are next to each other on
// both sides of the origin, so larger blocks get several of them, also from different regions.
const ConversionTestBlock CONVERSION_TEST_BLOCKS[] = {
	{ Vector3i(-1, -1, -1), 0 }, { Vector3i(-2, -1, -1), 0 }, { Vector3i(-3, -2, -4), 0 }, { Vector3i(-5, -1, -1), 0 },
	{ Vector3i(0, 0, 0), 0 },	 { Vector3i(1, 0, 0), 0 },	  { Vector3i(0, 1, 1), 0 },	   { Vector3i(3, 3, 3), 0 },
	{ Vector3i(4, 3, 3), 0 },	 { Vector3i(7, -6, 5), 0 },	  { Vector3i(0, 0, 0), 1 },	   { Vector3i(-1, 2, -5), 1 },
	{ Vector3i(5, -3, -1), 2 },	 { Vector3i(4, -3, -1), 2 },
};

bool has_conversion_test_block(const Vector3i position, const int lod_index) {
	for (const ConversionTestBlock &block : CONVERSION_TEST_BLOCKS) {
		if (block.position == position && block.lod_index == lod_index) {
			return true;
		}
	}
	return false;
}

// Not only the default depths, because these also change the default values
void set_conversion_test_depths(VoxelBuffer &voxels) {
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_TYPE, VoxelBuffer::DEPTH_16_BIT);
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_SDF, VoxelBuffer::DEPTH_8_BIT);
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_DATA5, VoxelBuffer::DEPTH_32_BIT);
	voxels.set_channel_depth(VoxelBuffer::CHANNEL_DATA6, VoxelBuffer::DEPTH_64_BIT);
}

uint64_t get_hash(uint64_t v) {
	v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9;
	v = (v ^ (v >> 27)) * 0x94d049bb133111eb;
	return v ^ (v >> 31);
}

uint64_t get_conversion_test_value(const Vector3i voxel_position, const int lod_index, const int channel_index) {
	const Vector3i block_position = voxel_position >> CONVERSION_TEST_BLOCK_SIZE_PO2;
	// Some blocks have the same value everywhere in some channels
	const bool uniform = ((block_position.x + channel_index) & 3) == 0;
	const Vector3i p = uniform ? block_position : voxel_position;
	return get_hash(
			(static_cast<uint64_t>(p.x & 0xffff) << 48) | (static_cast<uint64_t>(p.y & 0xffff) << 32) |
			(static_cast<uint64_t>(p.z & 0xffff) << 16) | (lod_index << 8) | channel_index
	);
}

// What a block must have, whatever its size is. Returns false if no block was saved in its area.
bool make_conversion_test_block(
		VoxelBuffer &voxels,
		const Vector3i position,
		const int block_size_po2,
		const int lod_index
) {
	set_conversion_test_depths(voxels);
	// After choosing the depths, so voxels that were never saved have the default values of these depths
	voxels.create(Vector3iUtil::create(1 << block_size_po2));

	const Vector3i origin = position << block_size_po2;
	const Vector3i end = origin + voxels.get_size();
	const Vector3i saved_block_size = Vector3iUtil::create(1 << CONVERSION_TEST_BLOCK_SIZE_PO2);
	bool found = false;

	for (const ConversionTestBlock &block : CONVERSION_TEST_BLOCKS) {
		const Vector3i saved_origin = block.position << CONVERSION_TEST_BLOCK_SIZE_PO2;
		const Vector3i min_position = math::max(origin, saved_origin);
		const Vector3i max_position = math::min(end, saved_origin + saved_block_size);
		if (block.lod_index != lod_index || min_position.x >= max_position.x || min_position.y >= max_position.y ||
			min_position.z >= max_position.z) {
			continue;
		}
		found = true;
		Vector3i p;
		for (p.z = min_position.z; p.z < max_position.z; ++p.z) {
			for (p.x = min_position.x; p.x < max_position.x; ++p.x) {
				for (p.y = min_position.y; p.y < max_position.y; ++p.y) {
					for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
						const unsigned int bit_count =
								VoxelBuffer::get_depth_bit_count(voxels.get_channel_depth(channel_index));
						const uint64_t mask = bit_count == 64 ? ~uint64_t(0) : (uint64_t(1) << bit_count) - 1;
						voxels.set_voxel(
								get_conversion_test_value(p, lod_index, channel_index) & mask, p - origin, channel_index
						);
					}
				}
			}
		}
		for (const Vector3i offset : { Vector3i(0, 0, 0), Vector3i(1, 5, 2), Vector3i(7, 7, 7) }) {
			const Vector3i metadata_position = saved_origin + offset - origin;
			if (voxels.is_position_valid(metadata_position)) {
				voxels.get_or_create_voxel_metadata(metadata_position)
						->set_u64(get_conversion_test_value(saved_origin + offset, lod_index, 100));
			}
		}
	}

	voxels.compress_uniform_channels();
	return found;
}

VoxelStream::ResultCode load_buffer(
		VoxelStreamRegionFiles &stream,
		VoxelBuffer &voxels,
		const Vector3i position,
		const int lod_index = 0
) {
	voxels.create(Vector3iUtil::create(1 << stream.get_block_size_po2()));
	VoxelStream::VoxelQueryData q{ voxels, position, static_cast<uint8_t>(lod_index), VoxelStream::RESULT_ERROR };
	stream.load_voxel_block(q);
	return q.result;
}

bool save_buffer(
		VoxelStreamRegionFiles &stream,
		VoxelBuffer &voxels,
		const Vector3i position,
		const int lod_index = 0
) {
	VoxelStream::VoxelQueryData q{ voxels, position, static_cast<uint8_t>(lod_index), VoxelStream::RESULT_ERROR };
	stream.save_voxel_block(q);
	return q.result == VoxelStream::RESULT_BLOCK_FOUND;
}

void save_conversion_test_blocks(const String &directory) {
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_block_size_po2(CONVERSION_TEST_BLOCK_SIZE_PO2);
	stream->set_region_size_po2(2);
	stream->set_directory(directory);
	for (const ConversionTestBlock &block : CONVERSION_TEST_BLOCKS) {
		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
		ZN_TEST_ASSERT(
				make_conversion_test_block(voxels, block.position, CONVERSION_TEST_BLOCK_SIZE_PO2, block.lod_index)
		);
		ZN_TEST_ASSERT(save_buffer(**stream, voxels, block.position, block.lod_index));
	}
	ZN_TEST_ASSERT(stream->flush());
}

// Compares every voxel in the area of all saved blocks and around it
void check_conversion_test_blocks(VoxelStreamRegionFiles &stream) {
	const int block_size_po2 = stream.get_block_size_po2();
	const Vector3i min_position = Vector3iUtil::create(-8 * 8) >> block_size_po2;
	const Vector3i max_position = Vector3iUtil::create(8 * 8 - 1) >> block_size_po2;
	unsigned int found_count = 0;

	for (int lod_index = 0; lod_index < CONVERSION_TEST_LOD_COUNT; ++lod_index) {
		Vector3i position;
		for (position.z = min_position.z; position.z <= max_position.z; ++position.z) {
			for (position.x = min_position.x; position.x <= max_position.x; ++position.x) {
				for (position.y = min_position.y; position.y <= max_position.y; ++position.y) {
					// Most small blocks are empty, and all of them would take long
					if (block_size_po2 <= CONVERSION_TEST_BLOCK_SIZE_PO2) {
						const Vector3i saved_position = position >> (CONVERSION_TEST_BLOCK_SIZE_PO2 - block_size_po2);
						if (!has_conversion_test_block(saved_position, lod_index) &&
							((position.x * 7 + position.y * 3 + position.z) & 63) != 0) {
							continue;
						}
					}
					VoxelBuffer expected_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
					const bool expected =
							make_conversion_test_block(expected_voxels, position, block_size_po2, lod_index);
					VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
					const VoxelStream::ResultCode result = load_buffer(stream, voxels, position, lod_index);
					ZN_TEST_ASSERT(
							result == (expected ? VoxelStream::RESULT_BLOCK_FOUND : VoxelStream::RESULT_BLOCK_NOT_FOUND)
					);
					if (expected) {
						voxels.compress_uniform_channels();
						ZN_TEST_ASSERT(voxels.equals(expected_voxels));
						++found_count;
					}
				}
			}
		}
	}
	ZN_TEST_ASSERT(found_count > 0);
}

// Contents of all files by their path, with an empty value for folders
void get_directory_contents(const String &directory, const String &relative_path, Dictionary &contents) {
	Ref<DirAccess> da = zylann::godot::open_directory(directory.path_join(relative_path), nullptr);
	if (da.is_null()) {
		return;
	}
	da->list_dir_begin();
	for (String name = da->get_next(); name != ""; name = da->get_next()) {
		if (name == "." || name == "..") {
			continue;
		}
		const String path = relative_path.path_join(name);
		if (da->current_is_dir()) {
			contents[path] = Variant();
			get_directory_contents(directory, path, contents);
		} else {
			contents[path] = read_file(directory.path_join(path));
		}
	}
	da->list_dir_end();
}

Dictionary get_directory_contents(const String &directory) {
	Dictionary contents;
	get_directory_contents(directory, "", contents);
	return contents;
}

Dictionary make_region_settings(
		const Variant &block_size_po2,
		const Variant &region_size_po2,
		const Variant &sector_size
) {
	Dictionary settings;
	settings["block_size_po2"] = block_size_po2;
	settings["region_size_po2"] = region_size_po2;
	settings["sector_size"] = sector_size;
	return settings;
}

bool has_region_settings(
		const VoxelStreamRegionFiles &stream,
		const int block_size_po2,
		const int region_size_po2,
		const int sector_size
) {
	return stream.get_block_size_po2() == block_size_po2 && stream.get_region_size_po2() == region_size_po2 &&
			stream.get_sector_size() == sector_size;
}

// Settings that can't work, whatever the depths of the channels are
StdVector<Dictionary> get_unsupported_region_settings() {
	StdVector<Dictionary> list;
	// Some would be valid numbers if they were cut off to 8 or 32 bits
	for (const int64_t v : { -1, 0, 7, 8, 9, 260 }) {
		list.push_back(make_region_settings(v, 2, 65535));
	}
	for (const int64_t v : { -1, 0, 8, 9, 258 }) {
		list.push_back(make_region_settings(3, v, 65535));
	}
	for (const int64_t v :
		 { int64_t(-1), int64_t(0), int64_t(1), int64_t(255), int64_t(65536), (int64_t(1) << 32) + 512 }) {
		list.push_back(make_region_settings(3, 2, v));
	}
	list.push_back(make_region_settings(3, 2, std::numeric_limits<double>::quiet_NaN()));
	list.push_back(make_region_settings(3, 2, 1e30));
	list.push_back(make_region_settings("3", 2, 512));
	list.push_back(make_region_settings(3, Variant(), 512));
	{
		Dictionary settings = make_region_settings(3, 2, 512);
		settings.erase("sector_size");
		list.push_back(settings);
	}
	// Each of them is possible, but not together: too many sectors in a block, or in a region
	list.push_back(make_region_settings(5, 2, 512));
	list.push_back(make_region_settings(4, 7, 512));
	list.push_back(make_region_settings(6, 7, 65535));
	return list;
}

// Voxels that don't compress, in all channels
void make_noise(VoxelBuffer &voxels, const int block_size_po2, const uint64_t seed) {
	voxels.create(Vector3iUtil::create(1 << block_size_po2));
	uint64_t state = seed;
	for (unsigned int channel_index = 0; channel_index < VoxelBuffer::MAX_CHANNELS; ++channel_index) {
		voxels.decompress_channel(channel_index);
		Span<uint8_t> bytes;
		ZN_TEST_ASSERT(voxels.get_channel_as_bytes(channel_index, bytes));
		for (size_t i = 0; i < bytes.size(); ++i) {
			bytes[i] = get_hash(++state);
		}
	}
}

} // namespace

// Every voxel must be the same after changing the size of blocks, regions or sectors
void test_voxel_stream_region_files_conversion() {
	struct Settings {
		int block_size_po2;
		int region_size_po2;
		int sector_size;
	};
	const StdVector<Settings> settings_list = {
		// Smaller blocks
		{ 2, 2, 512 },
		{ 1, 4, 256 },
		// Larger blocks. The last ones have voxels of several regions from before.
		{ 4, 2, 1024 },
		{ 5, 1, 4096 },
		{ 6, 1, 30000 },
		// Other regions
		{ 3, 1, 512 },
		{ 3, 4, 512 },
		// Other sectors
		{ 3, 2, 256 },
		{ 3, 2, 1000 },
		{ 3, 2, 65535 },
		// Nothing changes
		{ 3, 2, 512 },
	};
	for (const Settings &settings : settings_list) {
		zylann::testing::TestDirectory test_dir;
		ZN_TEST_ASSERT(test_dir.is_valid());
		const String directory = test_dir.get_path().path_join("a");
		save_conversion_test_blocks(directory);
		const Dictionary old_contents = get_directory_contents(directory);
		// 5 regions with LOD 0, 2 with LOD 1, 1 with LOD 2, their folders and the metadata
		ZN_TEST_ASSERT(old_contents.size() > 10);

		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		check_conversion_test_blocks(**stream);
		stream->convert_files(
				make_region_settings(settings.block_size_po2, settings.region_size_po2, settings.sector_size)
		);
		for (int i = 0; i < 2; ++i) {
			ZN_TEST_ASSERT(has_region_settings(
					**stream, settings.block_size_po2, settings.region_size_po2, settings.sector_size
			));
			check_conversion_test_blocks(**stream);
			ZN_TEST_ASSERT(stream->flush());
			// Also with what is in the files
			stream = open_test_stream(directory);
		}
		ZN_TEST_ASSERT(get_directory_contents(directory + String("_old")) == old_contents);
	}
}

// Converting again must keep all backups, and a file with the name of a backup
void test_voxel_stream_region_files_repeated_conversion() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path().path_join("a");
	save_conversion_test_blocks(directory);
	const Dictionary contents = get_directory_contents(directory);
	PackedByteArray other_data;
	other_data.push_back(42);
	write_file(directory + String("_old"), other_data);

	// The last character must not put the backup into the folder itself
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory + String("/"));
	stream->convert_files(make_region_settings(1, 3, 256));
	check_conversion_test_blocks(**stream);
	const Dictionary contents1 = get_directory_contents(directory);
	stream->convert_files(make_region_settings(3, 3, 700));
	check_conversion_test_blocks(**stream);

	ZN_TEST_ASSERT(read_file(directory + String("_old")) == other_data);
	ZN_TEST_ASSERT(get_directory_contents(directory + String("_old1")) == contents);
	ZN_TEST_ASSERT(get_directory_contents(directory + String("_old2")) == contents1);
}

// If settings are not supported, or the files from before can't be renamed, no file may change, and the stream must
// work like before
void test_voxel_stream_region_files_refused_conversion() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path().path_join("a");
	save_conversion_test_blocks(directory);
	const Dictionary contents = get_directory_contents(test_dir.get_path());

	Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
	StdVector<Dictionary> settings_list = get_unsupported_region_settings();
	// These would be possible with 8 bits per channel, but not with the depths of these blocks
	settings_list.push_back(make_region_settings(5, 2, 2048));
	for (const Dictionary &settings : settings_list) {
		stream->convert_files(settings);
		ZN_TEST_ASSERT(has_region_settings(**stream, 3, 2, 512));
		ZN_TEST_ASSERT(get_directory_contents(test_dir.get_path()) == contents);
	}
	check_conversion_test_blocks(**stream);

	// The backup would be inside of the folder itself
	stream = open_test_stream(directory.path_join("."));
	check_conversion_test_blocks(**stream);
	stream->convert_files(make_region_settings(4, 2, 1024));
	ZN_TEST_ASSERT(has_region_settings(**stream, 3, 2, 512));
	ZN_TEST_ASSERT(get_directory_contents(test_dir.get_path()) == contents);
	check_conversion_test_blocks(**stream);

	// A file that is not a region. Its position is unknown, so nothing is converted.
	const String other_path = directory.path_join("regions/lod1/r.0.0.vxr");
	write_file(other_path, PackedByteArray());
	const Dictionary other_contents = get_directory_contents(test_dir.get_path());
	stream = open_test_stream(directory);
	stream->convert_files(make_region_settings(4, 2, 1024));
	ZN_TEST_ASSERT(has_region_settings(**stream, 3, 2, 512));
	ZN_TEST_ASSERT(get_directory_contents(test_dir.get_path()) == other_contents);
	check_conversion_test_blocks(**stream);

	// Saving still works
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	set_conversion_test_depths(voxels);
	make_noise(voxels, 3, 1);
	ZN_TEST_ASSERT(save_buffer(**stream, voxels, Vector3i(20, 0, 0)));
	ZN_TEST_ASSERT(stream->flush());
	check_conversion_test_blocks(**open_test_stream(directory));
}

// Settings of a stream that has no files yet
void test_voxel_stream_region_files_unsupported_settings() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const Dictionary contents = get_directory_contents(test_dir.get_path());
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(test_dir.get_path().path_join("a"));
	ZN_TEST_ASSERT(has_region_settings(**stream, 4, 4, 512));

	for (const Dictionary &settings : get_unsupported_region_settings()) {
		stream->convert_files(settings);
		ZN_TEST_ASSERT(has_region_settings(**stream, 4, 4, 512));
	}
	for (const int v : { -1, 0, 7, 8, 9, 260 }) {
		stream->set_block_size_po2(v);
	}
	for (const int v : { -1, 0, 8, 9, 260 }) {
		stream->set_region_size_po2(v);
	}
	for (const int v : { -1, 0, 1, 255, 65536 }) {
		stream->set_sector_size(v);
	}
	ZN_TEST_ASSERT(has_region_settings(**stream, 4, 4, 512));

	for (const int v : { 1, 6 }) {
		stream->set_block_size_po2(v);
		ZN_TEST_ASSERT(stream->get_block_size_po2() == v);
	}
	for (const int v : { 1, 7 }) {
		stream->set_region_size_po2(v);
		ZN_TEST_ASSERT(stream->get_region_size_po2() == v);
	}
	for (const int v : { 256, 65535 }) {
		stream->set_sector_size(v);
		ZN_TEST_ASSERT(stream->get_sector_size() == v);
	}

	// Each setting is possible, but not together. That is known once a block is saved. Nothing may be written then.
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	make_noise(voxels, 6, 1);
	ZN_TEST_ASSERT(!save_buffer(**stream, voxels, Vector3i()));
	ZN_TEST_ASSERT(get_directory_contents(test_dir.get_path()) == contents);

	// They can still be corrected
	stream->set_region_size_po2(2);
	ZN_TEST_ASSERT(save_buffer(**stream, voxels, Vector3i()));
	VoxelBuffer loaded_voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(load_buffer(**stream, loaded_voxels, Vector3i()) == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(loaded_voxels.equals(voxels));
}

// Blocks that don't compress must fit with the smallest and largest settings, in new streams and after converting
void test_voxel_stream_region_files_limits() {
	struct Settings {
		int block_size_po2;
		int region_size_po2;
		int sector_size;
	};
	const StdVector<Settings> settings_list = {
		{ 1, 1, 256 },
		{ 1, 7, 256 },
		{ 6, 6, 65535 },
		{ 5, 7, 65535 },
		// With one byte less, a block could take more than 255 sectors
		{ 5, 1, 1549 },
	};
	for (const Settings &settings : settings_list) {
		const int region_size = 1 << settings.region_size_po2;
		const StdVector<Vector3i> positions = { Vector3i(),
												Vector3iUtil::create(region_size - 1),
												Vector3iUtil::create(-region_size) };
		StdVector<VoxelBuffer> blocks;
		for (unsigned int i = 0; i < positions.size(); ++i) {
			blocks.push_back(VoxelBuffer(VoxelBuffer::ALLOCATOR_DEFAULT));
			make_noise(blocks.back(), settings.block_size_po2, uint64_t(i) << 32);
		}
		for (const bool convert : { false, true }) {
			zylann::testing::TestDirectory test_dir;
			ZN_TEST_ASSERT(test_dir.is_valid());
			const String directory = test_dir.get_path().path_join("a");
			Ref<VoxelStreamRegionFiles> stream;
			stream.instantiate();
			stream->set_block_size_po2(settings.block_size_po2);
			stream->set_region_size_po2(convert ? 2 : settings.region_size_po2);
			stream->set_sector_size(convert ? 20000 : settings.sector_size);
			stream->set_directory(directory);
			for (unsigned int i = 0; i < positions.size(); ++i) {
				ZN_TEST_ASSERT(save_buffer(**stream, blocks[i], positions[i]));
			}
			if (convert) {
				stream->convert_files(
						make_region_settings(settings.block_size_po2, settings.region_size_po2, settings.sector_size)
				);
			}
			ZN_TEST_ASSERT(stream->flush());
			stream = open_test_stream(directory);
			ZN_TEST_ASSERT(has_region_settings(
					**stream, settings.block_size_po2, settings.region_size_po2, settings.sector_size
			));
			for (unsigned int i = 0; i < positions.size(); ++i) {
				VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
				ZN_TEST_ASSERT(load_buffer(**stream, voxels, positions[i]) == VoxelStream::RESULT_BLOCK_FOUND);
				ZN_TEST_ASSERT(voxels.equals(blocks[i]));
			}
		}
	}

	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_block_size_po2(5);
	stream->set_region_size_po2(1);
	stream->set_sector_size(1548);
	const Dictionary contents = get_directory_contents(test_dir.get_path());
	stream->set_directory(test_dir.get_path());
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	make_noise(voxels, 5, 1);
	ZN_TEST_ASSERT(!save_buffer(**stream, voxels, Vector3i()));
	ZN_TEST_ASSERT(get_directory_contents(test_dir.get_path()) == contents);
}

// Metadata can make a block larger than any number of voxels does. Such a block must be refused without changing the
// file.
void test_voxel_stream_region_files_too_large_blocks() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path().path_join("a");
	const Vector3i position(1, 2, 3);
	Ref<VoxelStreamRegionFiles> stream;
	stream.instantiate();
	stream->set_directory(directory);

	VoxelBuffer small_block(VoxelBuffer::ALLOCATOR_DEFAULT);
	make_noise(small_block, 4, 1);
	VoxelBuffer large_block(VoxelBuffer::ALLOCATOR_DEFAULT);
	make_noise(large_block, 4, 2);
	uint64_t state = 0;
	Vector3i p;
	for (p.z = 0; p.z < 16; ++p.z) {
		for (p.x = 0; p.x < 16; ++p.x) {
			for (p.y = 0; p.y < 16; ++p.y) {
				large_block.get_or_create_voxel_metadata(p)->set_u64(get_hash(++state));
			}
		}
	}
	// It fits into sectors of 512 bytes, but not of 256 bytes
	ZN_TEST_ASSERT(save_buffer(**stream, small_block, position));
	ZN_TEST_ASSERT(save_buffer(**stream, large_block, Vector3i()));
	stream->convert_files(make_region_settings(4, 3, 256));
	ZN_TEST_ASSERT(has_region_settings(**stream, 4, 3, 256));

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	ZN_TEST_ASSERT(load_buffer(**stream, voxels, position) == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(voxels.equals(small_block));
	ZN_TEST_ASSERT(load_buffer(**stream, voxels, Vector3i()) == VoxelStream::RESULT_BLOCK_NOT_FOUND);
	{
		Ref<VoxelStreamRegionFiles> old_stream = open_test_stream(directory + String("_old"));
		ZN_TEST_ASSERT(load_buffer(**old_stream, voxels, Vector3i()) == VoxelStream::RESULT_BLOCK_FOUND);
		ZN_TEST_ASSERT(voxels.equals(large_block));
	}

	ZN_TEST_ASSERT(stream->flush());
	const Dictionary contents = get_directory_contents(directory);
	// A new block, and one that is already in the file
	ZN_TEST_ASSERT(!save_buffer(**stream, large_block, Vector3i()));
	ZN_TEST_ASSERT(!save_buffer(**stream, large_block, position));
	ZN_TEST_ASSERT(stream->flush());
	ZN_TEST_ASSERT(get_directory_contents(directory) == contents);
	ZN_TEST_ASSERT(load_buffer(**stream, voxels, position) == VoxelStream::RESULT_BLOCK_FOUND);
	ZN_TEST_ASSERT(voxels.equals(small_block));
}

// Offsets in a region file have 32 bits. A block that would be after them must be refused, not written over others.
void test_region_file_full() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String path = test_dir.get_path().path_join("test.vxr");
	RegionFormat format = make_test_region_format(Vector3iUtil::create(7));
	format.sector_size = 65535;
	const Vector3i free_position(6, 6, 6);
	{
		RegionFile region;
		ZN_TEST_ASSERT(region.set_format(format));
		ZN_TEST_ASSERT(region.open(path, true) == OK);
		ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 1, 1) == OK);
		ZN_TEST_ASSERT(region.close() == OK);
	}
	// Tell that 257 more blocks of 255 sectors follow, without having them in the file. One more sector would end after
	// 4 GB.
	PackedByteArray data = read_file(path);
	const uint32_t header_size = get_test_header_size(format.region_size);
	const uint32_t block_infos_offset = header_size - 7 * 7 * 7 * 4;
	for (uint32_t i = 0; i < 257; ++i) {
		const uint32_t block_info = ((1 + i * 255) << 8) | 255;
		for (uint32_t j = 0; j < 4; ++j) {
			data.set(block_infos_offset + (i + 1) * 4 + j, (block_info >> (8 * j)) & 0xff);
		}
	}
	write_file(path, data);

	RegionFile region;
	ZN_TEST_ASSERT(region.open(path, false) == OK);
	ZN_TEST_ASSERT(!region.has_block(free_position));
	ZN_TEST_ASSERT(save_test_block(region, free_position, 1, 2) == ERR_INVALID_DATA);
	ZN_TEST_ASSERT(!region.has_block(free_position));
	ZN_TEST_ASSERT(load_test_block(region, Vector3i(), 1, 1) == OK);
	ZN_TEST_ASSERT(read_file(path) == data);
	// A block that needs no more room than before can still be replaced
	ZN_TEST_ASSERT(save_test_block(region, Vector3i(), 1, 3) == OK);
	ZN_TEST_ASSERT(load_test_block(region, Vector3i(), 1, 3) == OK);
	ZN_TEST_ASSERT(region.close() == OK);
	ZN_TEST_ASSERT(read_file(path).size() == data.size());
}

// Versions before these limits could write metadata with a sector size of 65536, which region files store as 0
void test_voxel_stream_region_files_unsupported_metadata() {
	zylann::testing::TestDirectory test_dir;
	ZN_TEST_ASSERT(test_dir.is_valid());
	const String directory = test_dir.get_path();
	{
		Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
		ZN_TEST_ASSERT(save_stream_value(**stream, Vector3i(), 1));
		ZN_TEST_ASSERT(stream->flush());
	}
	const String meta_path = directory.path_join("meta.vxrm");
	const String meta = zylann::godot::get_as_text(**FileAccess::open(meta_path, FileAccess::READ));
	const CharString new_meta = meta.replace("512", "65536").utf8();
	ZN_TEST_ASSERT(meta.contains("512"));
	{
		Ref<FileAccess> f = FileAccess::open(meta_path, FileAccess::WRITE);
		ZN_TEST_ASSERT(f.is_valid());
		zylann::godot::store_buffer(
				**f, Span<const uint8_t>(reinterpret_cast<const uint8_t *>(new_meta.get_data()), new_meta.length())
		);
	}
	const Dictionary contents = get_directory_contents(directory);
	Ref<VoxelStreamRegionFiles> stream = open_test_stream(directory);
	ZN_TEST_ASSERT(stream->get_sector_size() == 65536);
	// The region has no file yet. A new one would lose the block.
	ZN_TEST_ASSERT(!save_stream_value(**stream, get_region_test_position(1), 1));
	ZN_TEST_ASSERT(get_directory_contents(directory) == contents);
}

} // namespace zylann::voxel::tests
