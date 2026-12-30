# VoxelPathTable

Inherits: [Resource](https://docs.godotengine.org/en/stable/classes/class_resource.html)

Tells what each voxel ID means for agents that search a path.

## Description: 

Has settings for each voxel ID, for terrains with [VoxelMesherBlocky](VoxelMesherBlocky.md). Only IDs that need something special have to be set: the others are solid if their model has collision boxes, liquid if they are a fluid, and open otherwise (see [KIND_AUTO](VoxelPathTable.md#i_KIND_AUTO)). It only holds these settings, and can be saved as a resource.

```
# Voxel IDs, which are indices of the models in the library
const DIRT_PATH = 2
const LADDER = 3
const FENCE = 4
const DOOR = 5
const CACTUS = 6
const LAVA = 7

const GROUP_DOORS = 1

func create_path_table() -> VoxelPathTable:
	var table := VoxelPathTable.new()

	# Walking on it costs half as much, so agents make a detour to use it
	table.set_voxel_cost(DIRT_PATH, 0.5)

	table.set_voxel_kind(LADDER, VoxelPathTable.KIND_CLIMBABLE)

	# Its collision box is higher than a voxel, so that nobody jumps over it
	table.set_voxel_kind(FENCE, VoxelPathTable.KIND_CLOSED)

	# Has its own group, so that each agent can have its own cost for doors
	table.set_voxel_kind(DOOR, VoxelPathTable.KIND_CLOSED)
	table.set_voxel_group(DOOR, GROUP_DOORS)

	# Better keep a distance
	table.set_voxel_nearby_cost(CACTUS, 4.0)

	table.set_voxel_kind(LAVA, VoxelPathTable.KIND_FORBIDDEN)
	return table
```
Collision boxes are those of [VoxelBlockyModel.collision_aabbs](VoxelBlockyModel.md#i_collision_aabbs). Only [VoxelBlockyModelCube](VoxelBlockyModelCube.md) has one by default, so models with a mesh are open until they get boxes or another kind. Changes of models count after [VoxelBlockyLibraryBase.bake](VoxelBlockyLibraryBase.md#i_bake).

Boxes are cut off at the voxel they belong to, because [VoxelBoxMover](VoxelBoxMover.md) too only looks at the voxels that a box touches. Voxels with taller boxes, such as fences, should be [KIND_CLOSED](VoxelPathTable.md#i_KIND_CLOSED). Positions of boxes are rounded to 1/4096 of a voxel, and costs to 1/1000.

With [VoxelMesherCubes](VoxelMesherCubes.md), every voxel that has a color other than 0 is a solid cube with a cost of 1, and the settings are not used. Other meshers are not supported.

Setters print an error and change nothing if a value is not in its range. [Resource.changed](https://docs.godotengine.org/en/stable/classes/class_resource.html#class-resource-signal-changed) is emitted when something really changed.

Set it as [VoxelPathfinder.table](VoxelPathfinder.md#i_table) to use it. [VoxelPathAgent](VoxelPathAgent.md) tells what the agent can do.

## Properties: 


Type                                                                  | Name                                 | Default    
--------------------------------------------------------------------- | ------------------------------------ | -----------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)  | [collision_mask](#i_collision_mask)  | 4294967295 
<p></p>

## Methods: 


Return                                                                    | Signature                                                                                                                                                                                                     
------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[void](#)                                                                 | [clear](#i_clear) ( )                                                                                                                                                                                         
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [get_voxel_cost](#i_get_voxel_cost) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                                         
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)      | [get_voxel_group](#i_get_voxel_group) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                                       
[Kind](VoxelPathTable.md#enumerations)                                    | [get_voxel_kind](#i_get_voxel_kind) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                                         
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)  | [get_voxel_nearby_cost](#i_get_voxel_nearby_cost) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                           
[void](#)                                                                 | [set_voxel_cost](#i_set_voxel_cost) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) cost )                
[void](#)                                                                 | [set_voxel_group](#i_set_voxel_group) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group )                 
[void](#)                                                                 | [set_voxel_kind](#i_set_voxel_kind) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [Kind](VoxelPathTable.md#enumerations) kind )                                                  
[void](#)                                                                 | [set_voxel_nearby_cost](#i_set_voxel_nearby_cost) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) cost )  
<p></p>

## Enumerations: 

enum **Kind**: 

- <span id="i_KIND_AUTO"></span>**KIND_AUTO** = **0** --- Solid if the model has collision boxes, liquid if it is a [VoxelBlockyModelFluid](VoxelBlockyModelFluid.md) without boxes, and open otherwise. IDs without a model are open.
- <span id="i_KIND_OPEN"></span>**KIND_OPEN** = **1** --- No obstacle and no ground. Its collision boxes are ignored.
- <span id="i_KIND_SOLID"></span>**KIND_SOLID** = **2** --- An obstacle, and ground to stand on. It has the shape of its collision boxes, or is a full cube if it has none.
- <span id="i_KIND_CLIMBABLE"></span>**KIND_CLIMBABLE** = **3** --- Holds agents that can climb. If it has collision boxes, they still are obstacles and ground.
- <span id="i_KIND_LIQUID"></span>**KIND_LIQUID** = **4** --- Only for agents that can swim. If it has collision boxes, they still are obstacles and ground.
- <span id="i_KIND_CLOSED"></span>**KIND_CLOSED** = **5** --- A full cube that nobody stands on, such as a fence or a shut door. Agents that may pass closed voxels go through it as if it was open.
- <span id="i_KIND_FORBIDDEN"></span>**KIND_FORBIDDEN** = **6** --- A full cube that agents never touch and never stand on.


## Property Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_collision_mask"></span> **collision_mask** = 4294967295

Only collision boxes of models with at least one of these bits in [VoxelBlockyModel.collision_mask](VoxelBlockyModel.md#i_collision_mask) count, as with [VoxelBoxMover.set_collision_mask](VoxelBoxMover.md#i_set_collision_mask). Other models are treated as if they had no boxes: with [KIND_AUTO](VoxelPathTable.md#i_KIND_AUTO) they are open or liquid, and with [KIND_SOLID](VoxelPathTable.md#i_KIND_SOLID) they are a full cube.

## Method Descriptions

### [void](#)<span id="i_clear"></span> **clear**( ) 

Gives all voxel IDs their default settings. [collision_mask](VoxelPathTable.md#i_collision_mask) stays as it is.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_voxel_cost"></span> **get_voxel_cost**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Gets the cost of a voxel ID. See [set_voxel_cost](VoxelPathTable.md#i_set_voxel_cost).

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_voxel_group"></span> **get_voxel_group**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Gets the group of a voxel ID. See [set_voxel_group](VoxelPathTable.md#i_set_voxel_group).

### [Kind](VoxelPathTable.md#enumerations)<span id="i_get_voxel_kind"></span> **get_voxel_kind**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Gets the kind that was set for a voxel ID. This is [KIND_AUTO](VoxelPathTable.md#i_KIND_AUTO) if none was set, and not the kind that follows from the model.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_voxel_nearby_cost"></span> **get_voxel_nearby_cost**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Gets the nearby cost of a voxel ID. See [set_voxel_nearby_cost](VoxelPathTable.md#i_set_voxel_nearby_cost).

### [void](#)<span id="i_set_voxel_cost"></span> **set_voxel_cost**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) cost ) 

Sets by how much to multiply the length of steps onto or through a voxel, from 0.1 to 100. It is 1 by default. The cost is rounded to 1/1000. IDs go from 0 to 65535.

### [void](#)<span id="i_set_voxel_group"></span> **set_voxel_group**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group ) 

Sets the group of a voxel ID, from 0 to 31. It is 0 by default. Groups are for voxels that some agents treat differently: an agent can have its own cost for each group, or refuse it. IDs go from 0 to 65535.

### [void](#)<span id="i_set_voxel_kind"></span> **set_voxel_kind**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [Kind](VoxelPathTable.md#enumerations) kind ) 

Sets what a voxel ID is. It is [KIND_AUTO](VoxelPathTable.md#i_KIND_AUTO) by default. IDs go from 0 to 65535, and don't need to have a model.

### [void](#)<span id="i_set_voxel_nearby_cost"></span> **set_voxel_nearby_cost**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) cost ) 

Sets the cost that is added to steps into cells beside a voxel, from 0 to 100. It is 0 by default. With it, agents keep a distance to dangerous voxels if there is another way. The cost is rounded to 1/1000. IDs go from 0 to 65535.

_Generated on Dec 30, 2026_
