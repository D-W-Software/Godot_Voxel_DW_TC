#ifndef VOXEL_CONNECTION_RULES_H
#define VOXEL_CONNECTION_RULES_H

#include "../storage/connected_voxels.h"
#include "../util/godot/classes/resource.h"
#include "../util/godot/core/class_db.h"
#include "../util/godot/core/packed_arrays.h"
#include "../util/thread/mutex.h"
#include <memory>

namespace zylann::voxel {

// Fork addition: tells which voxels connect with each other, for `VoxelToolTerrain::find_connected_voxels`
class VoxelConnectionRules : public Resource {
	GDCLASS(VoxelConnectionRules, Resource)
public:
	// Same values as in `VoxelBoxMoveResult`, in the order of `VoxelConnectionTable::Voxel::sides`
	enum Side { //
		SIDE_NEGATIVE_X = 1,
		SIDE_POSITIVE_X = 2,
		SIDE_NEGATIVE_Y = 4,
		SIDE_POSITIVE_Y = 8,
		SIDE_NEGATIVE_Z = 16,
		SIDE_POSITIVE_Z = 32,
		SIDE_ALL = VoxelConnectionTable::ALL_SIDES
	};

	VoxelConnectionRules();

	// Invalid arguments print an error and change nothing. They have 64 bits so that large ones are not cut off.

	void set_voxel(int64_t id, BitField<Side> sides, int64_t group);
	void set_voxels(PackedInt32Array ids, BitField<Side> sides, int64_t group);
	void remove_voxel(int64_t id);
	bool has_voxel(int64_t id) const;
	BitField<Side> get_voxel_sides(int64_t id) const;
	int get_voxel_group(int64_t id) const;

	void set_groups_connected(int64_t group_a, int64_t group_b, bool connected);
	bool are_groups_connected(int64_t group_a, int64_t group_b) const;

	void clear();

	// Gets the rules as they are now. They are the same object until something is changed, and never change themselves.
	// Can be used by any thread.
	std::shared_ptr<const VoxelConnectionTable> get_shared_table();

private:
	VoxelConnectionTable::Voxel get_voxel(int64_t id) const;
	void set_voxels(Span<const int32_t> ids, const VoxelConnectionTable::Voxel &voxel);
	VoxelConnectionTable &edit_table();

	PackedInt32Array _b_get_voxel_data() const;
	void _b_set_voxel_data(PackedInt32Array packed_data);
	PackedInt32Array _b_get_group_data() const;
	void _b_set_group_data(PackedInt32Array packed_data);

	static void _bind_methods();

	// Held for a short time only, and never while emitting signals
	BinaryMutex _mutex;
	// Never null
	std::shared_ptr<VoxelConnectionTable> _table;
	// If true, others may have the table, so it is copied before it changes
	bool _table_shared = false;
};

} // namespace zylann::voxel

VARIANT_BITFIELD_CAST(zylann::voxel::VoxelConnectionRules::Side)

#endif // VOXEL_CONNECTION_RULES_H
