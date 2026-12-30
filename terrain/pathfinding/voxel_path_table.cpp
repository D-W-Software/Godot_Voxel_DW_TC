#include "voxel_path_table.h"
#include "../../meshers/blocky/blocky_baked_library.h"
#include "../../util/math/funcs.h"
#include "../../util/memory/memory.h"
#include "../../util/string/format.h"
#include <cmath>
#include <utility>

namespace zylann::voxel {

namespace {

constexpr unsigned int MAX_IDS = blocky::MAX_MODELS;

// In thousandths
constexpr uint32_t MIN_COST = 100;
constexpr uint32_t MAX_COST = 100000;

// Saved data starts with the version, followed by these numbers for each voxel ID that has settings, sorted by ID
constexpr int32_t DATA_VERSION = 1;
enum DataField { //
	DATA_ID,
	DATA_KIND,
	DATA_GROUP,
	DATA_COST,
	DATA_NEARBY_COST,
	DATA_FIELD_COUNT
};

bool is_valid_id(const int64_t id) {
	if (id < 0 || id >= MAX_IDS) {
		ZN_PRINT_ERROR(format("Voxel ID {} is not between 0 and {}", id, MAX_IDS - 1));
		return false;
	}
	return true;
}

// Rounds a cost to thousandths. Returns false if it is not a number between the limits.
bool convert_cost(const double cost, const uint32_t min_cost, const uint32_t max_cost, uint32_t &out_cost) {
	const double rounded_cost = std::floor(cost * PathVoxels::COST_ONE + 0.5);
	// Not true with NaN
	const bool is_valid = rounded_cost >= min_cost && rounded_cost <= max_cost;
	if (!is_valid) {
		ZN_PRINT_ERROR(
				format("Cost {} is not between {} and {}",
					   cost,
					   static_cast<double>(min_cost) / PathVoxels::COST_ONE,
					   static_cast<double>(max_cost) / PathVoxels::COST_ONE)
		);
		return false;
	}
	out_cost = static_cast<uint32_t>(rounded_cost);
	return true;
}

inline double cost_to_double(const uint32_t cost) {
	return static_cast<double>(cost) / PathVoxels::COST_ONE;
}

inline bool is_in_range(const int32_t value, const uint32_t min_value, const uint32_t max_value) {
	return value >= static_cast<int32_t>(min_value) && value <= static_cast<int32_t>(max_value);
}

void remove_defaults_at_end(StdVector<PathTableSettings::Voxel> &voxels) {
	while (voxels.size() > 0 && voxels.back() == PathTableSettings::Voxel()) {
		voxels.pop_back();
	}
}

PackedInt32Array serialize_voxels(const StdVector<PathTableSettings::Voxel> &voxels) {
	StdVector<int32_t> values;
	for (size_t id = 0; id < voxels.size(); ++id) {
		const PathTableSettings::Voxel &voxel = voxels[id];
		if (voxel == PathTableSettings::Voxel()) {
			continue;
		}
		if (values.size() == 0) {
			values.push_back(DATA_VERSION);
		}
		values.push_back(static_cast<int32_t>(id));
		values.push_back(voxel.kind);
		values.push_back(voxel.group);
		values.push_back(static_cast<int32_t>(voxel.cost));
		values.push_back(static_cast<int32_t>(voxel.nearby_cost));
	}
	PackedInt32Array packed_data;
	zylann::godot::copy_to(packed_data, to_span(values));
	return packed_data;
}

bool deserialize_voxels(Span<const int32_t> values, StdVector<PathTableSettings::Voxel> &out_voxels) {
	if (values.size() == 0) {
		return true;
	}
	if (values[0] != DATA_VERSION) {
		ZN_PRINT_ERROR(format("Data of VoxelPathTable has unknown version {}", values[0]));
		return false;
	}
	bool is_valid = (values.size() - 1) % DATA_FIELD_COUNT == 0;
	int32_t previous_id = -1;
	for (size_t i = 1; is_valid && i < values.size(); i += DATA_FIELD_COUNT) {
		const Span<const int32_t> fields = values.sub(i, DATA_FIELD_COUNT);
		const int32_t id = fields[DATA_ID];
		is_valid = id > previous_id && id < static_cast<int32_t>(MAX_IDS) &&
				is_in_range(fields[DATA_KIND], 0, PathVoxels::KIND_COUNT - 1) &&
				is_in_range(fields[DATA_GROUP], 0, PathVoxels::GROUP_COUNT - 1) &&
				is_in_range(fields[DATA_COST], MIN_COST, MAX_COST) &&
				is_in_range(fields[DATA_NEARBY_COST], 0, MAX_COST);
		if (is_valid) {
			out_voxels.resize(id + 1);
			PathTableSettings::Voxel &voxel = out_voxels[id];
			voxel.kind = static_cast<PathVoxels::Kind>(fields[DATA_KIND]);
			voxel.group = static_cast<uint8_t>(fields[DATA_GROUP]);
			voxel.cost = static_cast<uint32_t>(fields[DATA_COST]);
			voxel.nearby_cost = static_cast<uint32_t>(fields[DATA_NEARBY_COST]);
			previous_id = id;
		}
	}
	if (!is_valid) {
		ZN_PRINT_ERROR("Data of VoxelPathTable is damaged");
	}
	return is_valid;
}

} // namespace

VoxelPathTable::VoxelPathTable() : _settings(make_shared_instance<PathTableSettings>()) {}

void VoxelPathTable::set_voxel_kind(const int64_t id, const Kind kind) {
	const int kind_index = static_cast<int>(kind);
	if (!is_valid_id(id)) {
		return;
	}
	if (kind_index < 0 || kind_index >= PathVoxels::KIND_COUNT) {
		ZN_PRINT_ERROR(format("Voxel kind {} does not exist", kind_index));
		return;
	}
	PathTableSettings::Voxel voxel = get_voxel(id);
	voxel.kind = static_cast<PathVoxels::Kind>(kind_index);
	set_voxel(id, voxel);
}

VoxelPathTable::Kind VoxelPathTable::get_voxel_kind(const int64_t id) const {
	return is_valid_id(id) ? static_cast<Kind>(get_voxel(id).kind) : KIND_AUTO;
}

void VoxelPathTable::set_voxel_cost(const int64_t id, const double cost) {
	uint32_t converted_cost;
	if (!is_valid_id(id) || !convert_cost(cost, MIN_COST, MAX_COST, converted_cost)) {
		return;
	}
	PathTableSettings::Voxel voxel = get_voxel(id);
	voxel.cost = converted_cost;
	set_voxel(id, voxel);
}

double VoxelPathTable::get_voxel_cost(const int64_t id) const {
	return is_valid_id(id) ? cost_to_double(get_voxel(id).cost) : 1.0;
}

void VoxelPathTable::set_voxel_group(const int64_t id, const int64_t group) {
	if (!is_valid_id(id)) {
		return;
	}
	if (group < 0 || group >= PathVoxels::GROUP_COUNT) {
		ZN_PRINT_ERROR(format("Voxel group {} is not between 0 and {}", group, PathVoxels::GROUP_COUNT - 1));
		return;
	}
	PathTableSettings::Voxel voxel = get_voxel(id);
	voxel.group = static_cast<uint8_t>(group);
	set_voxel(id, voxel);
}

int VoxelPathTable::get_voxel_group(const int64_t id) const {
	return is_valid_id(id) ? get_voxel(id).group : 0;
}

void VoxelPathTable::set_voxel_nearby_cost(const int64_t id, const double cost) {
	uint32_t converted_cost;
	if (!is_valid_id(id) || !convert_cost(cost, 0, MAX_COST, converted_cost)) {
		return;
	}
	PathTableSettings::Voxel voxel = get_voxel(id);
	voxel.nearby_cost = converted_cost;
	set_voxel(id, voxel);
}

double VoxelPathTable::get_voxel_nearby_cost(const int64_t id) const {
	return is_valid_id(id) ? cost_to_double(get_voxel(id).nearby_cost) : 0.0;
}

void VoxelPathTable::set_collision_mask(const uint32_t mask) {
	{
		MutexLock mlock(_mutex);
		if (_settings->collision_mask == mask) {
			return;
		}
		edit_settings().collision_mask = mask;
	}
	emit_changed();
}

uint32_t VoxelPathTable::get_collision_mask() const {
	MutexLock mlock(_mutex);
	return _settings->collision_mask;
}

void VoxelPathTable::clear() {
	{
		MutexLock mlock(_mutex);
		if (_settings->voxels.size() == 0) {
			return;
		}
		edit_settings().voxels.clear();
	}
	emit_changed();
}

std::shared_ptr<const PathTableSettings> VoxelPathTable::get_shared_settings() const {
	MutexLock mlock(_mutex);
	_settings_shared = true;
	return _settings;
}

PathTableSettings::Voxel VoxelPathTable::get_voxel(const int64_t id) const {
	MutexLock mlock(_mutex);
	const StdVector<PathTableSettings::Voxel> &voxels = _settings->voxels;
	return static_cast<size_t>(id) < voxels.size() ? voxels[id] : PathTableSettings::Voxel();
}

void VoxelPathTable::set_voxel(const int64_t id, const PathTableSettings::Voxel &voxel) {
	if (get_voxel(id) == voxel) {
		return;
	}
	{
		MutexLock mlock(_mutex);
		StdVector<PathTableSettings::Voxel> &voxels = edit_settings().voxels;
		if (static_cast<size_t>(id) >= voxels.size()) {
			voxels.resize(id + 1);
		}
		voxels[id] = voxel;
		remove_defaults_at_end(voxels);
	}
	emit_changed();
}

// The mutex must be locked
PathTableSettings &VoxelPathTable::edit_settings() {
	if (_settings_shared) {
		_settings = make_shared_instance<PathTableSettings>(*_settings);
		_settings_shared = false;
	}
	return *_settings;
}

PackedInt32Array VoxelPathTable::_b_get_voxel_data() const {
	return serialize_voxels(get_shared_settings()->voxels);
}

void VoxelPathTable::_b_set_voxel_data(PackedInt32Array packed_data) {
	StdVector<PathTableSettings::Voxel> voxels;
	if (!deserialize_voxels(to_span(packed_data), voxels)) {
		voxels.clear();
	}
	remove_defaults_at_end(voxels);
	{
		MutexLock mlock(_mutex);
		if (_settings->voxels == voxels) {
			return;
		}
		edit_settings().voxels = std::move(voxels);
	}
	emit_changed();
}

void VoxelPathTable::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_voxel_kind", "id", "kind"), &VoxelPathTable::set_voxel_kind);
	ClassDB::bind_method(D_METHOD("get_voxel_kind", "id"), &VoxelPathTable::get_voxel_kind);

