#include "test_voxel_volume.h"
#include "../../constants/voxel_constants.h"
#include "../../edition/voxel_tool.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_buffer_gd.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_format_gd.h"
#include "../../terrain/volume/voxel_volume.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/random_pcg.h"
#include "../../util/math/conv.h"
#include "../../util/testing/test_macros.h"
#include "../../util/thread/thread.h"
#include <atomic>
#include <limits>
#include <thread>

namespace zylann::voxel::tests {

namespace {

constexpr int BLOCK_SIZE = 1 << constants::DEFAULT_BLOCK_SIZE_PO2;
constexpr uint8_t TYPE_BIT = 1 << VoxelBuffer::CHANNEL_TYPE;
constexpr uint8_t COLOR_BIT = 1 << VoxelBuffer::CHANNEL_COLOR;

int rand_range(RandomPCG &rng, const int min_value, const int max_value) {
	return min_value + static_cast<int>(rng.rand(max_value - min_value + 1));
}

Vector3i rand_vector3i(RandomPCG &rng, const int min_value, const int max_value) {
	const int x = rand_range(rng, min_value, max_value);
	const int y = rand_range(rng, min_value, max_value);
	const int z = rand_range(rng, min_value, max_value);
	return Vector3i(x, y, z);
}

// Has a volume that is never in a scene tree
class VolumeHolder {
public:
	VolumeHolder() : volume(memnew(VoxelVolume)), tool(volume->get_voxel_tool()) {}
	~VolumeHolder() {
		if (volume != nullptr) {
			memdelete(volume);
		}
	}

	VoxelVolume *volume;
	Ref<VoxelTool> tool;
};

struct ModelVoxel {
	uint64_t type = 0;
	uint64_t color = 0;
	// Zero if there is none
	int metadata = 0;

	void set(const uint8_t channels, const uint64_t value) {
		if ((channels & TYPE_BIT) != 0) {
			type = value;
		}
		if ((channels & COLOR_BIT) != 0) {
			color = value;
		}
	}
	uint64_t get(const unsigned int channel) const {
		return channel == VoxelBuffer::CHANNEL_TYPE ? type : color;
	}
};

// Result of searching all voxels of a model
struct ModelContents {
	uint64_t voxel_count = 0;
	Box3i used_box;
	unsigned int used_block_count = 0;
	unsigned int metadata_count = 0;
};

// Plain array of voxels, centered on the origin
class Model {
public:
	static constexpr int EXTENT = 20;
	static constexpr int SIZE = 2 * EXTENT;

	Model() {
		_voxels.resize(SIZE * SIZE * SIZE);
	}

	static Box3i get_bounds() {
		return Box3i::from_center_extents(Vector3i(), Vector3iUtil::create(EXTENT));
	}

	ModelVoxel &at(const Vector3i pos) {
		return _voxels[Vector3iUtil::get_zxy_index(pos + Vector3iUtil::create(EXTENT), Vector3iUtil::create(SIZE))];
	}

	// Same order as in voxel buffers
	Span<const ModelVoxel> get_voxels() const {
		return to_span_const(_voxels);
	}

	ModelContents search() const {
		ModelContents contents;
		Vector3i min_pos = Vector3iUtil::create(EXTENT);
		Vector3i max_pos = Vector3iUtil::create(-EXTENT - 1);
		FixedArray<bool, 64> used_blocks;
		fill(used_blocks, false);
		unsigned int i = 0;
		for (int z = -EXTENT; z < EXTENT; ++z) {
			for (int x = -EXTENT; x < EXTENT; ++x) {
				for (int y = -EXTENT; y < EXTENT; ++y) {
					const ModelVoxel &voxel = _voxels[i];
					++i;
					const bool air = voxel.type == 0 && voxel.color == 0;
					if (air && voxel.metadata == 0) {
						continue;
					}
					contents.voxel_count += air ? 0 : 1;
					contents.metadata_count += voxel.metadata == 0 ? 0 : 1;
					const Vector3i pos(x, y, z);
					min_pos = math::min(min_pos, pos);
					max_pos = math::max(max_pos, pos);
					// There are 4 blocks on each axis, from -2 to 1
					used_blocks[((z >> 4) + 2) * 16 + ((x >> 4) + 2) * 4 + (y >> 4) + 2] = true;
				}
			}
		}
		if (max_pos.x >= min_pos.x) {
			contents.used_box = Box3i::from_min_max(min_pos, max_pos + Vector3i(1, 1, 1));
		}
		for (const bool used : used_blocks) {
			contents.used_block_count += used ? 1 : 0;
		}
		return contents;
	}

