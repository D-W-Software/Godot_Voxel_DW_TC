extends Node
## Runs the demo for a fixed number of steps and checks it. Each agent must reach some targets, never get stuck and never
## touch what it must not. Edits close a gap, open a wall and put voxels in the way. Steps don't take a fixed time: if
## results take longer than MAX_WAITING_STEPS, no more steps are made until they are there. So the check does not depend
## on the speed of the computer.

const Demo := preload("path_search.gd")
const Walker := preload("walker.gd")
const World := preload("world_generator.gd")

const STEP_COUNT := 5000
## Low, because one way can take 900 steps, partial ones don't count, and some agents are unlucky with their targets
const MIN_REACHED_TARGETS := 3
const MAX_WAITING_STEPS := 30
## For everything that is expected to happen
const MAX_STEPS := 1500
const ACTION_NAMES: PackedStringArray = ["walk", "step up", "drop", "climb", "swim"]

var _demo: Demo
var _failed := false
## Number of targets, by agent
var _reached := {}
## Agents whose arrival was counted already
var _resting := {}
## Voxels that must not be in the ways of agents
var _blocked: Array[Vector3i] = []
var _used_actions := {}
var _passed_door_count := 0
var _partial_count := 0


func _init(demo: Demo) -> void:
	_demo = demo


func _ready() -> void:
	for walker in _demo.walkers:
		_reached[walker] = 0
	await _check_edits()
	while _demo.step_count < STEP_COUNT and not _failed:
		await _step()
	_check_totals()
	if not _failed:
		print("Path search demo check passed")
	get_tree().quit(1 if _failed else 0)


