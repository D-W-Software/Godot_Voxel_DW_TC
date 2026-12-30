#include "instance_data.h"
#include "../constants/voxel_constants.h"
#include "../util/io/serialization.h"
#include "../util/math/funcs.h"
#include "../util/string/format.h"

#include <limits>

namespace zylann::voxel {

namespace {
const uint32_t TRAILING_MAGIC = 0x900df00d;
enum FormatVersion {
	INSTANCE_BLOCK_FORMAT_VERSION_0 = 0,
	// Now using little-endian.
	INSTANCE_BLOCK_FORMAT_VERSION_1 = 1
};
} // namespace

const float InstanceBlockData::POSITION_RANGE_MINIMUM = 0.01f;

const float InstanceBlockData::SIMPLE_11B_V1_SCALE_RANGE_MINIMUM = 0.01f;

// TODO Unify with functions from VoxelBuffer?

inline uint8_t norm_to_u8(float x) {
	// Inverse of `u8_to_norm`. Otherwise instances would rotate a bit more every time their block is loaded and saved.
	return math::clamp(static_cast<int>(127.f * x + 127.5f), 0, 0xff);
}

inline float u8_to_norm(uint8_t v) {
	return (static_cast<real_t>(v) - 0x7f) * zylann::voxel::constants::INV_0x7f;
}

struct CompressedQuaternion4b {
	uint8_t x;
	uint8_t y;
	uint8_t z;
	uint8_t w;

	static CompressedQuaternion4b from_quaternion(Quaternionf q) {
		CompressedQuaternion4b c;
		c.x = norm_to_u8(q.x);
		c.y = norm_to_u8(q.y);
		c.z = norm_to_u8(q.z);
		c.w = norm_to_u8(q.w);
		return c;
	}