	// Box of all positions in an area for which the predicate is true
	template <typename F>
	static Box3i get_box_if(const Box3i area, F predicate) {
		Box3i box;
		area.for_each_cell_zxy([&box, &predicate](const Vector3i pos) {
			if (predicate(pos)) {
				box = merge_volume_boxes(box, Box3i(pos, Vector3i(1, 1, 1)));
			}
		});
		return box;
	}

private:
	StdVector<ModelVoxel> _voxels;
};

void check_volume(VoxelVolume &volume, const VoxelTool &tool, Model &model) {
	const ModelContents expected = model.search();
	ZN_TEST_ASSERT(volume.get_used_box() == expected.used_box);
	ZN_TEST_ASSERT(static_cast<uint64_t>(volume.get_voxel_count()) == expected.voxel_count);
	ZN_TEST_ASSERT(volume.is_empty() == (expected.voxel_count == 0));
	// Blocks without anything are removed
	ZN_TEST_ASSERT(volume.get_storage().get_block_count() == expected.used_block_count);

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
	voxels.create(Model::get_bounds().size);
	tool.copy(Model::get_bounds().position, voxels, TYPE_BIT | COLOR_BIT, true);
	voxels.decompress_channel(VoxelBuffer::CHANNEL_TYPE);
	voxels.decompress_channel(VoxelBuffer::CHANNEL_COLOR);
	Span<const uint16_t> types;
	Span<const uint8_t> colors;
	ZN_TEST_ASSERT(voxels.get_channel_data_read_only(VoxelBuffer::CHANNEL_TYPE, types));
	ZN_TEST_ASSERT(voxels.get_channel_data_read_only(VoxelBuffer::CHANNEL_COLOR, colors));
	const Span<const ModelVoxel> model_voxels = model.get_voxels();
	ZN_TEST_ASSERT(types.size() == model_voxels.size());
	ZN_TEST_ASSERT(colors.size() == model_voxels.size());
	bool same = true;
	for (unsigned int i = 0; i < model_voxels.size(); ++i) {
		const ModelVoxel &voxel = model_voxels[i];
		same = same && types[i] == voxel.type && colors[i] == voxel.color;
	}
	ZN_TEST_ASSERT(same);

	ZN_TEST_ASSERT(voxels.get_voxel_metadata().size() == expected.metadata_count);
	voxels.for_each_voxel_metadata_in_area(
			Box3i(Vector3i(), voxels.get_size()), [&voxels, &model](const Vector3i rpos, const VoxelMetadata &) {
				const int metadata = zylann::voxel::godot::get_voxel_metadata(voxels, rpos);
				ZN_TEST_ASSERT(metadata == model.at(rpos + Model::get_bounds().position).metadata);
			}
	);
}

// Does random edits on a volume and on a plain array, which must always have the same voxels
class RandomEdits {
public:
	RandomEdits(const uint64_t seed) {
		_rng.seed(seed);
	}

	void run(const unsigned int edit_count) {
		for (unsigned int i = 0; i < edit_count; ++i) {
			if (i % 20 == 19) {
				change_max_size();
			}
			do_edit();
			check_volume(*_holder.volume, **_holder.tool, _model);

			_holder.tool->set_channel(VoxelBuffer::CHANNEL_TYPE);
			const Vector3i pos = rand_pos();
			ZN_TEST_ASSERT(_holder.tool->get_voxel(pos) == _model.at(pos).type);
			ZN_TEST_ASSERT(
					_holder.tool->get_voxel_metadata(pos) ==
					(_model.at(pos).metadata == 0 ? Variant() : Variant(_model.at(pos).metadata))
			);
		}
		// Otherwise the test shows less than it should
		ZN_TEST_ASSERT(_refused_count > 0);
		ZN_TEST_ASSERT(_emptied_count > 0);
	}

private:
	Vector3i rand_pos() {
		// Often next to block borders
		Vector3i pos = rand_vector3i(_rng, -Model::EXTENT, Model::EXTENT - 1);
		for (unsigned int axis = 0; axis < 3; ++axis) {
			if (_rng.rand(3) == 0) {
				pos[axis] = BLOCK_SIZE * rand_range(_rng, -1, 1) - static_cast<int>(_rng.rand(2));
			}
		}
		return pos;
	}

	void change_max_size() {
		const Vector3i used_size = _holder.volume->get_used_box().size;
		const int min_size = math::max(math::max(used_size.x, used_size.y), math::max(used_size.z, 1));
		_holder.volume->set_max_size(rand_range(_rng, min_size, Model::SIZE));
	}

	// `added_box` has all voxels that the edit can turn into something else than air or give metadata
	// `edit_voxel` changes a voxel of the model, and is called for all positions in `area`.
	template <typename FEdit, typename FModel>
	void apply(const Box3i area, const Box3i added_box, FEdit edit, FModel edit_voxel) {
		VoxelVolume &volume = *_holder.volume;
		const bool was_empty = volume.is_empty();
		const Vector3i size = merge_volume_boxes(_model.search().used_box, added_box).size;
		const int max_size = volume.get_max_size();
		edit(**_holder.tool);
		if (size.x > max_size || size.y > max_size || size.z > max_size) {
			++_refused_count;
			return;
		}
		area.clipped(Model::get_bounds()).for_each_cell_zxy([this, &edit_voxel](const Vector3i pos) {
			edit_voxel(pos, _model.at(pos));
		});
		if (!was_empty && volume.is_empty()) {
			++_emptied_count;
		}
	}

