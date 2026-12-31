Navigation
=============

AI navigation can be implemented in different ways, but currently there is no general solution for dynamic voxel terrain.

!!! warning
    Most of what is described on this page is experimental. You may either try one of the approaches described, modify it, or roll your own.


Path search in blocky terrain
-------------------------------

In this fork, [VoxelPathfinder](api/VoxelPathfinder.md) finds paths through a `VoxelTerrain` with a `VoxelMesherBlocky` or a `VoxelMesherCubes`. It reads voxels directly, so there is nothing to bake, and edits count at once. Agents can have any size. They walk over partial blocks and stairs, climb, swim, go through doors and keep away from dangerous voxels, depending on what you allow.

- [VoxelPathfinder](api/VoxelPathfinder.md) is a node that searches in one terrain. `find_path` returns the result at once. `request_path` searches in the threads of the voxel engine, and the signal `path_completed` brings the result later. Use this one if there are many agents.
- [VoxelPathAgent](api/VoxelPathAgent.md) has the size and abilities of a kind of agent, and the limits of its searches. All agents of the same kind can share one.
- [VoxelPathTable](api/VoxelPathTable.md) tells what voxels mean. It is only needed for voxels that are more than solid blocks or air.
- [VoxelPathResult](api/VoxelPathResult.md) has the points of the path, how to get from one to the next, and which voxels it depends on.

