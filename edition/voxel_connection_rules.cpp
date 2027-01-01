#include "voxel_connection_rules.h"
#include "../util/memory/memory.h"
#include "../util/string/format.h"
#include <utility>

namespace zylann::voxel {

namespace {

constexpr int64_t ID_COUNT = VoxelConnectionTable::ID_COUNT;
constexpr int64_t GROUP_COUNT = VoxelConnectionTable::GROUP_COUNT;

// Saved voxels start with the version, followed by these numbers for each ID that belongs, sorted by ID
constexpr int32_t DATA_VERSION = 1;
enum DataField { //
	DATA_ID,
	DATA_SIDES,
	DATA_GROUP,
	DATA_FIELD_COUNT
};

bool is_valid_id(const int64_t id) {
	if (id < 0 || id >= ID_COUNT) {
		ZN_PRINT_ERROR(format("Voxel ID {} is not between 0 and {}", id, ID_COUNT - 1));
		return false;
	}
	return true;
}

bool is_valid_group(const int64_t group) {
	if (group < 0 || group >= GROUP_COUNT) {
		ZN_PRINT_ERROR(format("Voxel group {} is not between 0 and {}", group, GROUP_COUNT - 1));
		return false;
	}
	return true;
}

bool make_voxel(const int64_t sides, const int64_t group, VoxelConnectionTable::Voxel &out_voxel) {
	if (sides < 0 || sides > VoxelConnectionTable::ALL_SIDES) {
		ZN_PRINT_ERROR(format("{} is not a combination of sides", sides));
		return false;
	}
	if (!is_valid_group(group)) {
		return false;
	}
	out_voxel.belongs = true;
	out_voxel.sides = static_cast<uint8_t>(sides);
	out_voxel.group = static_cast<uint8_t>(group);
	return true;
}

void remove_defaults_at_end(StdVector<VoxelConnectionTable::Voxel> &voxels) {
	while (voxels.size() > 0 && !voxels.back().belongs) {
		voxels.pop_back();
	}
}

bool deserialize_voxels(Span<const int32_t> values, StdVector<VoxelConnectionTable::Voxel> &out_voxels) {
	if (values.size() == 0) {
		return true;
	}
	if (values[0] != DATA_VERSION) {
		ZN_PRINT_ERROR(format("Data of VoxelConnectionRules has unknown version {}", values[0]));
		return false;
	}
	bool is_valid = (values.size() - 1) % DATA_FIELD_COUNT == 0;
	int32_t previous_id = -1;
	for (size_t i = 1; is_valid && i < values.size(); i += DATA_FIELD_COUNT) {
		const Span<const int32_t> fields = values.sub(i, DATA_FIELD_COUNT);
		const int32_t id = fields[DATA_ID];
		VoxelConnectionTable::Voxel voxel;
		is_valid = id > previous_id && id < ID_COUNT && make_voxel(fields[DATA_SIDES], fields[DATA_GROUP], voxel);
		if (is_valid) {
			out_voxels.resize(id + 1);
			out_voxels[id] = voxel;
			previous_id = id;
		}
	}
	if (!is_valid) {
		ZN_PRINT_ERROR("Data of VoxelConnectionRules is damaged");
	}
	return is_valid;
}

// Gets which groups connect, one number with 32 bits for each group
bool deserialize_groups(Span<const int32_t> values, FixedArray<uint32_t, GROUP_COUNT> &out_groups) {
	if (values.size() == 0) {
		return true;
	}
	bool is_valid = values.size() == out_groups.size();
	for (size_t i = 0; is_valid && i < values.size(); ++i) {
		out_groups[i] = static_cast<uint32_t>(values[i]);
		for (size_t j = 0; j < i; ++j) {
			is_valid = is_valid && ((out_groups[i] >> j) & 1) == ((out_groups[j] >> i) & 1);
		}
	}
	if (!is_valid) {
		ZN_PRINT_ERROR("Groups of VoxelConnectionRules are damaged");
	}
	return is_valid;
}

} // namespace

VoxelConnectionRules::VoxelConnectionRules() : _table(make_shared_instance<VoxelConnectionTable>()) {}

void VoxelConnectionRules::set_voxel(const int64_t id, const BitField<Side> sides, const int64_t group) {
	VoxelConnectionTable::Voxel voxel;
	if (!is_valid_id(id) || !make_voxel(static_cast<int64_t>(sides), group, voxel)) {
		return;
	}
	const int32_t id32 = static_cast<int32_t>(id);
	set_voxels(Span<const int32_t>(&id32, 1), voxel);
}

void VoxelConnectionRules::set_voxels(PackedInt32Array ids, const BitField<Side> sides, const int64_t group) {
	VoxelConnectionTable::Voxel voxel;
	if (!make_voxel(static_cast<int64_t>(sides), group, voxel)) {
		return;
	}
	const Span<const int32_t> ids_span = to_span(std::as_const(ids));
	for (const int32_t id : ids_span) {
		if (!is_valid_id(id)) {
			return;
		}
	}
	set_voxels(ids_span, voxel);
}

void VoxelConnectionRules::remove_voxel(const int64_t id) {
	if (!is_valid_id(id)) {
		return;
	}
	const int32_t id32 = static_cast<int32_t>(id);
	set_voxels(Span<const int32_t>(&id32, 1), VoxelConnectionTable::Voxel());
}

bool VoxelConnectionRules::has_voxel(const int64_t id) const {
	return is_valid_id(id) && get_voxel(id).belongs;
}

BitField<VoxelConnectionRules::Side> VoxelConnectionRules::get_voxel_sides(const int64_t id) const {
	return BitField<Side>(static_cast<int64_t>(is_valid_id(id) ? get_voxel(id).sides : uint8_t(0)));
}

int VoxelConnectionRules::get_voxel_group(const int64_t id) const {
	return is_valid_id(id) ? get_voxel(id).group : 0;
}

void VoxelConnectionRules::set_groups_connected(const int64_t group_a, const int64_t group_b, const bool connected) {
	if (!is_valid_group(group_a) || !is_valid_group(group_b)) {
		return;
	}
	if (are_groups_connected(group_a, group_b) == connected) {
		return;
	}
	{
		MutexLock mlock(_mutex);
		FixedArray<uint32_t, GROUP_COUNT> &groups = edit_table().connected_groups;
		const uint32_t bit_a = uint32_t(1) << group_a;
		const uint32_t bit_b = uint32_t(1) << group_b;
		if (connected) {
			groups[group_a] |= bit_b;
			groups[group_b] |= bit_a;
		} else {
			groups[group_a] &= ~bit_b;
			groups[group_b] &= ~bit_a;
		}
	}
	emit_changed();
}

bool VoxelConnectionRules::are_groups_connected(const int64_t group_a, const int64_t group_b) const {
	if (!is_valid_group(group_a) || !is_valid_group(group_b)) {
		return false;
	}
	MutexLock mlock(_mutex);
	return ((_table->connected_groups[group_a] >> group_b) & 1) != 0;
}

void VoxelConnectionRules::clear() {
	const VoxelConnectionTable defaults;
	{
		MutexLock mlock(_mutex);
		if (_table->voxels.size() == 0 && _table->connected_groups == defaults.connected_groups) {
			return;
		}
		edit_table() = defaults;
	}
	emit_changed();
}

std::shared_ptr<const VoxelConnectionTable> VoxelConnectionRules::get_shared_table() {
	MutexLock mlock(_mutex);
	_table_shared = true;
	return _table;
}

VoxelConnectionTable::Voxel VoxelConnectionRules::get_voxel(const int64_t id) const {
	MutexLock mlock(_mutex);
	return _table->get_voxel(id);
}

// IDs must be valid
void VoxelConnectionRules::set_voxels(Span<const int32_t> ids, const VoxelConnectionTable::Voxel &voxel) {
	{
		MutexLock mlock(_mutex);
		bool is_changed = false;
		for (const int32_t id : ids) {
			is_changed = is_changed || !(_table->get_voxel(id) == voxel);
		}
		if (!is_changed) {
			return;
		}
		StdVector<VoxelConnectionTable::Voxel> &voxels = edit_table().voxels;
		for (const int32_t id : ids) {
			if (static_cast<size_t>(id) >= voxels.size()) {
				voxels.resize(id + 1);
			}
			voxels[id] = voxel;
		}
		remove_defaults_at_end(voxels);
	}
	emit_changed();
}

// The mutex must be locked
VoxelConnectionTable &VoxelConnectionRules::edit_table() {
	if (_table_shared) {
		_table = make_shared_instance<VoxelConnectionTable>(*_table);
		_table_shared = false;
	}
	return *_table;
}

PackedInt32Array VoxelConnectionRules::_b_get_voxel_data() const {
	StdVector<int32_t> values;
	{
		MutexLock mlock(_mutex);
		const StdVector<VoxelConnectionTable::Voxel> &voxels = _table->voxels;
		if (voxels.size() > 0) {
			values.push_back(DATA_VERSION);
		}
		for (size_t id = 0; id < voxels.size(); ++id) {
			if (voxels[id].belongs) {
				values.push_back(static_cast<int32_t>(id));
				values.push_back(voxels[id].sides);
				values.push_back(voxels[id].group);
			}
		}
	}
	PackedInt32Array packed_data;
	zylann::godot::copy_to(packed_data, to_span_const(values));
	return packed_data;
}

void VoxelConnectionRules::_b_set_voxel_data(PackedInt32Array packed_data) {
	StdVector<VoxelConnectionTable::Voxel> voxels;
	if (!deserialize_voxels(to_span(std::as_const(packed_data)), voxels)) {
		voxels.clear();
	}
	{
		MutexLock mlock(_mutex);
		if (_table->voxels == voxels) {
			return;
		}
		edit_table().voxels = std::move(voxels);
	}
	emit_changed();
}

// Empty if nothing was changed, so that it is not saved then
PackedInt32Array VoxelConnectionRules::_b_get_group_data() const {
	const VoxelConnectionTable defaults;
	PackedInt32Array packed_data;
	MutexLock mlock(_mutex);
	if (_table->connected_groups == defaults.connected_groups) {
		return packed_data;
	}
	packed_data.resize(GROUP_COUNT);
	for (int i = 0; i < GROUP_COUNT; ++i) {
		packed_data.set(i, static_cast<int32_t>(_table->connected_groups[i]));
	}
	return packed_data;
}

void VoxelConnectionRules::_b_set_group_data(PackedInt32Array packed_data) {
	VoxelConnectionTable loaded;
	if (!deserialize_groups(to_span(std::as_const(packed_data)), loaded.connected_groups)) {
		loaded = VoxelConnectionTable();
	}
	{
		MutexLock mlock(_mutex);
		if (_table->connected_groups == loaded.connected_groups) {
			return;
		}
		edit_table().connected_groups = loaded.connected_groups;
	}
	emit_changed();
}

void VoxelConnectionRules::_bind_methods() {
	using Self = VoxelConnectionRules;

	ClassDB::bind_method(D_METHOD("set_voxel", "id", "sides", "group"), &Self::set_voxel, DEFVAL(SIDE_ALL), DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("set_voxels", "ids", "sides", "group"),
			static_cast<void (Self::*)(PackedInt32Array, BitField<Side>, int64_t)>(&Self::set_voxels),
			DEFVAL(SIDE_ALL),
			DEFVAL(0)
	);
	ClassDB::bind_method(D_METHOD("remove_voxel", "id"), &Self::remove_voxel);
	ClassDB::bind_method(D_METHOD("has_voxel", "id"), &Self::has_voxel);
	ClassDB::bind_method(D_METHOD("get_voxel_sides", "id"), &Self::get_voxel_sides);
	ClassDB::bind_method(D_METHOD("get_voxel_group", "id"), &Self::get_voxel_group);

	ClassDB::bind_method(
			D_METHOD("set_groups_connected", "group_a", "group_b", "connected"), &Self::set_groups_connected
	);
	ClassDB::bind_method(D_METHOD("are_groups_connected", "group_a", "group_b"), &Self::are_groups_connected);

	ClassDB::bind_method(D_METHOD("clear"), &Self::clear);

	ClassDB::bind_method(D_METHOD("_get_voxel_data"), &Self::_b_get_voxel_data);
	ClassDB::bind_method(D_METHOD("_set_voxel_data", "data"), &Self::_b_set_voxel_data);
	ClassDB::bind_method(D_METHOD("_get_group_data"), &Self::_b_get_group_data);
	ClassDB::bind_method(D_METHOD("_set_group_data", "data"), &Self::_b_set_group_data);

	ADD_PROPERTY(
			PropertyInfo(Variant::PACKED_INT32_ARRAY, "_voxel_data", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_STORAGE),
			"_set_voxel_data",
			"_get_voxel_data"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::PACKED_INT32_ARRAY, "_group_data", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_STORAGE),
			"_set_group_data",
			"_get_group_data"
	);

	BIND_BITFIELD_FLAG(SIDE_NEGATIVE_X);
	BIND_BITFIELD_FLAG(SIDE_POSITIVE_X);
	BIND_BITFIELD_FLAG(SIDE_NEGATIVE_Y);
	BIND_BITFIELD_FLAG(SIDE_POSITIVE_Y);
	BIND_BITFIELD_FLAG(SIDE_NEGATIVE_Z);
	BIND_BITFIELD_FLAG(SIDE_POSITIVE_Z);
	BIND_BITFIELD_FLAG(SIDE_ALL);
}

} // namespace zylann::voxel