	void do_edit() {
		VoxelTool &tool = **_holder.tool;
		const bool use_color = _rng.rand(3) == 0;
		const uint8_t tool_channel_bit = use_color ? COLOR_BIT : TYPE_BIT;
		tool.set_channel(use_color ? VoxelBuffer::CHANNEL_COLOR : VoxelBuffer::CHANNEL_TYPE);
		tool.set_value(rand_range(_rng, 0, 3));
		tool.set_eraser_value(_rng.rand(4) == 0 ? 2 : 0);
		static const VoxelTool::Mode modes[3] = { VoxelTool::MODE_ADD, VoxelTool::MODE_REMOVE, VoxelTool::MODE_SET };
		tool.set_mode(modes[_rng.rand(3)]);
		const uint64_t shape_value =
				tool.get_mode() == VoxelTool::MODE_REMOVE ? tool.get_eraser_value() : tool.get_value();
		const Vector3i pos = rand_pos();

		switch (_rng.rand(11)) {
			case 0:
			case 1:
				do_shape(
						Box3i(pos, Vector3i(1, 1, 1)),
						tool_channel_bit,
						tool.get_value(),
						[pos](VoxelTool &t) { t.set_voxel(pos, t.get_value()); },
						[pos](const Vector3i p) { return p == pos; }
				);
				break;

			case 2:
				do_shape(
						Box3i(pos, Vector3i(1, 1, 1)),
						tool_channel_bit,
						shape_value,
						[pos](VoxelTool &t) { t.do_point(pos); },
						[pos](const Vector3i p) { return p == pos; }
				);
				break;

			case 3: {
				// The corners can have any order
				const Vector3i pos2 = rand_pos();
				const Box3i box = Box3i::from_min_max(math::min(pos, pos2), math::max(pos, pos2) + Vector3i(1, 1, 1));
				do_shape(
						box,
						tool_channel_bit,
						shape_value,
						[pos, pos2](VoxelTool &t) { t.do_box(pos, pos2); },
						[box](const Vector3i p) { return box.contains(p); }
				);
			} break;

			case 4:
			case 5: {
				// Multiples of 1/8, so the calculations have no rounding errors
				const float radius = rand_range(_rng, 0, 64) / 8.f;
				const int limit = 8 * (Model::EXTENT - 9);
				const Vector3f center = to_vec3f(rand_vector3i(_rng, -limit, limit)) / 8.f;
				do_shape(
						Box3i(math::floor_to_int(center), Vector3i()).padded(9),
						tool_channel_bit,
						shape_value,
						[center, radius](VoxelTool &t) { t.do_sphere(to_vec3(center), radius); },
						[center, radius](const Vector3i p) {
							return math::distance_squared(center, to_vec3f(p)) < radius * radius;
						}
				);
			} break;

			case 6:
				do_path(tool_channel_bit, shape_value);
				break;

			case 7:
			case 8:
				do_paste();
				break;

			case 9: {
				const int metadata = rand_range(_rng, 0, 2);
				const Box3i box(pos, Vector3i(1, 1, 1));
				apply(
						box,
						metadata != 0 ? box : Box3i(),
						[pos, metadata](VoxelTool &t) {
							t.set_voxel_metadata(pos, metadata == 0 ? Variant() : Variant(metadata));
						},
						[metadata](const Vector3i, ModelVoxel &voxel) { voxel.metadata = metadata; }
				);
			} break;

			case 10:
				if (_rng.rand(4) == 0) {
					apply(
							Model::get_bounds(),
							Box3i(),
							[this](VoxelTool &) { _holder.volume->clear(); },
							[](const Vector3i, ModelVoxel &voxel) { voxel = ModelVoxel(); }
					);
				} else {
					// Erases all except metadata
					tool.set_mode(VoxelTool::MODE_REMOVE);
					tool.set_eraser_value(0);
					do_shape(
							Model::get_bounds(),
							tool_channel_bit,
							0,
							[](VoxelTool &t) {
								t.do_box(Vector3iUtil::create(-1000000), Vector3iUtil::create(1000000));
							},
							[](const Vector3i) { return true; }
					);
				}
				break;

			default:
				ZN_TEST_ASSERT(false);
				break;
		}
	}

	template <typename FEdit, typename FInside>
	void do_shape(const Box3i area, const uint8_t channel_bit, const uint64_t value, FEdit edit, FInside is_inside) {
		apply(area,
			  value != 0 ? Model::get_box_if(area, is_inside) : Box3i(),
			  edit,
			  [channel_bit, value, &is_inside](const Vector3i pos, ModelVoxel &voxel) {
				  if (is_inside(pos)) {
					  voxel.set(channel_bit, value);
				  }
			  });
	}

	void do_path(const uint8_t channel_bit, const uint64_t value) {
		StdVector<Vector3> positions;
		StdVector<float> radii;
		StdVector<ops::SdfRoundCone> shapes;
		Box3i box;
		const int limit = Model::EXTENT - 6;
		for (unsigned int i = 0; i < 2 + _rng.rand(3); ++i) {
			positions.push_back(to_vec3(rand_vector3i(_rng, -limit, limit)) + Vector3(0.3, 0.1, 0.4));
			radii.push_back(0.5f + 4.f * _rng.randf());
		}
		for (unsigned int i = 1; i < positions.size(); ++i) {
			ops::SdfRoundCone shape;
			shape.cone.a = to_vec3f(positions[i - 1]);
			shape.cone.b = to_vec3f(positions[i]);
			shape.cone.r1 = radii[i - 1];
			shape.cone.r2 = radii[i];
			shape.cone.update();
			shape.sdf_scale = 1.f;
			box = merge_volume_boxes(box, shape.get_box());
			shapes.push_back(shape);
		}
		// The size is checked with the box of the path, not with its voxels
		apply(
				Model::get_bounds(),
				value != 0 ? box : Box3i(),
				[&positions, &radii](VoxelTool &t) { t.do_path(to_span_const(positions), to_span_const(radii)); },
				[channel_bit, value, &shapes](const Vector3i pos, ModelVoxel &voxel) {
					for (const ops::SdfRoundCone &shape : shapes) {
						if (shape.is_inside(to_vec3f(pos))) {
							voxel.set(channel_bit, value);
							break;
						}
					}
				}
		);
	}