There is a demo with 50 agents of three sizes in the folder `project/examples/path_search` of the [repository](https://github.com/D-W-Software/Godot_Voxel_DW_TC). To try it, build the extension, open `project/` in Godot and run `path_search.tscn`. A left click sends all agents to a place, a right click places a voxel, and one with Shift removes a voxel. Paths that don't reach their target are orange.

### Example

This is a character that walks to a target. Add it as a child of the terrain, with its origin at its feet, and set `pathfinder` to a `VoxelPathfinder` that has the same terrain. Any number of these characters can use the same pathfinder.

```gdscript
extends Node3D

# Per physics frame. If it moves farther at once, it could slide into something beside the path.
const MAX_MOTION = 0.065

@export var pathfinder: VoxelPathfinder

var path_agent := VoxelPathAgent.new()
var box_mover := VoxelBoxMover.new()
# A bit smaller than the agent, so that it does not get stuck in narrow places
var box := AABB(Vector3(-0.39, 0.0, -0.39), Vector3(0.78, 1.78, 0.78))

var target := Vector3()
var path: VoxelPathResult
var next_point := 0
# 0 if it does not wait for a result
var request_id := 0
# Boxes that were edited since the request
var edited_boxes: Array[AABB] = []

func _ready() -> void:
	path_agent.width = 0.8
	path_agent.height = 1.8
	path_agent.max_step_up = 0.5
	path_agent.max_drop = 3.0
	box_mover.set_step_climbing_enabled(true)
	box_mover.set_max_step_height(path_agent.max_step_up)
	pathfinder.path_completed.connect(_on_path_completed)

# Positions are in the space of the terrain, in voxels
func go_to(new_target: Vector3) -> void:
	pathfinder.cancel_request(request_id)
	target = new_target
	edited_boxes.clear()
	request_id = pathfinder.request_path(position, target, path_agent)

func _on_path_completed(id: int, result: VoxelPathResult) -> void:
	if id != request_id:
		# This is for another character
		return
	request_id = 0
	for edited_box in edited_boxes:
		if depends_on(result, edited_box):
			# The search may have been too early to see the edit
			go_to(target)
			return
	path = result
	next_point = 0

# Call this for each character after voxels were edited
func on_voxels_edited(edited_box: AABB) -> void:
	if request_id != 0:
		edited_boxes.append(edited_box)
	if path != null and depends_on(path, edited_box):
		# Stop until there is a new path
		path = null
		if request_id == 0:
			go_to(target)

func depends_on(result: VoxelPathResult, edited_box: AABB) -> bool:
	if result.get_status() == VoxelPathResult.STATUS_FOUND:
		return result.get_path_box().intersects(edited_box)
	# If the target was not reached, any change of what was searched can help
	return result.get_searched_box().intersects(edited_box)

func _physics_process(_delta: float) -> void:
	var to_point := Vector3()
	if path != null and next_point < path.get_points().size():
		to_point = path.get_points()[next_point] - position
		if Vector2(to_point.x, to_point.z).length() < 0.001 and absf(to_point.y) < 0.01:
			next_point += 1
			return
	var motion := Vector3(to_point.x, 0.0, to_point.z).limit_length(MAX_MOTION)
	# Always move down too, to follow the ground
	motion.y = -MAX_MOTION
	global_position += box_mover.get_motion(global_position, motion, box, pathfinder.terrain)
```

The box to give to `on_voxels_edited` is that of the voxels that changed, for example `AABB(voxel_position, Vector3.ONE)` after `VoxelTool.set_voxel`.

This character only walks. If `can_climb` or `can_swim` are enabled, look at `get_actions` of the result: to a point with `ACTION_CLIMB` or `ACTION_SWIM`, move up first, then sideways, then down, without gravity and without climbing steps. `walker.gd` of the demo does this. It also searches again if an agent does not get to its next point for a long time.

### What voxels mean

By default, voxels are solid if their model has collision boxes, liquid if it is a fluid without boxes, and open otherwise. Set another kind in a `VoxelPathTable` and give it to the pathfinder:

| Kind | Meaning | Examples |
|---|---|---|
| `KIND_AUTO` | Depends on the model, as described above | |
| `KIND_OPEN` | Nothing is in the way, and nothing to stand on | Plants, signs |
| `KIND_SOLID` | In the way, and ground to stand on, in the shape of the collision boxes | Blocks, slabs, stairs |
| `KIND_CLIMBABLE` | Holds agents with `can_climb` | Ladders, ropes |
| `KIND_LIQUID` | Only for agents with `can_swim` | Water |
| `KIND_CLOSED` | Only for agents with `can_pass_closed`, and nobody stands on it | Doors, fences |
| `KIND_FORBIDDEN` | Never touched, by any agent | Fire, lava |

- The table does not change how `VoxelBoxMover` moves. If agents may pass a door, the door has to open, or its collision boxes must not count for them (see `VoxelBoxMover.set_collision_mask`).
- Costs make paths over or through a voxel longer (`set_voxel_cost`) or keep agents at a distance (`set_voxel_nearby_cost`). Costs below 1, for example for roads, make searches visit more places.
- Groups are for voxels that only some agents avoid, or that cost more for some of them.

### Choosing limits

A search that finds its target soon is cheap. The limits of `VoxelPathAgent` matter when the target can't be reached, because then everything within them is visited:

- `max_distance` and `max_vertical_distance` keep the path near its start. Use about twice the distance at which agents choose targets, so that detours are possible.
- `max_visited_cells` limits the time. 1000 places take about 1 ms in a release build on a desktop computer, and more for wide agents.
- If a limit was reached, the status is `STATUS_LIMIT`, and the path leads to the nearest place that was found. An agent can go there and search again for targets that are far away.
- `max_results_per_frame` and `max_threads` of `VoxelPathfinder` limit how much time goes into results and searches. Agents that are near a player can have a higher priority.

### Paths after edits

Paths don't change by themselves. After an edit, compare its box with those of the results, as in the example:

- `get_path_box` has all voxels the path itself depends on. If an edit is outside of it, the path can still be walked, but there may be a better one now. Agents find that when they search the next time.
- `get_searched_box` has all voxels the result depends on. It is larger, so more edits are in it. It is useful for paths that don't reach their target, because an edit anywhere in it may have opened the way.
- Edits can also happen while a request waits. The search may see them or not, so remember their boxes until the result comes.

### On servers

Searches need neither physics nor meshes, cameras or a renderer, so they also work with `--headless`. The terrain still needs its mesher, because the library of the mesher has the collision boxes. Agents can only go where voxels are loaded, so there must be a `VoxelViewer` near them, or blocks have to be loaded in another way. Usually only the server searches and moves the agents, and sends their positions to clients.


Grid-based pathfinding
-------------------------

Voxels can be interpreted as a grid to do pathfinding on directly. This may be suitable for blocky voxels.
You can implement your own logic this way, or you can use [VoxelAStarGrid3D](api/VoxelAStarGrid3D.md). This has a relatively limited range and only works well with "character" agents that are 1x2 voxels in size.

This class is still enough for single short searches in a world of full blocks, if agents are 1x2 voxels in size and jump up by 1 voxel. It needs no node or settings, takes every voxel other than 0 as solid, and can also search where the terrain is not loaded. For anything else, use `VoxelPathfinder`, described above.


Waypoint-based pathfinding
----------------------------

You can use Godot's `AStar3D` class to dyamically/progressively scatter loose waypoints through the world using a script, and connect them up. Doing raycasts or shape casts can help determining if a location is walkable or not. Agents may then complete this information by steering based on their immediate surroundings.
This might be one of the cheapest options, though it is probably less accurate depending on how it's implemented.


Navmesh-based navigation
----------------------------

Godot's general-purpose 3D [navigation system](https://docs.godotengine.org/en/stable/tutorials/navigation/navigation_introduction_3d.html) requires the use of `NavigationMesh` and `NavigationRegion3D`. However, there is currently no support for it out of the box.

A particular challenge in building navmeshes for voxel terrain, is the fact it can't be tweaked and baked perfectly like most terrains that are created by developers in the editor. Navmeshes are sensitive to the source geometry thrown at them. Voxel terrain is streamed, can be modified by players, and could have the most unforgiving variations of shapes in any direction, so it is a hard requirement for navigation to not break in-game. Even just the most basic noise-based terrain [can raise errors in Godot's baking process](https://github.com/godotengine/godot/issues/85548#issuecomment-2021774612), and produce navmeshes that can be expensive to traverse. In addition, any edit or streaming event requires to constantly re-bake navmeshes to match the areas players are in. Obstacles on top of the terrain must also be taken into account, as well as the fact agents have a size that could cross chunks. Multiple agent sizes also require multiple navmeshes.

![Screenshot of blobby smooth voxel terrain on top of which a complex navmesh has been generated](images/navmesh_bumpy_noise_terrain.webp)

On top of this, Godot's navigation system has limitations that make it difficult to bake navmeshes at runtime while avoiding CPU stutters. The baking process can be threaded relatively easily by conforming to strict scene parsing rules (the scene tree is not thread-safe). However, Godot still runs a lot of logic after that *on the main thread*, and that logic can badly affect framerate on a large scale.
It is also hard to support planets because it assumes the world is flat.

The `navigation` branch of the module attempts to implement a dynamic navmesh system, however it has performance issues and isn't ready for production.
At time of writing, it is not actively developped (subject to change, eventually). You may check it out and tweak it for your needs if you want to use it.

See also [issue 610](https://github.com/Zylann/godot_voxel/issues/610).
