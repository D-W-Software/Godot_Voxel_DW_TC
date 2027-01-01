extends MeshInstance3D
## An agent that follows paths of a VoxelPathfinder with a VoxelBoxMover. Its origin is at its feet. It is a child of the
## terrain, so its position is in the space of the terrain, like the points of paths.

## How far it moves with each step. If it was more than about 0.07, it could slide into something beside the path.
const MAX_MOTION := 0.065
## Boxes keep this distance to the ground
const GROUND_DISTANCE := 0.001
## A step of a path never takes that long, so something must be in the way
const MAX_STEPS_PER_POINT := 240

var path_agent: VoxelPathAgent
var box_mover: VoxelBoxMover
var target := Vector3()
## The newest result, or null if there is none yet
var path: VoxelPathResult
## The point of the path it moves to
var next_point := 0
## Climbing and swimming agents don't fall
var is_held := false
## Chooses its targets
var rng := RandomNumberGenerator.new()
## A bit smaller than the agent, so that it does not get stuck in narrow places
var box: AABB

var _points: PackedVector3Array
var _actions: PackedInt32Array
var _steps_to_point := 0


func setup(p_path_agent: VoxelPathAgent, p_box_mover: VoxelBoxMover) -> void:
	path_agent = p_path_agent
	box_mover = p_box_mover
	var width := path_agent.width - 0.02
	box = AABB(Vector3(-0.5 * width, 0.0, -0.5 * width), Vector3(width, path_agent.height - 0.02, width))


func set_path(result: VoxelPathResult) -> void:
	path = result
	_points = result.get_points()
	_actions = result.get_actions()
	next_point = 0
	_steps_to_point = 0
	if result.get_status() == VoxelPathResult.STATUS_NO_START:
		# Nothing holds it anymore
		is_held = false


## Stops where it is
func clear_path() -> void:
	path = null
	_points = PackedVector3Array()
	_actions = PackedInt32Array()
	next_point = 0


## The part of the path that it did not walk yet
func get_points_left() -> PackedVector3Array:
	return _points.slice(maxi(next_point - 1, 0))


func has_arrived() -> bool:
	return path != null and next_point >= _points.size()


func is_stuck() -> bool:
	return _steps_to_point > MAX_STEPS_PER_POINT


## The action (see VoxelPathResult) that leads to the next point
func get_action() -> int:
	return _actions[next_point] if next_point < _actions.size() else VoxelPathResult.ACTION_WALK


## Moves by up to MAX_MOTION sideways and down, or in one direction if it climbs or swims
func move(terrain: VoxelTerrain) -> void:
	while next_point < _points.size() and _is_at(_points[next_point]):
		next_point += 1
		_steps_to_point = 0
	var point := position
	if next_point < _points.size():
		point = _points[next_point]
		_steps_to_point += 1
		# The first point is where the search began, so it gets there in the same way as before
		if next_point > 0:
			var action := get_action() & VoxelPathResult.ACTION_MASK
			is_held = action == VoxelPathResult.ACTION_CLIMB or action == VoxelPathResult.ACTION_SWIM

	var to_point := point - position
	var sideways := Vector3(to_point.x, 0.0, to_point.z)
	var motion: Vector3
	if is_held:
		# First up, then sideways, then down
		to_point.y += GROUND_DISTANCE if next_point < _points.size() else 0.0
		if to_point.y > 0.0001:
			motion = Vector3.UP * minf(to_point.y, MAX_MOTION)
		elif sideways.length() > 0.001:
			motion = sideways.limit_length(MAX_MOTION)
		else:
			motion = Vector3.UP * maxf(to_point.y, -MAX_MOTION)
	else:
		# Always move down too, to follow the ground
		motion = sideways.limit_length(MAX_MOTION) + Vector3.DOWN * MAX_MOTION
	box_mover.set_step_climbing_enabled(not is_held)
	box_mover.set_max_step_height(path_agent.max_step_up)
	# It is a child of the terrain, but the mover needs a position in the world
	var world_motion := box_mover.get_motion(global_position, terrain.global_basis * motion, box, terrain)
	global_position += world_motion


func _is_at(point: Vector3) -> bool:
	var to_point := point - position
	return Vector2(to_point.x, to_point.z).length() < 0.001 and absf(to_point.y) < 0.01