	void do_paste() {
		const VoxelTool &tool = **_holder.tool;
		const Vector3i size = rand_vector3i(_rng, 1, 20);
		const Vector3i pos = math::min(rand_pos(), Vector3iUtil::create(Model::EXTENT) - size);

		static const uint8_t masks[4] = { 0, TYPE_BIT, COLOR_BIT, TYPE_BIT | COLOR_BIT };
		const uint8_t channels_arg = masks[_rng.rand(4)];
		const uint8_t channels = channels_arg == 0 ? static_cast<uint8_t>(1 << tool.get_channel()) : channels_arg;

		const unsigned int kind = _rng.rand(3);
		const unsigned int src_mask_channel =
				_rng.rand(2) == 0 ? VoxelBuffer::CHANNEL_TYPE : VoxelBuffer::CHANNEL_COLOR;
		const uint64_t src_mask_value = _rng.rand(3);
		const unsigned int dst_mask_channel =
				_rng.rand(2) == 0 ? VoxelBuffer::CHANNEL_TYPE : VoxelBuffer::CHANNEL_COLOR;
		const uint64_t writable_value = _rng.rand(3);
		const bool two_writable_values = _rng.rand(2) == 0;

		// Often only few voxels have something
		Ref<godot::VoxelBuffer> src;
		src.instantiate();
		src->create(size.x, size.y, size.z);
		StdVector<ModelVoxel> src_voxels;
		src_voxels.resize(Vector3iUtil::get_volume_u64(size));
		const unsigned int sparsity = 1 + _rng.rand(50);
		Box3i(Vector3i(), size).for_each_cell_zxy([this, &src, &src_voxels, size, sparsity](const Vector3i rpos) {
			ModelVoxel &voxel = src_voxels[Vector3iUtil::get_zxy_index(rpos, size)];
			if (_rng.rand(sparsity) == 0) {
				voxel.type = _rng.rand(4);
				voxel.color = _rng.rand(3);
			}
			if (_rng.rand(sparsity * 10) == 0) {
				voxel.metadata = 10 + _rng.rand(5);
				src->set_voxel_metadata(rpos, voxel.metadata);
			}
			src->get_buffer().set_voxel(voxel.type, rpos, VoxelBuffer::CHANNEL_TYPE);
			src->get_buffer().set_voxel(voxel.color, rpos, VoxelBuffer::CHANNEL_COLOR);
		});

		const Box3i paste_box(pos, size);
		const auto get_src_voxel = [&src_voxels, pos, size](const Vector3i p) {
			return src_voxels[Vector3iUtil::get_zxy_index(p - pos, size)];
		};
		const auto is_pasted = [&get_src_voxel, paste_box, kind, src_mask_channel, src_mask_value](const Vector3i p) {
			return paste_box.contains(p) && (kind == 0 || get_src_voxel(p).get(src_mask_channel) != src_mask_value);
		};
		const Box3i added_box = Model::get_box_if(paste_box, [&get_src_voxel, &is_pasted, channels](const Vector3i p) {
			if (!is_pasted(p)) {
				return false;
			}
			const ModelVoxel voxel = get_src_voxel(p);
			return ((channels & TYPE_BIT) != 0 && voxel.type != 0) ||
					((channels & COLOR_BIT) != 0 && voxel.color != 0) || voxel.metadata != 0;
		});

		apply(
				paste_box,
				added_box,
				[&](VoxelTool &t) {
					if (kind == 0) {
						t.paste(pos, src, channels_arg);
					} else if (kind == 1) {
						t.paste_masked(pos, src, channels_arg, src_mask_channel, src_mask_value);
					} else {
						PackedInt32Array writable_values;
						writable_values.push_back(static_cast<int>(writable_value));
						if (two_writable_values) {
							writable_values.push_back(3);
						}
						t.paste_masked_writable_list(
								pos,
								src,
								channels_arg,
								src_mask_channel,
								src_mask_value,
								dst_mask_channel,
								writable_values
						);
					}
				},
				[&](const Vector3i p, ModelVoxel &voxel) {
					if (!is_pasted(p)) {
						return;
					}
					if (kind == 2) {
						const uint64_t prev_value = voxel.get(dst_mask_channel);
						if (prev_value != writable_value && !(two_writable_values && prev_value == 3)) {
							return;
						}
					}
					const ModelVoxel src_voxel = get_src_voxel(p);
					if ((channels & TYPE_BIT) != 0) {
						voxel.type = src_voxel.type;
					}
					if ((channels & COLOR_BIT) != 0) {
						voxel.color = src_voxel.color;
					}
					voxel.metadata = src_voxel.metadata;
				}
		);
	}

