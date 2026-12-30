# VoxelPathAgent

Inherits: [Resource](https://docs.godotengine.org/en/stable/classes/class_resource.html)

Size and abilities of something that searches a path.

## Description: 

Tells [VoxelPathfinder](VoxelPathfinder.md) how large an agent is, what it can do, which voxels it avoids, and how far it searches. One resource can be used by any number of agents and searches. Changes count for the next search.

An agent has the shape of a box. It covers whole voxels sideways, and stands in the middle of them: with a [width](VoxelPathAgent.md#i_width) up to 1 it is in the middle of a voxel, and with one up to 2 in the middle of 2x2 voxels. It walks in eight directions, and needs free space at both corners to walk diagonally.

Lengths are in voxels. Numbers out of range are limited to it, and NaN prints an error and changes nothing. [Resource.changed](https://docs.godotengine.org/en/stable/classes/class_resource.html#class-resource-signal-changed) is emitted when something really changed.

```
const GROUP_DOORS = 1

func create_villager() -> VoxelPathAgent:
	var agent := VoxelPathAgent.new()
	agent.width = 0.6
	agent.height = 1.8
	agent.can_climb = true
	# Goes through doors, but only if the way around is a lot longer
	agent.can_pass_closed = true
	agent.set_group_cost(GROUP_DOORS, 5.0)
	return agent
```

## Properties: 


Type                                                                      | Name                                               | Default 
------------------------------------------------------------------------- | -------------------------------------------------- | --------
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [can_climb](#i_can_climb)                          | false   
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [can_pass_closed](#i_can_pass_closed)              | false   
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [can_swim](#i_can_swim)                            | false   
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [height](#i_height)                                | 1.8     
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)      | [max_distance](#i_max_distance)                    | 32      
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [max_drop](#i_max_drop)                            | 3.0     
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [max_step_up](#i_max_step_up)                      | 0.5     
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)      | [max_vertical_distance](#i_max_vertical_distance)  | 16      
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)      | [max_visited_cells](#i_max_visited_cells)          | 20000   
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [width](#i_width)                                  | 0.6     
<p></p>

## Methods: 


Return                                                                    | Signature                                                                                                                                                                                                 
------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [get_group_cost](#i_get_group_cost) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group ) const                                                                                  
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)    | [is_group_allowed](#i_is_group_allowed) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group ) const                                                                              
[void](#)                                                                 | [set_group_allowed](#i_set_group_allowed) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) allowed )  
[void](#)                                                                 | [set_group_cost](#i_set_group_cost) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) cost )         
<p></p>

## Property Descriptions

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_can_climb"></span> **can_climb** = false

If enabled, the agent goes up and down voxels of [VoxelPathTable.KIND_CLIMBABLE](VoxelPathTable.md#i_KIND_CLIMBABLE), such as ladders.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_can_pass_closed"></span> **can_pass_closed** = false

If enabled, the agent goes through voxels of [VoxelPathTable.KIND_CLOSED](VoxelPathTable.md#i_KIND_CLOSED), such as doors. [VoxelPathResult.FLAG_PASSES_CLOSED](VoxelPathResult.md#i_FLAG_PASSES_CLOSED) tells where.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_can_swim"></span> **can_swim** = false

If enabled, the agent swims at the surface of voxels of [VoxelPathTable.KIND_LIQUID](VoxelPathTable.md#i_KIND_LIQUID). Otherwise it never touches them.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_height"></span> **height** = 1.8

Height of the agent, from 0.1 to 16 voxels.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_distance"></span> **max_distance** = 32

How far the path can go from its start along X and Z, from 1 to 256 voxels. This is a square area around the start.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_max_drop"></span> **max_drop** = 3.0

How far the agent can go down with one step, from 0 to 64 voxels.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_max_step_up"></span> **max_step_up** = 0.5

How far the agent can go up with one step, from 0 to 8 voxels. When it walks with [VoxelBoxMover](VoxelBoxMover.md), use the same height in [VoxelBoxMover.set_max_step_height](VoxelBoxMover.md#i_set_max_step_height).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_vertical_distance"></span> **max_vertical_distance** = 16

How far the path can go from its start up or down, from 1 to 256 voxels.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_max_visited_cells"></span> **max_visited_cells** = 20000

The search ends when it has looked at the steps from that many places, from 1 to 1000000. If the target can't be reached, all places within the distances are visited, so this limits how long such searches take. The target itself does not count.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_width"></span> **width** = 0.6

Size of the agent along X and Z, from 0.1 to 8 voxels.

## Method Descriptions

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_group_cost"></span> **get_group_cost**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group ) 

Gets the cost of a group. See [set_group_cost](VoxelPathAgent.md#i_set_group_cost).

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_group_allowed"></span> **is_group_allowed**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group ) 

Tells if the agent may use voxels of a group. See [set_group_allowed](VoxelPathAgent.md#i_set_group_allowed).

### [void](#)<span id="i_set_group_allowed"></span> **set_group_allowed**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) allowed ) 

If `false`, the agent neither touches voxels of that group nor stands on them. All groups from 0 to 31 are allowed by default. Groups are set with [VoxelPathTable.set_voxel_group](VoxelPathTable.md#i_set_voxel_group).

[b]Note:[/b] All voxels that got no other group are in group 0, also air. An agent that may not use group 0 can only be in voxels that have another one, so most of the time it finds no place to stand.

### [void](#)<span id="i_set_group_cost"></span> **set_group_cost**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) cost ) 

Sets by how much this agent multiplies the costs of voxels of a group, from 0.1 to 100. It is 1 by default for all groups from 0 to 31, and rounded to 1/1000. See [VoxelPathTable.set_voxel_cost](VoxelPathTable.md#i_set_voxel_cost) and [VoxelPathTable.set_voxel_group](VoxelPathTable.md#i_set_voxel_group). Other values print an error and change nothing.

_Generated on Dec 30, 2026_
