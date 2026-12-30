# VoxelPathResult

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Path found by a [VoxelPathfinder](VoxelPathfinder.md).

## Description: 

Tells if a path was found, where it goes and how the agent gets from point to point. All positions and boxes are in the space of the terrain, in voxels.

```
# Opens doors along a path. `open_door` is a function of the project.
func open_doors(result: VoxelPathResult) -> void:
	var points := result.get_points()
	var actions := result.get_actions()
	for i in range(1, points.size()):
		if actions[i] & VoxelPathResult.FLAG_PASSES_CLOSED:
			open_door(points[i - 1], points[i])
		if actions[i] & VoxelPathResult.ACTION_MASK == VoxelPathResult.ACTION_CLIMB:
			print("Climbs to ", points[i])
```

## Methods: 


Return                                                                                              | Signature                                                     
--------------------------------------------------------------------------------------------------- | --------------------------------------------------------------
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)      | [get_actions](#i_get_actions) ( ) const                       
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)                            | [get_cost](#i_get_cost) ( ) const                             
[AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)                              | [get_path_box](#i_get_path_box) ( ) const                     
[PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)  | [get_points](#i_get_points) ( ) const                         
[AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)                              | [get_searched_box](#i_get_searched_box) ( ) const             
[Status](VoxelPathResult.md#enumerations)                                                           | [get_status](#i_get_status) ( ) const                         
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)                                | [get_visited_cell_count](#i_get_visited_cell_count) ( ) const 
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)                              | [is_partial](#i_is_partial) ( ) const                         
<p></p>

## Enumerations: 

enum **Status**: 

- <span id="i_STATUS_FOUND"></span>**STATUS_FOUND** = **0** --- The path leads to the target.
- <span id="i_STATUS_PARTIAL"></span>**STATUS_PARTIAL** = **1** --- The target can't be reached. The path leads to the place nearest to it.
- <span id="i_STATUS_LIMIT"></span>**STATUS_LIMIT** = **2** --- The target was not reached, and one of the limits ended the search or kept it from a step: those of the [VoxelPathAgent](VoxelPathAgent.md), or 1024 blocks of 16x16x16 voxels. The path leads to the place nearest to the target among those that were visited.
- <span id="i_STATUS_NO_START"></span>**STATUS_NO_START** = **3** --- There is no place to stand at the start. There is no path.
- <span id="i_STATUS_CANCELLED"></span>**STATUS_CANCELLED** = **4** --- The search could not be started or was stopped. There is no path.

enum **Action**: 

- <span id="i_ACTION_WALK"></span>**ACTION_WALK** = **0** --- Walks at about the same height. It can also go down by up to [VoxelPathAgent.max_step_up](VoxelPathAgent.md#i_max_step_up).
- <span id="i_ACTION_STEP_UP"></span>**ACTION_STEP_UP** = **1** --- Walks to a place that is higher.
- <span id="i_ACTION_DROP"></span>**ACTION_DROP** = **2** --- Walks off an edge and falls, by more than [VoxelPathAgent.max_step_up](VoxelPathAgent.md#i_max_step_up).
- <span id="i_ACTION_CLIMB"></span>**ACTION_CLIMB** = **3** --- Climbs up, down or sideways.
- <span id="i_ACTION_SWIM"></span>**ACTION_SWIM** = **4** --- Swims at the surface of a liquid, or from there to ground beside it.


## Constants: 

- <span id="i_ACTION_MASK"></span>**ACTION_MASK** = **15** --- The bits of [get_actions](VoxelPathResult.md#i_get_actions) that have the [Action](VoxelPathResult.md#enumerations).
- <span id="i_FLAG_PASSES_CLOSED"></span>**FLAG_PASSES_CLOSED** = **16** --- Added to an action if the agent touches a voxel of [VoxelPathTable.KIND_CLOSED](VoxelPathTable.md#i_KIND_CLOSED) on the way to that point or there, such as a door that has to be opened. It is not added for voxels it already touched at the point before.

## Method Descriptions

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_actions"></span> **get_actions**( ) 

Gets how each point is reached from the one before. The first one, where the path starts, is [ACTION_WALK](VoxelPathResult.md#i_ACTION_WALK). Each value is an [Action](VoxelPathResult.md#enumerations), and can have [FLAG_PASSES_CLOSED](VoxelPathResult.md#i_FLAG_PASSES_CLOSED) added. Use [ACTION_MASK](VoxelPathResult.md#i_ACTION_MASK) to get the action alone.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_cost"></span> **get_cost**( ) 

Gets the cost of the path. It is its length in voxels, sideways plus up and down, where each step is multiplied with the costs of the voxels it leads to, and nearby costs are added. See [VoxelPathTable](VoxelPathTable.md).

### [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)<span id="i_get_path_box"></span> **get_path_box**( ) 

Gets a box with all voxels the path itself depends on. If voxels are changed outside of it, the path can still be used, but there may be a better one. It has no size if there is no path.

### [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)<span id="i_get_points"></span> **get_points**( ) 

Gets the positions of the feet, which is the middle of the bottom of the agent, from the start to the end. The first one is where the agent stands in the middle of its voxels, not the exact position the search was started with. If the path is partial, it ends at the place nearest to the target. It is empty with [STATUS_NO_START](VoxelPathResult.md#i_STATUS_NO_START) and [STATUS_CANCELLED](VoxelPathResult.md#i_STATUS_CANCELLED).

### [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html)<span id="i_get_searched_box"></span> **get_searched_box**( ) 

Gets a box with all voxels that can have changed the result. If voxels are only changed outside of it, the same search gives the same result again.

### [Status](VoxelPathResult.md#enumerations)<span id="i_get_status"></span> **get_status**( ) 

Gets if the target was reached, and why not.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_visited_cell_count"></span> **get_visited_cell_count**( ) 

Gets how many places the search looked at. The time it takes grows with it. See [VoxelPathAgent.max_visited_cells](VoxelPathAgent.md#i_max_visited_cells).

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_partial"></span> **is_partial**( ) 

Tells if there is a path that does not reach the target. This is so with [STATUS_PARTIAL](VoxelPathResult.md#i_STATUS_PARTIAL) and [STATUS_LIMIT](VoxelPathResult.md#i_STATUS_LIMIT).

_Generated on Dec 30, 2026_