	VolumeHolder _holder;
	Model _model;
	RandomPCG _rng;
	unsigned int _refused_count = 0;
	unsigned int _emptied_count = 0;
};

// Fills a box of 20 x 20 x 20 voxels across block borders
void fill_cube(VoxelTool &tool, const uint64_t value) {
	tool.set_channel(VoxelBuffer::CHANNEL_TYPE);
	tool.set_mode(VoxelTool::MODE_ADD);
	tool.set_value(value);
	tool.do_box(Vector3iUtil::create(-10), Vector3iUtil::create(9));
}

} // namespace

void test_voxel_volume_random_edits() {
	for (uint64_t seed = 1; seed <= 3; ++seed) {
		RandomEdits edits(seed);
		edits.run(300);
	}
}

// Removing with a shape sets the eraser value, not the value of the tool
void test_voxel_volume_erase_with_shapes() {
	VolumeHolder holder;
	VoxelTool &tool = **holder.tool;
	const auto erase_all = [&holder, &tool](const uint64_t eraser_value, const unsigned int shape) {
		holder.volume->clear();
		fill_cube(tool, 5);
		ZN_TEST_ASSERT(holder.volume->get_voxel_count() == 20 * 20 * 20);
		tool.set_mode(VoxelTool::MODE_REMOVE);
		tool.set_eraser_value(eraser_value);
		if (shape == 0) {
			tool.do_box(Vector3iUtil::create(-30), Vector3iUtil::create(30));
		} else if (shape == 1) {
			tool.do_sphere(Vector3(0.5, 0, 0), 30.f);
		} else {
			FixedArray<Vector3, 2> positions;
			positions[0] = Vector3(-30, 0, 0);
			positions[1] = Vector3(30, 1, 0);
			FixedArray<float, 2> radii;
			radii[0] = 30.f;
			radii[1] = 32.f;
			tool.do_path(to_span_const(positions), to_span_const(radii));
		}
	};
	for (unsigned int shape = 0; shape < 3; ++shape) {
		erase_all(0, shape);
		ZN_TEST_ASSERT(holder.volume->is_empty());
		ZN_TEST_ASSERT(holder.volume->get_used_box() == Box3i());
		ZN_TEST_ASSERT(holder.volume->get_storage().get_block_count() == 0);

		// Another eraser value fills the shape
		holder.volume->set_max_size(VoxelVolume::MAX_MAX_SIZE);
		erase_all(7, shape);
		ZN_TEST_ASSERT(tool.get_voxel(Vector3i(9, 9, 9)) == 7);
		ZN_TEST_ASSERT(holder.volume->get_voxel_count() > 20 * 20 * 20);
	}
}

void test_voxel_volume_limit() {
	VolumeHolder holder;
	VoxelVolume &volume = *holder.volume;
	VoxelTool &tool = **holder.tool;
	ZN_TEST_ASSERT(volume.get_max_size() == VoxelVolume::DEFAULT_MAX_SIZE);
	fill_cube(tool, 1);
	const Box3i cube = volume.get_used_box();
	ZN_TEST_ASSERT(cube == Box3i(Vector3iUtil::create(-10), Vector3iUtil::create(20)));

	// Refused, the last ones because of the size that is used
	volume.set_max_size(0);
	volume.set_max_size(VoxelVolume::MAX_MAX_SIZE + 1);
	volume.set_max_size(19);
	ZN_TEST_ASSERT(volume.get_max_size() == VoxelVolume::DEFAULT_MAX_SIZE);
	volume.set_max_size(20);
	ZN_TEST_ASSERT(volume.get_max_size() == 20);

	ZN_TEST_ASSERT(tool.is_area_editable(cube));
	ZN_TEST_ASSERT(tool.is_area_editable(Box3i(Vector3i(3, 3, 3), Vector3i(1, 1, 1))));
	ZN_TEST_ASSERT(!tool.is_area_editable(cube.padded(1)));
	ZN_TEST_ASSERT(!tool.is_area_editable(Box3i()));

	const auto check_unchanged = [&volume, cube]() {
		ZN_TEST_ASSERT(volume.get_used_box() == cube);
		ZN_TEST_ASSERT(volume.get_voxel_count() == 20 * 20 * 20);
		ZN_TEST_ASSERT(volume.get_storage().get_block_count() == 8);
	};
	tool.set_value(2);
	tool.set_voxel(Vector3i(10, 0, 0), 2);
	check_unchanged();
	tool.do_point(Vector3i(0, -11, 0));
	check_unchanged();
	// A part of these would fit
	tool.do_box(Vector3i(0, 0, 5), Vector3i(0, 0, 10));
	check_unchanged();
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(0, 0, 5)) == 1);
	tool.do_sphere(Vector3(8, 0, 0), 3.f);
	check_unchanged();
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(8, 0, 0)) == 1);
	FixedArray<Vector3, 2> positions;
	positions[0] = Vector3(0, 0, 0);
	positions[1] = Vector3(12, 0, 0);
	FixedArray<float, 2> radii;
	fill(radii, 2.f);
	tool.do_path(to_span_const(positions), to_span_const(radii));
	check_unchanged();
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(0, 0, 0)) == 1);
	tool.set_voxel_metadata(Vector3i(0, 0, 10), 1);
	check_unchanged();

	Ref<godot::VoxelBuffer> src;
	src.instantiate();
	src->create(4, 4, 4);
	src->get_buffer().fill(2, VoxelBuffer::CHANNEL_TYPE);
	tool.paste(Vector3i(7, 0, 0), src, TYPE_BIT);
	check_unchanged();
	tool.paste_masked(Vector3i(7, 0, 0), src, TYPE_BIT, VoxelBuffer::CHANNEL_TYPE, 0);
	check_unchanged();
	PackedInt32Array writable_values;
	writable_values.push_back(0);
	tool.paste_masked_writable_list(
			Vector3i(7, 0, 0), src, TYPE_BIT, VoxelBuffer::CHANNEL_TYPE, 0, VoxelBuffer::CHANNEL_TYPE, writable_values
	);
	check_unchanged();
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(7, 0, 0)) == 1);

	// Only the voxels that are not air have to fit. The ones in the largest sphere touch the sides.
	src->get_buffer().fill_area(0, Vector3i(3, 0, 0), Vector3i(4, 4, 4), VoxelBuffer::CHANNEL_TYPE);
	tool.paste(Vector3i(7, 0, 0), src, TYPE_BIT);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(9, 3, 3)) == 2);
	check_unchanged();
	tool.do_sphere(Vector3(-0.5, -0.5, -0.5), 9.6f);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(9, -1, 0)) == 2);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(-10, 0, 0)) == 2);
	check_unchanged();

	// The ones that a mask leaves out don't have to fit, also if all have the same type
	src->get_buffer().clear_channel(VoxelBuffer::CHANNEL_TYPE, 3);
	src->get_buffer().fill_area(1, Vector3i(0, 0, 0), Vector3i(3, 4, 4), VoxelBuffer::CHANNEL_COLOR);
	tool.paste_masked(Vector3i(7, 0, 0), src, TYPE_BIT, VoxelBuffer::CHANNEL_COLOR, 0);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(9, 3, 3)) == 3);
	check_unchanged();
	src->get_buffer().fill(4, VoxelBuffer::CHANNEL_TYPE);
	writable_values.push_back(3);
	tool.paste_masked_writable_list(
			Vector3i(7, 0, 0), src, TYPE_BIT, VoxelBuffer::CHANNEL_COLOR, 0, VoxelBuffer::CHANNEL_TYPE, writable_values
	);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(9, 3, 3)) == 4);
	check_unchanged();

	// The place for it is free after making room on the other side
	tool.set_mode(VoxelTool::MODE_REMOVE);
	tool.do_box(Vector3i(-10, -10, -10), Vector3i(-10, 9, 9));
	ZN_TEST_ASSERT(volume.get_used_box() == Box3i(Vector3i(-9, -10, -10), Vector3i(19, 20, 20)));
	tool.set_voxel(Vector3i(10, 0, 0), 2);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(10, 0, 0)) == 2);

	ZN_TEST_ASSERT(volume.get_chunk_size() == 16);
	volume.set_chunk_size(8);
	volume.set_chunk_size(12);
	volume.set_chunk_size(0);
	ZN_TEST_ASSERT(volume.get_chunk_size() == 8);
}