func _expect(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		printerr("FAIL in step %d: %s" % [_demo.step_count, what])


## The description of the agent is only made if it is needed
func _expect_of(walker: Walker, condition: bool, what: String) -> void:
	if not condition:
		_expect(false, what + ": " + _describe(walker))


func _step() -> void:
	_demo.step()
	for walker in _demo.walkers:
		_check_walker(walker)
	await get_tree().process_frame
	while _is_request_late():
		await get_tree().process_frame


func _is_request_late() -> bool:
	for request: Demo.Request in _demo.requests.values():
		if _demo.step_count - request.step >= MAX_WAITING_STEPS:
			return true
	return false


## Makes steps until something happens
func _wait(condition: Callable, what: String) -> bool:
	for i in MAX_STEPS:
		if condition.call():
			return true
		if _failed:
			return false
		await _step()
	_expect(false, "waited too long: " + what)
	return false


func _check_walker(walker: Walker) -> void:
	_check_touched_voxels(walker)
	_expect_of(walker, not walker.is_stuck(), "an agent is stuck")
	for pos in _blocked:
		_expect_of(walker, not _is_way_through(walker, pos), "an agent has a way through a blocked voxel")
	if not walker.has_arrived() or _demo.is_waiting(walker):
		_resting.erase(walker)
		if not walker.has_arrived() and walker.next_point > 0:
			_used_actions[walker.get_action() & VoxelPathResult.ACTION_MASK] = true
			if walker.get_action() & VoxelPathResult.FLAG_PASSES_CLOSED:
				_passed_door_count += 1
	elif not _resting.has(walker):
		_resting[walker] = true
		if walker.path.get_status() == VoxelPathResult.STATUS_FOUND:
			_reached[walker] += 1
			# Wide agents stand between voxels, and all of them can stop a bit above or below the target
			var distance := walker.position - walker.target
			_expect_of(walker, Vector2(distance.x, distance.z).length() < 1.0 and absf(distance.y) < 3.1,
				"an agent stopped far from its target")
		else:
			_partial_count += 1


func _check_touched_voxels(walker: Walker) -> void:
	var box := AABB(walker.position + walker.box.position, walker.box.size)
	_expect_of(walker, not walker.box_mover.intersects(box, _demo.terrain), "an agent is in a block")
	# Also what it stands on
	var begin := Vector3i((box.position - Vector3(0, 0.01, 0)).floor())
	var end := Vector3i(box.end.ceil())
	for z in range(begin.z, end.z):
		for x in range(begin.x, end.x):
			for y in range(begin.y, end.y):
				var id := _demo.voxel_tool.get_voxel(Vector3i(x, y, z))
				_expect_of(walker, id != World.FORBIDDEN, "an agent touches a forbidden voxel")
				_expect_of(walker, id != World.DOOR or walker.path_agent.can_pass_closed,
					"an agent touches a door it can't pass")
				_expect_of(walker, id != World.WATER or walker.path_agent.can_swim or y + 1 <= box.position.y,
					"an agent touches water and can't swim")


func _describe(walker: Walker) -> String:
	return "agent %d (%.1f x %.1f) at %s, target %s, point %d of %s" % [
		_demo.walkers.find(walker), walker.path_agent.width, walker.path_agent.height, walker.position, walker.target,
		walker.next_point, walker.get_points_left()]


## If a point of the way that is left is in a voxel. For points on ground and agents that are 1 voxel wide.
func _is_way_through(walker: Walker, pos: Vector3i) -> bool:
	for point in walker.get_points_left():
		if Vector3i((point + Vector3(0, 0.01, 0)).floor()) == pos:
			return true
	return false


func _has_new_way(walker: Walker) -> bool:
	return walker.path != null and not _demo.is_waiting(walker)


#region Edits

func _check_edits() -> void:
	for i in 300:
		await _step()
	await _check_closed_gap()
	await _check_edit_while_waiting()
	await _check_opened_wall()
	for i in 12:
		await _check_voxel_in_the_way()


## Small agents that would go through the narrow gap right now, if they had to get to its other side
func _find_walkers_for_gap() -> Array[Walker]:
	var found: Array[Walker] = []
	for walker in _demo.walkers:
		if not walker.path_agent.can_pass_closed:
			continue
		var result := _demo.pathfinder.find_path(walker.position, _get_target_behind_gap(walker), walker.path_agent)
		if Vector3(World.NARROW_GAP) + Vector3(0.5, 0.0, 0.5) in result.get_points():
			found.append(walker)
	return found


func _get_target_behind_gap(walker: Walker) -> Vector3:
	var distance := -2.0 if walker.position.z > World.WALL_Z + 0.5 else 2.0
	return Vector3(World.NARROW_GAP) + Vector3(0.5, 0.0, 0.5 + distance)


func _is_gap_free() -> bool:
	for y in World.WALL_HEIGHT:
		if not _demo.can_place(World.NARROW_GAP + Vector3i.UP * y):
			return false
	return true


func _close_gap() -> void:
	for y in World.WALL_HEIGHT:
		_demo.set_voxel(World.NARROW_GAP + Vector3i.UP * y, World.STONE)
	_blocked.append(World.NARROW_GAP)


func _open_gap() -> void:
	_blocked.clear()
	for y in World.WALL_HEIGHT:
		_demo.set_voxel(World.NARROW_GAP + Vector3i.UP * y, World.AIR)


## Agents on their way to a gap find another way when it is closed
func _check_closed_gap() -> void:
	var walkers: Array[Walker] = []
	var is_through_gap := func(walker: Walker) -> bool: return _is_way_through(walker, World.NARROW_GAP)
	var is_ready := func() -> bool:
		if not walkers.any(is_through_gap) and not walkers.any(_demo.is_waiting):
			walkers.assign(_find_walkers_for_gap())
			for walker in walkers:
				_demo.request(walker, _get_target_behind_gap(walker))
		return walkers.any(is_through_gap) and _is_gap_free()
	if not await _wait(is_ready, "agents that go through the gap"):
		return
	walkers.assign(walkers.filter(is_through_gap))
	_close_gap()
	for walker in walkers:
		_expect_of(walker, walker.path == null and _demo.is_waiting(walker), "an agent did not ask again")
	if await _wait(func() -> bool: return walkers.all(_has_new_way), "ways around the gap"):
		for walker in walkers:
			_expect_of(walker, walker.path.get_status() == VoxelPathResult.STATUS_FOUND and not is_through_gap.call(walker),
				"an agent found no way around the gap")
	for i in 200:
		await _step()
	_open_gap()


## The gap is closed when a search is done, but its result was not given yet
func _check_edit_while_waiting() -> void:
	var walkers: Array[Walker] = []
	var is_ready := func() -> bool:
		walkers.assign(_find_walkers_for_gap())
		return not walkers.is_empty() and _is_gap_free()
	if not await _wait(is_ready, "agents that would go through the gap"):
		return
	# No results come while it is not processed
	_demo.pathfinder.process_mode = Node.PROCESS_MODE_DISABLED
	for walker in walkers:
		_demo.request(walker, _get_target_behind_gap(walker))
	while VoxelEngine.get_stats()["thread_pools"]["general"]["tasks"] > 0:
		await get_tree().process_frame
	_expect(walkers.all(_demo.is_waiting), "a result came too early")
	_close_gap()
	_demo.pathfinder.process_mode = Node.PROCESS_MODE_INHERIT
	# Ways through the gap are found by _check_walker
	await _wait(func() -> bool: return not walkers.any(_demo.is_waiting), "ways after an edit")
	for i in 200:
		await _step()
	_open_gap()


## Agents that can't get into a room find the way when its wall is opened
func _check_opened_wall() -> void:
	var walkers: Array[Walker] = [_demo.walkers[0], _demo.walkers[25], _demo.walkers[-1]]
	var target := Vector3(World.ROOM.get_center().x, 0.0, World.ROOM.get_center().y) + Vector3(0.5, 0.0, 0.5)
	for walker in walkers:
		_demo.request(walker, target)
	if not await _wait(func() -> bool: return walkers.all(_has_new_way), "ways to the closed room"):
		return
	for walker in walkers:
		_expect_of(walker, walker.path.is_partial(), "an agent found a way into the closed room")
	for y in World.WALL_HEIGHT:
		for z in 2:
			_demo.set_voxel(World.ROOM_WALL + Vector3i(0, y, z), World.AIR)
	var counts := walkers.map(func(walker: Walker) -> int: return _reached[walker])
	if await _wait(func() -> bool: return walkers.all(_has_new_way), "ways into the open room"):
		for walker in walkers:
			_expect_of(walker, walker.path.get_status() == VoxelPathResult.STATUS_FOUND,
				"an agent did not find the way into the open room")
	var have_arrived := func() -> bool:
		return range(walkers.size()).all(func(i: int) -> bool: return _reached[walkers[i]] > counts[i])
	await _wait(have_arrived, "agents in the room")


## A forbidden voxel is placed in front of an agent, and removed later
func _check_voxel_in_the_way() -> void:
	var found := {}
	var find := func() -> bool:
		for walker in _demo.walkers:
			var points := walker.get_points_left()
			if points.size() < 7:
				continue
			var pos := Vector3i((points[5] + Vector3(0, 0.01, 0)).floor())
			if _demo.voxel_tool.get_voxel(pos) == World.AIR and _demo.can_place(pos):
				found.walker = walker
				found.pos = pos
				return true
		return false
	if not await _wait(find, "an agent with a long way"):
		return
	_demo.set_voxel(found.pos, World.FORBIDDEN)
	_expect_of(found.walker, _demo.is_waiting(found.walker), "an agent did not ask again")
	for i in 100:
		await _step()
	_demo.set_voxel(found.pos, World.AIR)

#endregion


func _check_totals() -> void:
	var lowest: int = _reached.values().min()
	var total := 0
	for walker: Walker in _reached:
		total += _reached[walker]
		_expect(_reached[walker] >= MIN_REACHED_TARGETS,
			"an agent only reached %d targets: %s" % [_reached[walker], _describe(walker)])
	print("%d steps, %d targets reached, at least %d by each agent, %d partial ways" % [
		_demo.step_count, total, lowest, _partial_count])
	# Otherwise, the world does not test what it is made for
	_expect(_partial_count > 0, "there was no partial way")
	_expect(_passed_door_count > 0, "nobody went through the door")
	for action in ACTION_NAMES.size():
		_expect(_used_actions.has(action), "nobody had to %s" % ACTION_NAMES[action])
