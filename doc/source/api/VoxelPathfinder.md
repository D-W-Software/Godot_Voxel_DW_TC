# VoxelPathfinder

Inherits: [Node](https://docs.godotengine.org/en/stable/classes/class_node.html)

Searches paths through a terrain, for agents of any size.

## Description: 

Finds the cheapest path an agent can take through the voxels of a [VoxelTerrain](VoxelTerrain.md), or the path to the nearest place it can reach. The terrain must have a [VoxelMesherBlocky](VoxelMesherBlocky.md) or a [VoxelMesherCubes](VoxelMesherCubes.md). What voxels mean is told by their collision boxes and by the [table](VoxelPathfinder.md#i_table). What the agent can do is told by a [VoxelPathAgent](VoxelPathAgent.md).

Voxels are read from memory, or from the generator if they are loaded but were never changed. No physics, meshes, viewers or cameras are needed, so this also works on servers. Voxels that are not loaded, or outside of the bounds of the terrain, can't be passed.

[b]Positions[/b] are those of the feet, which is the middle of the bottom of the agent. They are in the space of the terrain, in voxels, as in [VoxelTool](VoxelTool.md). If the terrain was moved, rotated or scaled, convert them with [Node3D.to_local](https://docs.godotengine.org/en/stable/classes/class_node3d.html#class-node3d-method-to-local) and [Node3D.to_global](https://docs.godotengine.org/en/stable/classes/class_node3d.html#class-node3d-method-to-global) of the terrain.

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

Models with a mesh have no collision boxes by default. Agents go through them and can't stand on them, until the models get [VoxelBlockyModel.collision_aabbs](VoxelBlockyModel.md#i_collision_aabbs) or a kind in the [table](VoxelPathfinder.md#i_table).

[VoxelLodTerrain](VoxelLodTerrain.md) is not supported.

## Properties: 


Type                                 | Name                   | Default 
------------------------------------ | ---------------------- | --------
[VoxelPathTable](VoxelPathTable.md)  | [table](#i_table)      |         
[VoxelTerrain](VoxelTerrain.md)      | [terrain](#i_terrain)  |         
<p></p>

## Methods: 


Return                                 | Signature                                                                                                                                                                                                                                    
-------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[VoxelPathResult](VoxelPathResult.md)  | [find_path](#i_find_path) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) from, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) to, [VoxelPathAgent](VoxelPathAgent.md) agent )  
<p></p>

## Property Descriptions

### [VoxelPathTable](VoxelPathTable.md)<span id="i_table"></span> **table**

Tells what each voxel ID means. Without it, all have [VoxelPathTable.KIND_AUTO](VoxelPathTable.md#i_KIND_AUTO). It is only used with [VoxelMesherBlocky](VoxelMesherBlocky.md). Changes count for the next search.

### [VoxelTerrain](VoxelTerrain.md)<span id="i_terrain"></span> **terrain**

The terrain to search in. This is `null` if it was freed.

## Method Descriptions

### [VoxelPathResult](VoxelPathResult.md)<span id="i_find_path"></span> **find_path**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) from, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) to, [VoxelPathAgent](VoxelPathAgent.md) agent ) 

Searches the cheapest path between two positions, and returns when it is done. A long search can take several milliseconds, so this is meant for tools, tests and single searches.

The agent starts and ends in the middle of the voxels it covers. The nearest place to stand is used for both positions, up to [VoxelPathAgent.max_step_up](VoxelPathAgent.md#i_max_step_up) above and [VoxelPathAgent.max_drop](VoxelPathAgent.md#i_max_drop) below them (at least 0.1 voxels). If the agent stands on an edge at the start, this can be the voxel beside it. If the agent can't stand at the target, the path leads to the place nearest to it.

The same voxels, settings and positions always give the same path. If several paths cost the same, one that was found first is used.

The result is never `null`. If there is no terrain, mesher or agent, or if a position is not finite, an error is printed and the status is [VoxelPathResult.STATUS_CANCELLED](VoxelPathResult.md#i_STATUS_CANCELLED).

This can be called from any thread, also by several at once, as long as the properties of this node don't change and the terrain is not freed. Voxels can be changed meanwhile: each block of 16x16x16 voxels is read once, when the search gets there.

_Generated on Dec 30, 2026_