void test_voxel_volume_huge_coordinates() {
	constexpr int int_min = std::numeric_limits<int>::min();
	constexpr int int_max = std::numeric_limits<int>::max();

	VolumeHolder holder;
	VoxelVolume &volume = *holder.volume;
	VoxelTool &tool = **holder.tool;
	Ref<godot::VoxelBuffer> src;
	src.instantiate();
	src->create(4, 4, 4);
	src->get_buffer().fill(2, VoxelBuffer::CHANNEL_TYPE);

	const auto fill_everything = [&tool, &src](const Vector3i pos) {
		tool.set_voxel(pos, 1);
		tool.do_point(pos);
		tool.do_box(pos, pos);
		tool.do_sphere(to_vec3(pos), 5.f);
		FixedArray<Vector3, 2> positions;
		positions[0] = to_vec3(pos);
		positions[1] = to_vec3(pos) * 0.99;
		FixedArray<float, 2> radii;
		fill(radii, 0.3f);
		tool.do_path(to_span_const(positions), to_span_const(radii));
		tool.paste(pos, src, TYPE_BIT);
		tool.paste_masked(pos, src, TYPE_BIT, VoxelBuffer::CHANNEL_TYPE, 0);
		tool.set_voxel_metadata(pos, 1);
	};

	// The first time with an empty volume, which has nothing that could make an edit too large
	for (int i = 0; i < 2; ++i) {
		const uint64_t expected_count = volume.get_voxel_count();
		const unsigned int expected_block_count = volume.get_storage().get_block_count();
		FixedArray<Vector3i, 6> far_positions;
		far_positions[0] = Vector3iUtil::create(int_max);
		far_positions[1] = Vector3iUtil::create(int_min);
		far_positions[2] = Vector3i(0, int_max, 0);
		far_positions[3] = Vector3i(0, 0, int_min);
		far_positions[4] = Vector3i(constants::MAX_VOLUME_EXTENT + 1000, 0, 0);
		far_positions[5] = Vector3i(0, int_max - 2, 0);
		for (const Vector3i pos : far_positions) {
			tool.set_mode(VoxelTool::MODE_ADD);
			tool.set_value(1);
			fill_everything(pos);
			ZN_TEST_ASSERT(static_cast<uint64_t>(volume.get_voxel_count()) == expected_count);
			ZN_TEST_ASSERT(volume.get_storage().get_block_count() == expected_block_count);
			ZN_TEST_ASSERT(tool.get_voxel(pos) == 0);
			ZN_TEST_ASSERT(tool.get_voxel_metadata(pos) == Variant());
			ZN_TEST_ASSERT(!tool.is_area_editable(Box3i(pos, Vector3i(1, 1, 1))));

			Ref<godot::VoxelBuffer> dst;
			dst.instantiate();
			dst->create(4, 4, 4);
			dst->get_buffer().fill(3, VoxelBuffer::CHANNEL_TYPE);
			tool.copy(pos, dst, TYPE_BIT, true);
			ZN_TEST_ASSERT(dst->get_buffer().get_voxel(Vector3i(0, 0, 0), VoxelBuffer::CHANNEL_TYPE) == 0);
			ZN_TEST_ASSERT(dst->get_buffer().get_voxel(Vector3i(3, 3, 3), VoxelBuffer::CHANNEL_TYPE) == 0);

			// Shapes around it are too large as well
			tool.do_box(Vector3i(), pos);
			tool.do_sphere(to_vec3(pos), 4.0e9f);
			tool.do_sphere(Vector3(), 1.0e30f);
			ZN_TEST_ASSERT(static_cast<uint64_t>(volume.get_voxel_count()) == expected_count);
			ZN_TEST_ASSERT(volume.get_storage().get_block_count() == expected_block_count);
		}
		fill_cube(tool, 1);
	}

	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float infinity = std::numeric_limits<float>::infinity();
	tool.do_sphere(Vector3(nan, 0, 0), 5.f);
	tool.do_sphere(Vector3(), nan);
	tool.do_sphere(Vector3(), infinity);
	FixedArray<Vector3, 2> path_positions;
	path_positions[0] = Vector3(0, 0, 0);
	path_positions[1] = Vector3(0, 100, 0);
	FixedArray<float, 2> path_radii;
	fill(path_radii, infinity);
	tool.do_path(to_span_const(path_positions), to_span_const(path_radii));
	ZN_TEST_ASSERT(volume.get_voxel_count() == 20 * 20 * 20);

	// Erasing has no limit, and doesn't take long
	tool.set_eraser_value(0);
	for (unsigned int shape = 0; shape < 3; ++shape) {
		fill_cube(tool, 1);
		ZN_TEST_ASSERT(volume.get_voxel_count() == 20 * 20 * 20);
		tool.set_mode(VoxelTool::MODE_REMOVE);
		if (shape == 0) {
			tool.do_box(Vector3iUtil::create(int_min), Vector3iUtil::create(int_max));
		} else if (shape == 1) {
			tool.do_sphere(Vector3(1, 2, 3), 1.0e15f);
		} else {
			fill(path_radii, 1.0e12f);
			tool.do_path(to_span_const(path_positions), to_span_const(path_radii));
		}
		ZN_TEST_ASSERT(volume.is_empty());
		ZN_TEST_ASSERT(volume.get_storage().get_block_count() == 0);
	}

	// Edits work until the end of the bounds
	const int last = constants::MAX_VOLUME_EXTENT - 1;
	tool.set_mode(VoxelTool::MODE_ADD);
	tool.set_value(1);
	tool.do_box(Vector3iUtil::create(last), Vector3iUtil::create(last - 3));
	ZN_TEST_ASSERT(volume.get_voxel_count() == 4 * 4 * 4);
	ZN_TEST_ASSERT(volume.get_used_box() == Box3i(Vector3iUtil::create(last - 3), Vector3iUtil::create(4)));
	tool.set_voxel(Vector3i(last, last, last + 1), 1);
	tool.paste(Vector3iUtil::create(last - 1), src, TYPE_BIT);
	ZN_TEST_ASSERT(volume.get_voxel_count() == 4 * 4 * 4);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3iUtil::create(last)) == 1);
	tool.do_box(Vector3iUtil::create(-last), Vector3iUtil::create(-last));
	ZN_TEST_ASSERT(volume.get_voxel_count() == 4 * 4 * 4);
	volume.clear();
	tool.do_box(Vector3iUtil::create(-last), Vector3iUtil::create(-last));
	ZN_TEST_ASSERT(volume.get_voxel_count() == 1);
	ZN_TEST_ASSERT(volume.get_used_box().position == Vector3iUtil::create(-last));
	// Pastes must be completely inside, even if there is only air outside
	volume.clear();
	src->get_buffer().fill(0, VoxelBuffer::CHANNEL_TYPE);
	src->get_buffer().set_voxel(2, Vector3i(0, 0, 0), VoxelBuffer::CHANNEL_TYPE);
	tool.paste(Vector3iUtil::create(last - 1), src, TYPE_BIT);
	ZN_TEST_ASSERT(volume.is_empty());
	ZN_TEST_ASSERT(volume.get_storage().get_block_count() == 0);
	tool.paste(Vector3iUtil::create(last - 3), src, TYPE_BIT);
	ZN_TEST_ASSERT(volume.get_voxel_count() == 1);
}