	ClassDB::bind_method(D_METHOD("set_voxel_cost", "id", "cost"), &VoxelPathTable::set_voxel_cost);
	ClassDB::bind_method(D_METHOD("get_voxel_cost", "id"), &VoxelPathTable::get_voxel_cost);

	ClassDB::bind_method(D_METHOD("set_voxel_group", "id", "group"), &VoxelPathTable::set_voxel_group);
	ClassDB::bind_method(D_METHOD("get_voxel_group", "id"), &VoxelPathTable::get_voxel_group);

	ClassDB::bind_method(D_METHOD("set_voxel_nearby_cost", "id", "cost"), &VoxelPathTable::set_voxel_nearby_cost);
	ClassDB::bind_method(D_METHOD("get_voxel_nearby_cost", "id"), &VoxelPathTable::get_voxel_nearby_cost);

	ClassDB::bind_method(D_METHOD("set_collision_mask", "mask"), &VoxelPathTable::set_collision_mask);
	ClassDB::bind_method(D_METHOD("get_collision_mask"), &VoxelPathTable::get_collision_mask);

	ClassDB::bind_method(D_METHOD("clear"), &VoxelPathTable::clear);

	ClassDB::bind_method(D_METHOD("_get_voxel_data"), &VoxelPathTable::_b_get_voxel_data);
	ClassDB::bind_method(D_METHOD("_set_voxel_data", "data"), &VoxelPathTable::_b_set_voxel_data);

	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS),
			"set_collision_mask",
			"get_collision_mask"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::PACKED_INT32_ARRAY, "_voxel_data", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_STORAGE),
			"_set_voxel_data",
			"_get_voxel_data"
	);

	BIND_ENUM_CONSTANT(KIND_AUTO);
	BIND_ENUM_CONSTANT(KIND_OPEN);
	BIND_ENUM_CONSTANT(KIND_SOLID);
	BIND_ENUM_CONSTANT(KIND_CLIMBABLE);
	BIND_ENUM_CONSTANT(KIND_LIQUID);
	BIND_ENUM_CONSTANT(KIND_CLOSED);
	BIND_ENUM_CONSTANT(KIND_FORBIDDEN);
}

} // namespace zylann::voxel
