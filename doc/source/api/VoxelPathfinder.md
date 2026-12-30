# VoxelPathfinder

Inherits: [Node](https://docs.godotengine.org/en/stable/classes/class_node.html)

Searches paths through a terrain, for agents of any size.

## Description: 

Finds the cheapest path an agent can take through the voxels of a [VoxelTerrain](VoxelTerrain.md), or the path to the nearest place it can reach. The terrain must have a [VoxelMesherBlocky](VoxelMesherBlocky.md) or a [VoxelMesherCubes](VoxelMesherCubes.md). What voxels mean is told by their collision boxes and by the [table](VoxelPathfinder.md#i_table). What the agent can do is told by a [VoxelPathAgent](VoxelPathAgent.md).

Voxels are read from memory. No physics, meshes, viewers or cameras are needed, so this also works on servers. Voxels that are not loaded, or outside of the bounds of the terrain, can't be passed.

Positions are those of the feet, which is the middle of the bottom of the agent. They are in the space of the terrain, in voxels, as in [VoxelTool](VoxelTool.md). If the terrain was moved, rotated or scaled, convert them with [Node3D.to_local](https://docs.godotengine.org/en/stable/classes/class_node3d.html#class-node3d-method-to-local) and [Node3D.to_global](https://docs.godotengine.org/en/stable/classes/class_node3d.html#class-node3d-method-to-global) of the terrain.

This example is a character that walks along a path with a [VoxelBoxMover](VoxelBoxMover.md). Its origin is at its feet. It only walks: agents that can climb or swim need their own movement for points with these actions.

```
extends Node3D

const SPEED = 4.0
# If it moves farther at once, it could slide into something beside the path
const MAX_MOTION = 0.07

@export var pathfinder: VoxelPathfinder

var path_agent := VoxelPathAgent.new()
var box_mover := VoxelBoxMover.new()
# A bit smaller than the agent, so that it does not get stuck in narrow places
var box := AABB(Vector3(-0.29, 0.0, -0.29), Vector3(0.58, 1.78, 0.58))
var points := PackedVector3Array()
var next_point := 0

func _ready() -> void:
	path_agent.width = 0.6
	path_agent.height = 1.8
	path_agent.max_step_up = 0.5
	path_agent.max_drop = 3.0
	box_mover.set_step_climbing_enabled(true)
	box_mover.set_max_step_height(path_agent.max_step_up)

# Returns false if there is no path to the target. It still goes as near as it can.
func go_to(target: Vector3) -> bool:
	var terrain := pathfinder.terrain
	var result := pathfinder.find_path(
		terrain.to_local(global_position), terrain.to_local(target), path_agent)
	points = terrain.global_transform * result.get_points()
	next_point = 0
	return result.get_status() == VoxelPathResult.STATUS_FOUND

func _physics_process(delta: float) -> void:
	var distance_left := SPEED * delta
	while next_point < points.size() and distance_left > 0.0:
		var to_point := points[next_point] - global_position
		var sideways := Vector3(to_point.x, 0.0, to_point.z)
		if sideways.length() < 0.001 and absf(to_point.y) < 0.01:
			next_point += 1
			continue
		var length := minf(MAX_MOTION, distance_left)
		# Always move down too, to follow the ground
		var motion := sideways.limit_length(length) + Vector3.DOWN * length
		global_position += box_mover.get_motion(global_position, motion, box, pathfinder.terrain)
		distance_left -= length
```
The box is 0.02 smaller than the agent on each axis. With a box of the same size, rounding could make it touch voxels beside the path. If the character no longer gets nearer to the next point, voxels have changed: search again. [VoxelPathResult.get_path_box](VoxelPathResult.md#i_get_path_box) tells which changes matter.

Many agents can ask for paths at once with [request_path](VoxelPathfinder.md#i_request_path). The searches run in the threads of [VoxelEngine](VoxelEngine.md), and the results come with the signal [VoxelPathfinder.path_completed](VoxelPathfinder.md#signals), a few per frame. Each pathfinder has its own requests, so use one for each terrain. This example keeps the paths of a group of agents up to date:

```
extends Node

@export var pathfinder: VoxelPathfinder

var path_agent := VoxelPathAgent.new()
# The newest path of each agent
var paths := {}
var targets := {}
# The pending request of each agent, and the agent of each request
var ids := {}
var agents := {}
# Boxes that were edited since each pending request
var edited_boxes := {}

func _ready() -> void:
	pathfinder.path_completed.connect(_on_path_completed)

# Positions are in the space of the terrain
func request(agent: Node3D, target: Vector3) -> void:
	cancel(agent)
	var id := pathfinder.request_path(agent.position, target, path_agent)
	if id != 0:
		targets[agent] = target
		ids[agent] = id
		agents[id] = agent
		edited_boxes[id] = []

# Also call this before an agent is freed
func cancel(agent: Node3D) -> void:
	if ids.has(agent):
		var id: int = ids[agent]
		pathfinder.cancel_request(id)
		forget_request(id)

func forget_request(id: int) -> void:
	ids.erase(agents[id])
	agents.erase(id)
	edited_boxes.erase(id)

func _on_path_completed(id: int, result: VoxelPathResult) -> void:
	var agent: Node3D = agents[id]
	var boxes: Array = edited_boxes[id]
	forget_request(id)
	if result.get_status() == VoxelPathResult.STATUS_CANCELLED:
		# The terrain was replaced
		paths.erase(agent)
		return
	for box: AABB in boxes:
		if result.get_path_box().intersects(box):
			# The path can be wrong already
			request(agent, targets[agent])
			return
	paths[agent] = result

# Call this after each edit, with the box of the voxels that changed
func on_edited(box: AABB) -> void:
	for id: int in edited_boxes:
		edited_boxes[id].append(box)
	for agent: Node3D in paths.keys():
		if paths[agent].get_path_box().intersects(box) and not ids.has(agent):
			paths.erase(agent)
			request(agent, targets[agent])
```
A result can be older than an edit that was made while its request was pending, which is why the example keeps the boxes. With [VoxelPathResult.get_path_box](VoxelPathResult.md#i_get_path_box), paths that are no longer possible are found. With [VoxelPathResult.get_searched_box](VoxelPathResult.md#i_get_searched_box) instead, paths are also searched again if a better one could be there now, which happens much more often.

Models with a mesh have no collision boxes by default. Agents go through them and can't stand on them, until the models get [VoxelBlockyModel.collision_aabbs](VoxelBlockyModel.md#i_collision_aabbs) or a kind in the [table](VoxelPathfinder.md#i_table).

[VoxelLodTerrain](VoxelLodTerrain.md) is not supported.

## Properties: 


Type                                                                  | Name                                               | Default 
--------------------------------------------------------------------- | -------------------------------------------------- | --------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [max_results_per_frame](#i_max_results_per_frame)  | 8       
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [max_threads](#i_max_threads)                      | 0       
[VoxelPathTable](VoxelPathTable.md)                                   | [table](#i_table)                                  |         
[VoxelTerrain](VoxelTerrain.md)                                       | [terrain](#i_terrain)                              |         
<p></p>

## Methods: 


Return                                                                  | Signature                                                                                                                                                                                                                                                                                                                           
----------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                               | [cancel_all_requests](#i_cancel_all_requests) ( )                                                                                                                                                                                                                                                                                   
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [cancel_request](#i_cancel_request) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id )                                                                                                                                                                                                                     
[VoxelPathResult](VoxelPathResult.md)                                   | [find_path](#i_find_path) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) from, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) to, [VoxelPathAgent](VoxelPathAgent.md) agent )                                                                                         
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)    | [get_pending_request_count](#i_get_pending_request_count) ( ) const                                                                                                                                                                                                                                                                 
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)    | [request_path](#i_request_path) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) from, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) to, [VoxelPathAgent](VoxelPathAgent.md) agent, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) priority=0 )  
<p></p>

## Signals: 

### path_completed( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [VoxelPathResult](VoxelPathResult.md) result ) 

Emitted when a request of [request_path](VoxelPathfinder.md#i_request_path) is done, once for each that was not cancelled. This always happens on the main thread, while this node is processed. While it is not processed, for example because the game is paused, results wait. See [Node.process_mode](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-property-process-mode).

Handlers can request more paths, cancel requests and change the terrain. To free this node in a handler, use [Node.queue_free](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-queue-free).

## Property Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_results_per_frame"></span> **max_results_per_frame** = 8

How often [VoxelPathfinder.path_completed](VoxelPathfinder.md#signals) can be emitted in one frame. The other results wait for the next frames. With 0, there is no limit.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_threads"></span> **max_threads** = 0

How many threads of [VoxelEngine](VoxelEngine.md) can search for this pathfinder at the same time. With 0, it is half of them, and at least 1. The threads also do other tasks between parts of a search.

### [VoxelPathTable](VoxelPathTable.md)<span id="i_table"></span> **table**

Tells what each voxel ID means. Without it, all have [VoxelPathTable.KIND_AUTO](VoxelPathTable.md#i_KIND_AUTO). It is only used with [VoxelMesherBlocky](VoxelMesherBlocky.md). Changes count for the next search.

### [VoxelTerrain](VoxelTerrain.md)<span id="i_terrain"></span> **terrain**

The terrain to search in. This is `null` if it was freed.

## Method Descriptions

### [void](#)<span id="i_cancel_all_requests"></span> **cancel_all_requests**( ) 

Cancels all requests, like [cancel_request](VoxelPathfinder.md#i_cancel_request).

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_cancel_request"></span> **cancel_request**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Cancels a request of [request_path](VoxelPathfinder.md#i_request_path), so that [VoxelPathfinder.path_completed](VoxelPathfinder.md#signals) is not emitted for it. This also works while it is searched, and when it is done and waits for its signal. Returns `false` if there is no such request, if it was cancelled already or if its signal was emitted.

### [VoxelPathResult](VoxelPathResult.md)<span id="i_find_path"></span> **find_path**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) from, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) to, [VoxelPathAgent](VoxelPathAgent.md) agent ) 

Searches the cheapest path between two positions, and returns when it is done. A long search can take several milliseconds, so this is meant for tools, tests and single searches.

The agent starts and ends in the middle of the voxels it covers. The nearest place to stand is used for both positions, up to [VoxelPathAgent.max_step_up](VoxelPathAgent.md#i_max_step_up) above and [VoxelPathAgent.max_drop](VoxelPathAgent.md#i_max_drop) below them (at least 0.1 voxels). If the agent stands on an edge at the start, this can be the voxel beside it. If the agent can't stand at the target, the path leads to the place nearest to it.

The same voxels, settings and positions always give the same path. If several paths cost the same, one that was found first is used.

The result is never `null`. If there is no terrain, mesher or agent, or if a position is not finite, an error is printed and the status is [VoxelPathResult.STATUS_CANCELLED](VoxelPathResult.md#i_STATUS_CANCELLED).

This can be called from any thread, also by several at once, as long as the properties of this node don't change and the terrain is not freed. Voxels can be changed meanwhile: each block of 16x16x16 voxels is read once, when the search gets there.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_pending_request_count"></span> **get_pending_request_count**( ) 

Returns how many requests wait for their search or for their signal, or are searched right now. Cancelled ones don't count.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_request_path"></span> **request_path**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) from, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) to, [VoxelPathAgent](VoxelPathAgent.md) agent, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) priority=0 ) 

Requests the same search as [find_path](VoxelPathfinder.md#i_find_path), and returns at once. It runs in the threads of [VoxelEngine](VoxelEngine.md). When it is done, [VoxelPathfinder.path_completed](VoxelPathfinder.md#signals) is emitted with the ID returned by this method. IDs are never 0, and this pathfinder never uses one twice.

Requests with a higher priority start first, and those with the same priority start in the order in which they were made. Every eighth search that starts is the oldest one waiting, so that low priorities are never left out.

The agent, the [table](VoxelPathfinder.md#i_table) and the baked library are used as they are now. Later changes of them only count for later requests. Voxels are read when the search gets there, so edits made meanwhile may or may not be part of the result.

If the terrain is freed or gets another [VoxelTerrain.stream](VoxelTerrain.md#i_stream) or [VoxelTerrain.generator](VoxelTerrain.md#i_generator), or if [terrain](VoxelPathfinder.md#i_terrain) is set to another one, all requests end with [VoxelPathResult.STATUS_CANCELLED](VoxelPathResult.md#i_STATUS_CANCELLED). If this node leaves the scene tree or is freed, they are cancelled without a signal.

If there is no terrain, mesher or agent, if a position is not finite, or if this node is not in the scene tree, an error is printed and 0 is returned.

This must be called from the main thread, like all methods about requests.

_Generated on Dec 30, 2026_