// Values that only differ in bits that the channel doesn't have are the same
void test_voxel_volume_deep_channels() {
	VolumeHolder holder;
	VoxelTool &tool = **holder.tool;
	// The type has 16 bits
	tool.set_voxel(Vector3i(1, 2, 3), 0x10000);
	ZN_TEST_ASSERT(holder.volume->is_empty());
	ZN_TEST_ASSERT(holder.volume->get_storage().get_block_count() == 0);
	tool.set_voxel(Vector3i(1, 2, 3), 0x10005);
	ZN_TEST_ASSERT(holder.volume->get_voxel_count() == 1);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(1, 2, 3)) == 5);
	tool.set_voxel(Vector3i(1, 2, 3), 0);

	Ref<godot::VoxelFormat> format;
	format.instantiate();
	format->set_channel_depth(godot::VoxelBuffer::CHANNEL_DATA6, godot::VoxelBuffer::DEPTH_32_BIT);
	holder.volume->set_format(format);
	ZN_TEST_ASSERT(tool.get_format().depths[VoxelBuffer::CHANNEL_DATA6] == VoxelBuffer::DEPTH_32_BIT);

	fill_cube(tool, 1);
	const uint64_t deep_value_1 = 123 << 20;
	const uint64_t deep_value_2 = 456 << 20;
	tool.set_channel(VoxelBuffer::CHANNEL_DATA6);
	// Changes nothing outside of the blocks that are used
	tool.set_voxel(Vector3i(100, 0, 0), deep_value_1);
	ZN_TEST_ASSERT(holder.volume->get_storage().get_block_count() == 8);
	tool.set_voxel(Vector3i(0, 0, 0), deep_value_1);
	tool.set_voxel(Vector3i(4, 4, 4), deep_value_1);
	tool.set_value(deep_value_2);
	tool.do_sphere(Vector3(0, 0, 0), 5.f);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(0, 0, 0)) == deep_value_2);
	// In the box around the sphere, but not inside
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i(4, 4, 4)) == deep_value_1);
	ZN_TEST_ASSERT(holder.volume->get_voxel_count() == 20 * 20 * 20);

	// This is air for the type, so it erases and the size has no limit
	holder.volume->set_max_size(20);
	tool.set_channel(VoxelBuffer::CHANNEL_TYPE);
	tool.set_value(0x10000);
	tool.do_box(Vector3i(9, -10, -10), Vector3i(30, 9, 9));
	ZN_TEST_ASSERT(holder.volume->get_voxel_count() == 19 * 20 * 20);
}

