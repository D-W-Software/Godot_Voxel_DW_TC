#include "voxel_path_agent.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/memory/memory.h"
#include "../../util/string/format.h"
#include "path_cost_conversion.h"
#include <cmath>
#include <utility>

namespace zylann::voxel {

namespace {

bool clamp_number(const double number, const double min_number, const double max_number, float &out_number) {
	if (std::isnan(number)) {
		ZN_PRINT_ERROR("Settings of VoxelPathAgent can't be NaN");
		return false;
	}
	out_number = static_cast<float>(math::clamp(number, min_number, max_number));
	return true;
}

inline int clamp_integer(const int64_t number, const int max_number) {
	return static_cast<int>(math::clamp<int64_t>(number, 1, max_number));
}

} // namespace

VoxelPathAgent::VoxelPathAgent() : _settings(make_shared_instance<PathSearchSettings>()) {}

void VoxelPathAgent::set_width(const double width) {
	PathSearchSettings settings = get_settings();
	if (clamp_number(width, PathAgent::MIN_SIZE, PathAgent::MAX_WIDTH, settings.agent.width)) {
		set_settings(settings);
	}
}

double VoxelPathAgent::get_width() const {
	return get_settings().agent.width;
}

void VoxelPathAgent::set_height(const double height) {
	PathSearchSettings settings = get_settings();
	if (clamp_number(height, PathAgent::MIN_SIZE, PathAgent::MAX_HEIGHT, settings.agent.height)) {
		set_settings(settings);
	}
}

double VoxelPathAgent::get_height() const {
	return get_settings().agent.height;
}

void VoxelPathAgent::set_max_step_up(const double height) {
	PathSearchSettings settings = get_settings();
	if (clamp_number(height, 0, PathAgent::MAX_STEP_UP, settings.agent.max_step_up)) {
		set_settings(settings);
	}
}

double VoxelPathAgent::get_max_step_up() const {
	return get_settings().agent.max_step_up;
}

void VoxelPathAgent::set_max_drop(const double height) {
	PathSearchSettings settings = get_settings();
	if (clamp_number(height, 0, PathAgent::MAX_DROP, settings.agent.max_drop)) {
		set_settings(settings);
	}
}

double VoxelPathAgent::get_max_drop() const {
	return get_settings().agent.max_drop;
}

void VoxelPathAgent::set_can_climb(const bool enabled) {
	PathSearchSettings settings = get_settings();
	settings.agent.can_climb = enabled;
	set_settings(settings);
}

bool VoxelPathAgent::get_can_climb() const {
	return get_settings().agent.can_climb;
}

void VoxelPathAgent::set_can_swim(const bool enabled) {
	PathSearchSettings settings = get_settings();
	settings.agent.can_swim = enabled;
	set_settings(settings);
}

bool VoxelPathAgent::get_can_swim() const {
	return get_settings().agent.can_swim;
}

void VoxelPathAgent::set_can_pass_closed(const bool enabled) {
	PathSearchSettings settings = get_settings();
	settings.agent.can_pass_closed = enabled;
	set_settings(settings);
}

bool VoxelPathAgent::get_can_pass_closed() const {
	return get_settings().agent.can_pass_closed;
}

void VoxelPathAgent::set_max_visited_cells(const int64_t count) {
	PathSearchSettings settings = get_settings();
	settings.max_visited_cells = clamp_integer(count, PathSearchSettings::MAX_VISITED_CELLS);
	set_settings(settings);
}

int VoxelPathAgent::get_max_visited_cells() const {
	return get_settings().max_visited_cells;
}

void VoxelPathAgent::set_max_distance(const int64_t distance) {
	PathSearchSettings settings = get_settings();
	settings.max_distance = clamp_integer(distance, PathSearchSettings::MAX_DISTANCE);
	set_settings(settings);
}

int VoxelPathAgent::get_max_distance() const {
	return get_settings().max_distance;
}

void VoxelPathAgent::set_max_vertical_distance(const int64_t distance) {
	PathSearchSettings settings = get_settings();
	settings.max_vertical_distance = clamp_integer(distance, PathSearchSettings::MAX_DISTANCE);
	set_settings(settings);
}

int VoxelPathAgent::get_max_vertical_distance() const {
	return get_settings().max_vertical_distance;
}

void VoxelPathAgent::set_group_cost(const int64_t group, const double cost) {
	uint32_t converted_cost;
	if (!is_valid_path_group(group) ||
		!convert_path_cost(cost, PathAgent::MIN_GROUP_COST, PathAgent::MAX_GROUP_COST, converted_cost)) {
		return;
	}
	PathSearchSettings settings = get_settings();
	settings.agent.group_costs[group] = converted_cost;
	set_settings(settings);
}

double VoxelPathAgent::get_group_cost(const int64_t group) const {
	return is_valid_path_group(group) ? path_cost_to_double(get_settings().agent.group_costs[group]) : 1.0;
}

void VoxelPathAgent::set_group_allowed(const int64_t group, const bool allowed) {
	if (!is_valid_path_group(group)) {
		return;
	}
	PathSearchSettings settings = get_settings();
	const uint32_t bit = static_cast<uint32_t>(1) << group;
	if (allowed) {
		settings.agent.refused_groups &= ~bit;
	} else {
		settings.agent.refused_groups |= bit;
	}
	set_settings(settings);
}

bool VoxelPathAgent::is_group_allowed(const int64_t group) const {
	return is_valid_path_group(group) && ((get_settings().agent.refused_groups >> group) & 1) == 0;
}

std::shared_ptr<const PathSearchSettings> VoxelPathAgent::get_shared_settings() const {
	MutexLock mlock(_mutex);
	return _settings;
}

PathSearchSettings VoxelPathAgent::get_settings() const {
	return *get_shared_settings();
}

void VoxelPathAgent::set_settings(const PathSearchSettings &settings) {
	if (*get_shared_settings() == settings) {
		return;
	}
	std::shared_ptr<const PathSearchSettings> new_settings = make_shared_instance<PathSearchSettings>(settings);
	{
		MutexLock mlock(_mutex);
		_settings = std::move(new_settings);
	}
	emit_changed();
}

// Empty if all have the default
PackedInt32Array VoxelPathAgent::_b_get_group_costs() const {
	const PathAgent agent = get_settings().agent;
	PackedInt32Array packed_costs;
	if (agent.group_costs == PathAgent().group_costs) {
		return packed_costs;
	}
	FixedArray<int32_t, PathVoxels::GROUP_COUNT> costs;
	for (unsigned int group = 0; group < costs.size(); ++group) {
		costs[group] = static_cast<int32_t>(agent.group_costs[group]);
	}
	zylann::godot::copy_to(packed_costs, to_span_const(costs));
	return packed_costs;
}

void VoxelPathAgent::_b_set_group_costs(PackedInt32Array packed_costs) {
	const Span<const int32_t> costs = to_span(packed_costs);
	PathSearchSettings settings = get_settings();
	settings.agent.group_costs = PathAgent().group_costs;
	bool is_valid = costs.size() == 0 || costs.size() == PathVoxels::GROUP_COUNT;
	for (unsigned int group = 0; is_valid && group < costs.size(); ++group) {
		const int32_t cost = costs[group];
		is_valid = cost >= static_cast<int32_t>(PathAgent::MIN_GROUP_COST) &&
				cost <= static_cast<int32_t>(PathAgent::MAX_GROUP_COST);
		settings.agent.group_costs[group] = static_cast<uint32_t>(cost);
	}
	if (!is_valid) {
		ZN_PRINT_ERROR("Group costs of VoxelPathAgent are damaged");
		settings.agent.group_costs = PathAgent().group_costs;
	}
	set_settings(settings);
}

int64_t VoxelPathAgent::_b_get_refused_groups() const {
	return get_settings().agent.refused_groups;
}

void VoxelPathAgent::_b_set_refused_groups(const int64_t groups) {
	PathSearchSettings settings = get_settings();
	settings.agent.refused_groups = static_cast<uint32_t>(groups);
	set_settings(settings);
}

void VoxelPathAgent::_bind_methods() {
	using Self = VoxelPathAgent;

	ClassDB::bind_method(D_METHOD("set_width", "width"), &Self::set_width);
	ClassDB::bind_method(D_METHOD("get_width"), &Self::get_width);

	ClassDB::bind_method(D_METHOD("set_height", "height"), &Self::set_height);
	ClassDB::bind_method(D_METHOD("get_height"), &Self::get_height);

	ClassDB::bind_method(D_METHOD("set_max_step_up", "height"), &Self::set_max_step_up);
	ClassDB::bind_method(D_METHOD("get_max_step_up"), &Self::get_max_step_up);

	ClassDB::bind_method(D_METHOD("set_max_drop", "height"), &Self::set_max_drop);
	ClassDB::bind_method(D_METHOD("get_max_drop"), &Self::get_max_drop);

	ClassDB::bind_method(D_METHOD("set_can_climb", "enabled"), &Self::set_can_climb);
	ClassDB::bind_method(D_METHOD("get_can_climb"), &Self::get_can_climb);

	ClassDB::bind_method(D_METHOD("set_can_swim", "enabled"), &Self::set_can_swim);
	ClassDB::bind_method(D_METHOD("get_can_swim"), &Self::get_can_swim);

	ClassDB::bind_method(D_METHOD("set_can_pass_closed", "enabled"), &Self::set_can_pass_closed);
	ClassDB::bind_method(D_METHOD("get_can_pass_closed"), &Self::get_can_pass_closed);

	ClassDB::bind_method(D_METHOD("set_max_visited_cells", "count"), &Self::set_max_visited_cells);
	ClassDB::bind_method(D_METHOD("get_max_visited_cells"), &Self::get_max_visited_cells);

	ClassDB::bind_method(D_METHOD("set_max_distance", "distance"), &Self::set_max_distance);
	ClassDB::bind_method(D_METHOD("get_max_distance"), &Self::get_max_distance);

	ClassDB::bind_method(D_METHOD("set_max_vertical_distance", "distance"), &Self::set_max_vertical_distance);
	ClassDB::bind_method(D_METHOD("get_max_vertical_distance"), &Self::get_max_vertical_distance);

	ClassDB::bind_method(D_METHOD("set_group_cost", "group", "cost"), &Self::set_group_cost);
	ClassDB::bind_method(D_METHOD("get_group_cost", "group"), &Self::get_group_cost);

	ClassDB::bind_method(D_METHOD("set_group_allowed", "group", "allowed"), &Self::set_group_allowed);
	ClassDB::bind_method(D_METHOD("is_group_allowed", "group"), &Self::is_group_allowed);

	ClassDB::bind_method(D_METHOD("_get_group_costs"), &Self::_b_get_group_costs);
	ClassDB::bind_method(D_METHOD("_set_group_costs", "costs"), &Self::_b_set_group_costs);

	ClassDB::bind_method(D_METHOD("_get_refused_groups"), &Self::_b_get_refused_groups);
	ClassDB::bind_method(D_METHOD("_set_refused_groups", "groups"), &Self::_b_set_refused_groups);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "width", PROPERTY_HINT_RANGE, "0.1,8,0.01"), "set_width", "get_width");
	ADD_PROPERTY(
			PropertyInfo(Variant::FLOAT, "height", PROPERTY_HINT_RANGE, "0.1,16,0.01"), "set_height", "get_height"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::FLOAT, "max_step_up", PROPERTY_HINT_RANGE, "0,8,0.01"),
			"set_max_step_up",
			"get_max_step_up"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::FLOAT, "max_drop", PROPERTY_HINT_RANGE, "0,64,0.01"), "set_max_drop", "get_max_drop"
	);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "can_climb"), "set_can_climb", "get_can_climb");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "can_swim"), "set_can_swim", "get_can_swim");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "can_pass_closed"), "set_can_pass_closed", "get_can_pass_closed");
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_visited_cells", PROPERTY_HINT_RANGE, "1,1000000"),
			"set_max_visited_cells",
			"get_max_visited_cells"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_distance", PROPERTY_HINT_RANGE, "1,256"),
			"set_max_distance",
			"get_max_distance"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_vertical_distance", PROPERTY_HINT_RANGE, "1,256"),
			"set_max_vertical_distance",
			"get_max_vertical_distance"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::PACKED_INT32_ARRAY, "_group_costs", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_STORAGE),
			"_set_group_costs",
			"_get_group_costs"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "_refused_groups", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_STORAGE),
			"_set_refused_groups",
			"_get_refused_groups"
	);
}

} // namespace zylann::voxel
