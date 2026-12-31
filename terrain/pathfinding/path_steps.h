#ifndef VOXEL_PATH_STEPS_H
#define VOXEL_PATH_STEPS_H

#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_vector.h"
#include "../../util/math/box3i.h"
#include "path_voxel_reader.h"
#include "path_voxels.h"
#include <cstdint>
#include <memory>

namespace zylann::voxel {

// Something with the shape of a box that walks through voxels. Lengths are in voxels.
// Values out of range are clamped where they are used.
struct PathAgent {
	static constexpr float MIN_SIZE = 0.1f;
	static constexpr float MAX_WIDTH = 8;
	static constexpr float MAX_HEIGHT = 16;
	static constexpr float MAX_STEP_UP = 8;
	static constexpr float MAX_DROP = 64;
	// Costs of groups, in thousandths like in `PathVoxels`
	static constexpr uint32_t MIN_GROUP_COST = 100;
	static constexpr uint32_t MAX_GROUP_COST = 100000;

	float width = 0.6f;
	float height = 1.8f;
	float max_step_up = 0.5f;
	float max_drop = 3;
	bool can_climb = false;
	bool can_swim = false;
	bool can_pass_closed = false;
	// Bits of groups the agent neither touches nor walks on. Voxels without settings are in group 0, also air.
	uint32_t refused_groups = 0;
	// Multiplied with the costs of the voxels of each group
	FixedArray<uint32_t, PathVoxels::GROUP_COUNT> group_costs;

	PathAgent() {
		fill(group_costs, PathVoxels::COST_ONE);
	}

	bool operator==(const PathAgent &other) const;
};

// Where an agent can be.
struct PathCell {
	enum Hold : uint8_t { //
		HOLD_GROUND = 1,
		// There is a climbable voxel at the feet or right below them, and the agent can climb
		HOLD_CLIMB = 2,
		// At the surface of a liquid, and the agent can swim
		HOLD_SWIM = 4
	};

	// Voxel with the lowest X and Z under the agent, and the one of its feet along Y. The agent covers
	// `PathSteps::get_column_count()` voxels along X and Z, and is in the middle of them.
	Vector3i position;
	// Height of the feet above the bottom of that voxel, lower than `PathVoxels::VOXEL_SIZE`. There is only one for
	// each position.
	uint16_t height = 0;
	// What keeps the agent from falling, as flags of `Hold`. 0 if it can't be there.
	uint8_t holds = 0;
};

struct PathStep {
	enum Action : uint8_t { //
		ACTION_WALK,
		// Walk to a place that is higher
		ACTION_STEP_UP,
		// Walk to a place that is lower than what the agent can climb
		ACTION_DROP,
		ACTION_CLIMB,
		ACTION_SWIM
	};

	PathCell cell;
	Action action = ACTION_WALK;
	// The body touches a closed voxel on the way or at the end. One it only touches where it starts doesn't count.
	bool passes_closed = false;
	// Lowest and highest layer of voxels the step depends on, relative to `cell.position` of the cell it starts from
	int16_t min_layer = 0;
	int16_t max_layer = 0;
	uint32_t cost = 0;
};

// Tells where an agent can stand, and which steps lead from there. Each step over ground can be walked with a
// `VoxelBoxMover` that has a box 0.02 smaller than the agent and climbs steps of the same height, with motions of at
// most 0.1.
//
// Everything is calculated with whole numbers, so results are the same on every platform. The rules are described in
// the source file.
//
// To be used by one thread at a time. Doesn't allocate once its buffers are large enough. They are kept for the next
// search.
class PathSteps {
public:
	// The eight cells around, up and down
	static constexpr unsigned int MAX_STEPS = 10;
	// Length of diagonal steps, in thousandths
	static constexpr uint32_t DIAGONAL_LENGTH = 1414;

	// `reader` must have been started with the same `path_voxels`, and stay valid while searching
	void start(const PathAgent &agent, std::shared_ptr<const PathVoxels> path_voxels, PathVoxelReader &reader);

	// How many columns of voxels the agent covers along X and Z
	inline int get_column_count() const {
		return _column_count;
	}