void test_voxel_volume_format_change() {
	VolumeHolder holder;
	fill_cube(**holder.tool, 1);
	Ref<godot::VoxelFormat> format;
	format.instantiate();
	// Same depths, so nothing has to change
	holder.volume->set_format(format);
	ZN_TEST_ASSERT(holder.volume->get_voxel_count() == 20 * 20 * 20);
	Ref<godot::VoxelFormat> format_8_bit;
	format_8_bit.instantiate();
	format_8_bit->set_channel_depth(godot::VoxelBuffer::CHANNEL_TYPE, godot::VoxelBuffer::DEPTH_8_BIT);
	holder.volume->set_format(format_8_bit);
	ZN_TEST_ASSERT(holder.volume->is_empty());
	ZN_TEST_ASSERT(holder.volume->get_storage().get_block_count() == 0);
	// The type only has 8 bits now
	holder.tool->set_voxel(Vector3i(0, 0, 0), 0x100);
	ZN_TEST_ASSERT(holder.volume->is_empty());
	fill_cube(**holder.tool, 200);
	ZN_TEST_ASSERT(holder.tool->get_voxel(Vector3i(0, 0, 0)) == 200);
	ZN_TEST_ASSERT(holder.volume->get_voxel_count() == 20 * 20 * 20);
}

// Other threads see each edit completely or not at all
void test_voxel_volume_reads_during_edits() {
	VolumeHolder holder;
	VoxelTool &tool = **holder.tool;
	const VoxelData &data = holder.volume->get_storage();
	std::atomic_bool stop(false);
	std::atomic_uint read_count(0);
	std::atomic_uint mixed_count(0);

	FixedArray<std::thread, 3> threads;
	for (std::thread &thread : threads) {
		thread = std::thread([&data, &stop, &read_count, &mixed_count]() {
			VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_DEFAULT);
			voxels.create(Vector3iUtil::create(20));
			while (!stop) {
				data.copy(Vector3iUtil::create(-10), voxels, TYPE_BIT, true);
				const uint64_t first = voxels.get_voxel(Vector3i(), VoxelBuffer::CHANNEL_TYPE);
				const bool same =
						Box3i(Vector3i(), voxels.get_size()).all_cells_match([&voxels, first](const Vector3i pos) {
							return voxels.get_voxel(pos, VoxelBuffer::CHANNEL_TYPE) == first;
						});
				if (!same) {
					++mixed_count;
				}
				VoxelSingleValue defval;
				defval.i = 0;
				if (data.get_voxel(Vector3i(3, 3, 3), VoxelBuffer::CHANNEL_TYPE, defval).i > 4) {
					++mixed_count;
				}
				++read_count;
			}
		});
	}

	unsigned int edit_count = 0;
	// Until there were many edits and many reads
	while (edit_count < 300 || read_count < 300) {
		const unsigned int value = edit_count % 4;
		if (value == 0 && edit_count % 8 == 0) {
			holder.volume->clear();
		} else {
			// Zero removes the blocks
			fill_cube(tool, value);
		}
		ZN_TEST_ASSERT(holder.volume->get_voxel_count() == (value == 0 ? 0 : 20 * 20 * 20));
		++edit_count;
	}
	stop = true;
	for (std::thread &thread : threads) {
		thread.join();
	}
	ZN_TEST_ASSERT(mixed_count == 0);
}

void test_voxel_volume_freed_before_tool() {
	VolumeHolder holder;
	VoxelTool &tool = **holder.tool;
	fill_cube(tool, 1);
	memdelete(holder.volume);
	holder.volume = nullptr;

	// Only errors
	fill_cube(tool, 2);
	tool.set_voxel(Vector3i(), 1);
	tool.do_sphere(Vector3(), 3.f);
	tool.set_voxel_metadata(Vector3i(), 1);
	ZN_TEST_ASSERT(tool.get_voxel(Vector3i()) == 0);
	ZN_TEST_ASSERT(tool.get_voxel_metadata(Vector3i()) == Variant());
	ZN_TEST_ASSERT(!tool.is_area_editable(Box3i(Vector3i(), Vector3i(1, 1, 1))));
	ZN_TEST_ASSERT(tool.raycast(Vector3(), Vector3(0, 1, 0), 10.f, 1).is_null());
}

} // namespace zylann::voxel::tests
