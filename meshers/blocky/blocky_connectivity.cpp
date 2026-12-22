#include "blocky_connectivity.h"
#include "../../util/containers/std_vector.h"
#include "../../util/errors.h"
#include "../../util/io/log.h"

namespace zylann::voxel::blocky {

uint16_t get_connectivity_from_faces(const uint8_t faces_mask) {
	uint16_t mask = 0;
	for (unsigned int a = 0; a < CONNECTIVITY_FACE_COUNT; ++a) {
		if ((faces_mask & (1 << a)) == 0) {
			continue;
		}
		for (unsigned int b = a + 1; b < CONNECTIVITY_FACE_COUNT; ++b) {
			if ((faces_mask & (1 << b)) != 0) {
				mask |= (1 << get_connectivity_pair_bit_index(a, b));
			}
		}
	}
	return mask;
}

void generate_connectivity_opacity(BakedLibrary &library) {
	library.connectivity_opaque.resize(library.models.size());
	for (unsigned int i = 0; i < library.models.size(); ++i) {
		library.connectivity_opaque[i] = is_model_opaque_for_connectivity(library, i) ? 1 : 0;
	}
}

namespace {

struct ConnectivityCache {
	// One bitmask per column of the block along Y (bit Y set if the voxel is open)
	StdVector<uint32_t> open_columns;
	StdVector<uint32_t> visited_columns;
	// Fill stack: column index and seed bits
	StdVector<uint32_t> stack_columns;
	StdVector<uint32_t> stack_seeds;
};

ConnectivityCache &get_tls_connectivity_cache() {
	static thread_local ConnectivityCache tls_cache;
	return tls_cache;
}

// Columns are 32-bit masks
static constexpr int MAX_COLUMN_HEIGHT = 32;

template <typename Type_T>
uint16_t compute_connectivity_t(
		const Span<const Type_T> type_buffer,
		const Vector3i padded_size,
		const unsigned int padding,
		const BakedLibrary &library
) {
	const Vector3i min = Vector3iUtil::create(padding);
	const Vector3i size = padded_size - Vector3iUtil::create(2 * padding);

	if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
		return CONNECTIVITY_ALL;
	}
	ZN_ASSERT_RETURN_V(type_buffer.size() >= Vector3iUtil::get_volume_u64(padded_size), CONNECTIVITY_ALL);
	if (size.y > MAX_COLUMN_HEIGHT) {
		// Valid input (e.g. meshing a tall buffer from a script), but not supported here
		return CONNECTIVITY_ALL;
	}

	ConnectivityCache &cache = get_tls_connectivity_cache();
	const unsigned int column_count = size.x * size.z;
	cache.open_columns.resize(column_count);
	cache.visited_columns.resize(column_count);
	uint32_t *open_columns = cache.open_columns.data();
	uint32_t *visited_columns = cache.visited_columns.data();

	// Lookup table: 1 if a model ID is open. Copied locally for 8-bit IDs so no bounds check is needed.
	const uint8_t *opaque = library.connectivity_opaque.data();
	const uint32_t opaque_count = library.connectivity_opaque.size();
	uint32_t open_lut_8[256];
	if constexpr (sizeof(Type_T) == 1) {
		for (unsigned int id = 0; id < 256; ++id) {
			open_lut_8[id] = (id < opaque_count && opaque[id] != 0) ? 0 : 1;
		}
	}

	const uint32_t full_column = size.y == 32 ? 0xffffffff : ((uint32_t(1) << size.y) - 1);
	const uint32_t top_bit = uint32_t(1) << (size.y - 1);

	// Classify inner voxels. The type buffer is in ZXY order (Y is the innermost axis), so each column of the block
	// is contiguous. Columns are indexed by `x + z * size.x`.
	uint32_t any_open = 0;
	uint32_t all_open = full_column;
	{
		const Type_T *type_data = type_buffer.data();
		const int size_y = size.y;
		for (int z = 0; z < size.z; ++z) {
			for (int x = 0; x < size.x; ++x) {
				const Type_T *src =
						type_data + Vector3iUtil::get_zxy_index(Vector3i(min.x + x, min.y, min.z + z), padded_size);
				uint32_t column = 0;
				if constexpr (sizeof(Type_T) == 1) {
					for (int y = 0; y < size_y; ++y) {
						column |= open_lut_8[src[y]] << y;
					}
				} else {
					for (int y = 0; y < size_y; ++y) {
						const uint32_t id = src[y];
						const uint32_t open = (id < opaque_count && opaque[id] != 0) ? 0 : 1;
						column |= open << y;
					}
				}
				open_columns[x + z * size.x] = column;
				visited_columns[x + z * size.x] = 0;
				any_open |= column;
				all_open &= column;
			}
		}
	}