	// Limits of the agent, in units of `PathVoxels::VOXEL_SIZE`

	inline int32_t get_max_step_up() const {
		return _max_step_up;
	}
	inline int32_t get_max_drop() const {
		return _max_drop;
	}
	// Space between the agent and the sides of the voxels it covers
	inline int32_t get_side_gap() const {
		return _side_gap;
	}

	// Bytes of memory that are kept for the next search
	size_t get_capacity() const;

	// Gets how the agent can be in a voxel. `holds` is 0 if it can't.
	PathCell get_cell(const Vector3i position);

	// Gets the steps from a cell obtained from the functions of this class, always in the same order. There is at most
	// one in each direction. Returns how many there are.
	unsigned int get_steps(const PathCell &cell, FixedArray<PathStep, MAX_STEPS> &out_steps);

	// Contains all voxels that can change what `get_cell` returns
	Box3i get_cell_box(const Vector3i position) const;

	// Contains all voxels that can change what `get_steps` returns
	Box3i get_steps_box(const PathCell &cell) const;

	// Contains all voxels that can change one of the steps from a cell, or make it impossible
	Box3i get_step_box(const PathCell &cell, const PathStep &step) const;

	// Gets the length of the shortest way without obstacles, in thousandths of units of `PathVoxels::VOXEL_SIZE`.
	// Distances are in voxels sideways, and in units along Y.
	static uint64_t get_length(const uint32_t distance_x, const uint32_t distance_z, const uint64_t height_difference);

	// Gets a cost that is never higher than that of any steps of the current agent with that length together. If one
	// step is taken, what it returns never decreases by more than the cost of the step.
	uint64_t get_lowest_cost(const uint64_t length) const;

#ifdef VOXEL_TESTS
	// If false, the general rules are used everywhere
	void testing_set_quick_steps_enabled(const bool enabled) {
		_quick_steps_enabled = enabled;
	}
	unsigned int testing_get_quick_step_count() const {
		return _quick_step_count;
	}
#endif

private:
	enum VoxelFlag : uint16_t { //
		// Its shape is in the way
		FLAG_OBSTACLE = 1,
		// Its shape can carry the agent
		FLAG_GROUND = 2,
		// The shape is `SHAPE_BOXES`
		FLAG_BOXES = 4,
		// The agent can't touch the voxel, no matter which shape it has
		FLAG_UNTOUCHABLE = 8,
		// The agent can't have the voxel directly under its feet either
		FLAG_REFUSED = 16,
		// The agent can climb it
		FLAG_CLIMBABLE = 32,
		// The agent can swim in it
		FLAG_LIQUID = 64,
		// The agent passes it, but others can't
		FLAG_CLOSED = 128,
		// Touching it can make the cost of the body differ from 1
		FLAG_BODY_COST = 256
	};

	// What a voxel means for the agent
	struct VoxelInfo {
		uint16_t flags = 0;
		PathVoxels::Kind kind = PathVoxels::KIND_OPEN;
		uint16_t top = 0;
		uint16_t box_count = 0;
		uint32_t first_box = 0;
		uint32_t nearby_cost = 0;
		// Including the group, in millionths
		uint64_t cost = 0;
	};

	// Columns of the window, the end is excluded
	struct ColumnRect {
		int min_x;
		int min_z;
		int max_x;
		int max_z;
	};

	// Horizontal area in units, relative to the window
	struct Area {
		int32_t min_x;
		int32_t min_z;
		int32_t max_x;
		int32_t max_z;
	};

	// Something the agent can meet on its way. Times are how far it has moved along each axis, in units.
	struct Obstacle {
		int32_t bottom;
		int32_t top;
		// When it touches the agent
		int32_t enter_time;
		int32_t leave_time;
		// When it overlaps enough to carry the agent
		int32_t ground_enter_time;
		int32_t ground_leave_time;
		uint16_t flags;
	};

	struct Direction {
		int x;
		int z;
	};

	struct Walk {
		// Where it ends
		int32_t height;
		// Highest and lowest position of the feet on the way. The agent may be anywhere between them.
		int32_t max_height;
		int32_t min_height;
		// Voxels touched where it starts or ends are not included
		bool passes_closed;
	};

