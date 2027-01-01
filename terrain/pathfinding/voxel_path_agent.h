#ifndef VOXEL_PATH_AGENT_H
#define VOXEL_PATH_AGENT_H

#include "../../util/godot/classes/resource.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/thread/mutex.h"
#include "path_search.h"
#include <cstdint>
#include <memory>

namespace zylann::voxel {

// Size and abilities of something that searches a way, and how far it searches
class VoxelPathAgent : public Resource {
	GDCLASS(VoxelPathAgent, Resource)
public:
	VoxelPathAgent();

	// Numbers out of range are clamped. NaN prints an error and changes nothing.

	void set_width(double width);
	double get_width() const;

	void set_height(double height);
	double get_height() const;

	void set_max_step_up(double height);
	double get_max_step_up() const;

	void set_max_drop(double height);
	double get_max_drop() const;

	void set_can_climb(bool enabled);
	bool get_can_climb() const;

	void set_can_swim(bool enabled);
	bool get_can_swim() const;

	void set_can_pass_closed(bool enabled);
	bool get_can_pass_closed() const;

	void set_max_visited_cells(int64_t count);
	int get_max_visited_cells() const;

	void set_max_distance(int64_t distance);
	int get_max_distance() const;

	void set_max_vertical_distance(int64_t distance);
	int get_max_vertical_distance() const;

	// Invalid arguments print an error and change nothing

	void set_group_cost(int64_t group, double cost);
	double get_group_cost(int64_t group) const;

	void set_group_allowed(int64_t group, bool allowed);
	bool is_group_allowed(int64_t group) const;

	// Gets the settings as they are now. They are the same object until something is changed. Can be used by any
	// thread.
	std::shared_ptr<const PathSearchSettings> get_shared_settings() const;

private:
	PathSearchSettings get_settings() const;
	void set_settings(const PathSearchSettings &settings);

	PackedInt32Array _b_get_group_costs() const;
	void _b_set_group_costs(PackedInt32Array packed_costs);

	int64_t _b_get_refused_groups() const;
	void _b_set_refused_groups(int64_t groups);

	static void _bind_methods();

	// Held for a short time only, and never while emitting signals
	BinaryMutex _mutex;
	// Never null. Others may have it, so it is replaced instead of changed.
	std::shared_ptr<const PathSearchSettings> _settings;
};

} // namespace zylann::voxel

#endif // VOXEL_PATH_AGENT_H
