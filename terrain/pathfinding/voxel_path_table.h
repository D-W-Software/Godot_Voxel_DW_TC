#ifndef VOXEL_PATH_TABLE_H
#define VOXEL_PATH_TABLE_H

#include "../../util/godot/classes/resource.h"
#include "../../util/godot/core/class_db.h"
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/thread/mutex.h"
#include "path_voxels.h"

namespace zylann::voxel {

// Tells what each voxel ID means for agents that search a way
class VoxelPathTable : public Resource {
	GDCLASS(VoxelPathTable, Resource)
public:
	enum Kind { //
		KIND_AUTO = PathVoxels::KIND_AUTO,
		KIND_OPEN = PathVoxels::KIND_OPEN,
		KIND_SOLID = PathVoxels::KIND_SOLID,
		KIND_CLIMBABLE = PathVoxels::KIND_CLIMBABLE,
		KIND_LIQUID = PathVoxels::KIND_LIQUID,
		KIND_CLOSED = PathVoxels::KIND_CLOSED,
		KIND_FORBIDDEN = PathVoxels::KIND_FORBIDDEN
	};

	VoxelPathTable();

	// Invalid arguments print an error and change nothing. IDs have 64 bits so that large ones are not cut off.

	void set_voxel_kind(int64_t id, Kind kind);
	Kind get_voxel_kind(int64_t id) const;

	void set_voxel_cost(int64_t id, double cost);
	double get_voxel_cost(int64_t id) const;

	void set_voxel_group(int64_t id, int64_t group);
	int get_voxel_group(int64_t id) const;

	void set_voxel_nearby_cost(int64_t id, double cost);
	double get_voxel_nearby_cost(int64_t id) const;

	void set_collision_mask(uint32_t mask);
	uint32_t get_collision_mask() const;

	void clear();

	// Gets the settings as they are now. They are the same object until something is changed. Can be used by any
	// thread.
	std::shared_ptr<const PathTableSettings> get_shared_settings() const;

private:
	PathTableSettings::Voxel get_voxel(int64_t id) const;
	void set_voxel(int64_t id, const PathTableSettings::Voxel &voxel);
	PathTableSettings &edit_settings();

	PackedInt32Array _b_get_voxel_data() const;
	void _b_set_voxel_data(PackedInt32Array packed_data);

	static void _bind_methods();

	// Held for a short time only, and never while emitting signals
	BinaryMutex _mutex;
	// Never null
	std::shared_ptr<PathTableSettings> _settings;
	// If true, others may have the settings, so they are copied before they change
	mutable bool _settings_shared = false;
};

} // namespace zylann::voxel

VARIANT_ENUM_CAST(zylann::voxel::VoxelPathTable::Kind)

#endif // VOXEL_PATH_TABLE_H