	Quaternionf to_quaternion() const {
		Quaternionf q;
		q.x = u8_to_norm(x);
		q.y = u8_to_norm(y);
		q.z = u8_to_norm(z);
		q.w = u8_to_norm(w);
		return math::normalized(q);
	}
};

inline uint16_t position_to_u16(const float position, const float norm_scale) {
	// The format has no negative positions. The condition is also false if the position is NaN.
	if (!(position > 0.f)) {
		return 0;
	}
	return static_cast<uint16_t>(math::min(norm_scale * position, 1.f) * 0xffff);
}

bool can_serialize_instance_block_data(const InstanceBlockData &src) {
	// Counts would wrap around, and the result could not be read
	ZN_ASSERT_RETURN_V_MSG(
			src.layers.size() <= std::numeric_limits<uint8_t>::max(),
			false,
			format("Can't save instances of {} items in the same block", src.layers.size())
	);
	for (const InstanceBlockData::LayerData &layer : src.layers) {
		ZN_ASSERT_RETURN_V_MSG(
				layer.instances.size() <= std::numeric_limits<uint16_t>::max(),
				false,
				format("Can't save {} instances of item {} in the same block", layer.instances.size(), layer.id)
		);
	}
	return true;
}

bool serialize_instance_block_data(const InstanceBlockData &src, StdVector<uint8_t> &dst) {
	if (!can_serialize_instance_block_data(src)) {
		return false;
	}

	const uint8_t instance_format = InstanceBlockData::FORMAT_SIMPLE_11B_V1;

	// TODO Apparently big-endian is dead
	// I chose it originally to match "network byte order",
	// but as I read comments about it there seem to be no reason to continue using it. Needs a version increment.
	zylann::MemoryWriter w(dst, zylann::ENDIANNESS_LITTLE_ENDIAN);

	ZN_ASSERT_RETURN_V(src.position_range >= 0.f, false);
	float position_range = math::max(src.position_range, InstanceBlockData::POSITION_RANGE_MINIMUM);
	// Instances can be outside of the block that spawned them. Extend the range, otherwise their position wraps around.
	// They can also be anywhere if a scene moved. Limit the range, because it affects the precision of all instances.
	const float max_position_range = position_range * InstanceBlockData::MAX_POSITION_RANGE_FACTOR;
	for (const InstanceBlockData::LayerData &layer : src.layers) {
		for (const InstanceBlockData::InstanceData &instance : layer.instances) {
			const Vector3f &origin = instance.transform.origin;
			for (const float position : { origin.x, origin.y, origin.z }) {
				if (position > position_range) {
					position_range = math::min(position, max_position_range);
				}
			}
		}
	}

	w.store_8(INSTANCE_BLOCK_FORMAT_VERSION_1);
	w.store_8(src.layers.size());
	w.store_float(position_range);

	// TODO Introduce a margin to position coordinates, stuff can spawn offset from the ground.
	// Or just compute the ranges
	const float pos_norm_scale = 1.f / position_range;

	for (size_t i = 0; i < src.layers.size(); ++i) {
		const InstanceBlockData::LayerData &layer = src.layers[i];

		ZN_ASSERT_RETURN_V(layer.scale_max >= layer.scale_min, false);

		float scale_min = layer.scale_min;
		float scale_max = layer.scale_max;
		if (scale_max - scale_min < InstanceBlockData::SIMPLE_11B_V1_SCALE_RANGE_MINIMUM) {
			scale_min = layer.scale_min;
			scale_max = scale_min + InstanceBlockData::SIMPLE_11B_V1_SCALE_RANGE_MINIMUM;
		}

		w.store_16(layer.id);
		w.store_16(layer.instances.size());
		w.store_float(scale_min);
		w.store_float(scale_max);
		w.store_8(instance_format);

		const float scale_norm_scale = 1.f / (scale_max - scale_min);

		for (size_t j = 0; j < layer.instances.size(); ++j) {
			const InstanceBlockData::InstanceData &instance = layer.instances[j];

			w.store_16(position_to_u16(instance.transform.origin.x, pos_norm_scale));
			w.store_16(position_to_u16(instance.transform.origin.y, pos_norm_scale));
			w.store_16(position_to_u16(instance.transform.origin.z, pos_norm_scale));

			const float scale = instance.transform.basis.get_scale_abs().y;
			// Rounded, so that the scale stays the same when the block is loaded and saved again
			w.store_8(math::clamp(static_cast<int>(scale_norm_scale * (scale - scale_min) * 0xff + 0.5f), 0, 0xff));

			const Quaternionf q = instance.transform.basis.get_rotation_quaternion();
			const CompressedQuaternion4b cq = CompressedQuaternion4b::from_quaternion(q);
			w.store_8(cq.x);
			w.store_8(cq.y);
			w.store_8(cq.z);
			w.store_8(cq.w);
		}
	}

	w.store_32(TRAILING_MAGIC);

	return true;
}

bool deserialize_instance_block_data(InstanceBlockData &dst, Span<const uint8_t> src, bool *out_is_damaged) {
	bool is_damaged = true;
	if (out_is_damaged == nullptr) {
		out_is_damaged = &is_damaged;
	}
	*out_is_damaged = true;

	const size_t header_size = 2 * sizeof(uint8_t) + sizeof(float);
	const size_t layer_header_size = 2 * sizeof(uint16_t) + 2 * sizeof(float) + sizeof(uint8_t);
	const size_t instance_size = 3 * sizeof(uint16_t) + 5 * sizeof(uint8_t);
	const size_t trailing_size = sizeof(uint32_t);
	// The reader does not check sizes
	ZN_ASSERT_RETURN_V(src.size() > 0, false);

	const uint8_t expected_version = INSTANCE_BLOCK_FORMAT_VERSION_1;
	const uint8_t expected_instance_format = InstanceBlockData::FORMAT_SIMPLE_11B_V1;

	zylann::MemoryReader r(src, zylann::ENDIANNESS_LITTLE_ENDIAN);

	const uint8_t version = r.get_8();
	if (version == INSTANCE_BLOCK_FORMAT_VERSION_0) {
		r.endianness = zylann::ENDIANNESS_BIG_ENDIAN;
	} else {
		*out_is_damaged = version == expected_version;
		ZN_ASSERT_RETURN_V(version == expected_version, false);
	}
	ZN_ASSERT_RETURN_V(src.size() >= header_size + trailing_size, false);

	zylann::MemoryReader trailing_reader(src.sub(src.size() - trailing_size), r.endianness);
	const bool has_trailing_magic = trailing_reader.get_32() == TRAILING_MAGIC;

	const uint8_t layers_count = r.get_8();
	dst.layers.resize(layers_count);

	dst.position_range = r.get_float();

	for (size_t i = 0; i < dst.layers.size(); ++i) {
		InstanceBlockData::LayerData &layer = dst.layers[i];

		ZN_ASSERT_RETURN_V(src.size() - r.pos >= layer_header_size + trailing_size, false);
		layer.id = r.get_16();

		const uint16_t instance_count = r.get_16();
		layer.instances.resize(instance_count);

		layer.scale_min = r.get_float();
		layer.scale_max = r.get_float();
		ZN_ASSERT_RETURN_V(layer.scale_max >= layer.scale_min, false);
		const float scale_range = layer.scale_max - layer.scale_min;

		const uint8_t instance_format = r.get_8();
		*out_is_damaged = instance_format == expected_instance_format || !has_trailing_magic;
		ZN_ASSERT_RETURN_V(instance_format == expected_instance_format, false);
		ZN_ASSERT_RETURN_V(src.size() - r.pos >= layer.instances.size() * instance_size + trailing_size, false);

		for (size_t j = 0; j < layer.instances.size(); ++j) {
			const float x = (static_cast<float>(r.get_16()) / 0xffff) * dst.position_range;
			const float y = (static_cast<float>(r.get_16()) / 0xffff) * dst.position_range;
			const float z = (static_cast<float>(r.get_16()) / 0xffff) * dst.position_range;

			const float s = (static_cast<float>(r.get_8()) / 0xff) * scale_range + layer.scale_min;

			CompressedQuaternion4b cq;
			cq.x = r.get_8();
			cq.y = r.get_8();
			cq.z = r.get_8();
			cq.w = r.get_8();
			const Quaternionf q = cq.to_quaternion();

			InstanceBlockData::InstanceData &instance = layer.instances[j];
			instance.transform = Transform3f(Basis3f(q).scaled(s), Vector3f(x, y, z));
		}
	}

	const uint32_t control_end = r.get_32();
	ZN_ASSERT_RETURN_V_MSG(
			control_end == TRAILING_MAGIC, false, format("Expected {}, found {}", TRAILING_MAGIC, control_end)
	);

	*out_is_damaged = false;
	return true;
}

} // namespace zylann::voxel