	if (any_open == 0) {
		return CONNECTIVITY_NONE;
	}
	if (all_open == full_column) {
		return CONNECTIVITY_ALL;
	}

	StdVector<uint32_t> &stack_columns = cache.stack_columns;
	StdVector<uint32_t> &stack_seeds = cache.stack_seeds;
	stack_columns.clear();
	stack_seeds.clear();

	uint16_t connectivity = CONNECTIVITY_NONE;

	for (unsigned int seed_column = 0; seed_column < column_count; ++seed_column) {
		while (true) {
			const uint32_t unvisited = open_columns[seed_column] & ~visited_columns[seed_column];
			if (unvisited == 0) {
				break;
			}

			// Flood fill the region of open voxels containing the lowest unvisited open voxel of this column, one
			// column at a time, and gather the faces it touches
			uint8_t faces = 0;
			stack_columns.push_back(seed_column);
			stack_seeds.push_back(unvisited & (~unvisited + 1));

			while (stack_columns.size() > 0) {
				const uint32_t ci = stack_columns.back();
				uint32_t run = stack_seeds.back();
				stack_columns.pop_back();
				stack_seeds.pop_back();

				const uint32_t available = open_columns[ci] & ~visited_columns[ci];
				run &= available;
				if (run == 0) {
					continue;
				}
				// Grow the seeds along Y into the runs of open voxels that contain them
				while (true) {
					const uint32_t grown = (run | (run << 1) | (run >> 1)) & available;
					if (grown == run) {
						break;
					}
					run = grown;
				}
				visited_columns[ci] |= run;

				if (run & 1) {
					faces |= (1 << CONNECTIVITY_FACE_NEGATIVE_Y);
				}
				if (run & top_bit) {
					faces |= (1 << CONNECTIVITY_FACE_POSITIVE_Y);
				}

				const int x = ci % size.x;
				const int z = ci / size.x;

				if (x == 0) {
					faces |= (1 << CONNECTIVITY_FACE_NEGATIVE_X);
				} else if ((run & open_columns[ci - 1] & ~visited_columns[ci - 1]) != 0) {
					stack_columns.push_back(ci - 1);
					stack_seeds.push_back(run);
				}
				if (x == size.x - 1) {
					faces |= (1 << CONNECTIVITY_FACE_POSITIVE_X);
				} else if ((run & open_columns[ci + 1] & ~visited_columns[ci + 1]) != 0) {
					stack_columns.push_back(ci + 1);
					stack_seeds.push_back(run);
				}
				if (z == 0) {
					faces |= (1 << CONNECTIVITY_FACE_NEGATIVE_Z);
				} else if ((run & open_columns[ci - size.x] & ~visited_columns[ci - size.x]) != 0) {
					stack_columns.push_back(ci - size.x);
					stack_seeds.push_back(run);
				}
				if (z == size.z - 1) {
					faces |= (1 << CONNECTIVITY_FACE_POSITIVE_Z);
				} else if ((run & open_columns[ci + size.x] & ~visited_columns[ci + size.x]) != 0) {
					stack_columns.push_back(ci + size.x);
					stack_seeds.push_back(run);
				}
			}

			connectivity |= get_connectivity_from_faces(faces);
			if (connectivity == CONNECTIVITY_ALL) {
				return connectivity;
			}
		}
	}

	return connectivity;
}

} // namespace

uint16_t compute_connectivity(
		const Span<const uint8_t> type_buffer_raw,
		const VoxelBuffer::Depth depth,
		const Vector3i padded_size,
		const unsigned int padding,
		const BakedLibrary &library
) {
	switch (depth) {
		case VoxelBuffer::DEPTH_8_BIT:
			return compute_connectivity_t(type_buffer_raw, padded_size, padding, library);

		case VoxelBuffer::DEPTH_16_BIT:
			return compute_connectivity_t(
					type_buffer_raw.reinterpret_cast_to<const uint16_t>(), padded_size, padding, library
			);

		default:
			ZN_PRINT_ERROR("Unsupported voxel depth");
			return CONNECTIVITY_ALL;
	}
}

} // namespace zylann::voxel::blocky