	struct Target {
		// Relative to the window
		int32_t height = 0;
		uint8_t holds = 0;
		bool passes_closed = false;
		// Of the feet on the way, if it was walked
		int32_t min_height = 0;
		int32_t max_height = 0;
	};

	void set_agent(const PathAgent &agent);
	VoxelInfo get_info(const PathVoxels::Voxel &voxel) const;
	uint64_t find_lowest_factor() const;

	void load_window(const Vector3i position, const int min_layer, const int max_layer, const int border);

	inline const uint32_t *get_window_column(const int x, const int z) const {
		return _window.data() + static_cast<size_t>(z * _window_size + x) * _window_layers;
	}

	inline ColumnRect get_columns(const Direction direction) const {
		const int x = _window_border + direction.x;
		const int z = _window_border + direction.z;
		return { x, z, x + _column_count, z + _column_count };
	}

	Area get_body_area(const Direction direction) const;
	Area get_swept_area(const Direction direction) const;
	ColumnRect get_swept_columns(const Direction direction) const;

	template <typename F>
	bool for_each_box(const ColumnRect columns, const int32_t bottom, const int32_t top, F f) const;
	bool can_be_in(
			const ColumnRect columns,
			const Area area,
			const int32_t bottom,
			const int32_t top,
			const int32_t feet
	) const;
	bool touches_closed(const ColumnRect columns, const int32_t bottom, const int32_t top) const;
	bool touches_closed_on_way(const Direction direction, const int32_t bottom, const int32_t top) const;

	bool find_target(const Direction direction, const int layer, Target &out_target) const;
	bool find_highest_target(
			const Direction direction,
			const int32_t max_height,
			const int32_t min_height,
			Target &out_target
	) const;

	bool walk(const int32_t start, const Direction direction, Target &out_target);
	bool walk_generally(const int32_t start, const Direction direction, Walk &out_walk);
	bool walk_quickly(const int32_t start, const Direction direction, Walk &out_walk) const;
	bool has_any_flag(const ColumnRect columns, const unsigned int flags) const;
	void find_obstacles(const Direction direction);
	bool move_while_held(
			const int32_t start,
			const uint8_t start_holds,
			const Direction direction,
			Target &out_target
	) const;
	bool climb_up(const int32_t start, Target &out_target) const;
	bool climb_down(const int32_t start, Target &out_target) const;

	uint32_t get_cost(const int32_t start, const Direction direction, const Target &target);
	uint32_t get_nearby_cost(const Vector3i position, const int32_t height);

	// Agent, in units
	PathAgent _agent;
	int32_t _width = 0;
	int32_t _height = 0;
	int32_t _max_step_up = 0;
	int32_t _max_drop = 0;
	// The agent never gets higher than that above where a step begins
	int32_t _max_rise = 0;
	// Between the agent and the sides of the voxels it covers
	int32_t _side_gap = 0;
	int _column_count = 1;
	// If the front always gets onto the next column long enough before the back leaves one
	bool _can_be_quick = false;

	std::shared_ptr<const PathVoxels> _path_voxels;
	PathVoxelReader *_reader = nullptr;
	// By the indices of `PathVoxelReader`
	StdVector<VoxelInfo> _infos;
	// No step has a lower factor for its length, in millionths
	uint64_t _lowest_factor = 0;

	// Voxels around the cell of the current call. In ZXY order.
	StdVector<uint32_t> _window;
	// Flags of all voxels of each column
	StdVector<uint16_t> _window_flags;
	Vector3i _window_position;
	// Columns along X and Z
	int _window_size = 0;
	int _window_border = 0;
	int _window_layers = 0;

	StdVector<Obstacle> _obstacles;
	StdVector<int32_t> _times;

	// How far above the feet a walked step depends on voxels
	int32_t _checked_height = 0;

	bool _quick_steps_enabled = true;
#ifdef VOXEL_TESTS
	unsigned int _quick_step_count = 0;
#endif
};

} // namespace zylann::voxel

#endif // VOXEL_PATH_STEPS_H
