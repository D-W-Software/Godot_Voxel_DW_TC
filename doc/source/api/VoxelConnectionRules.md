# VoxelConnectionRules

Inherits: [Resource](https://docs.godotengine.org/en/stable/classes/class_resource.html)

Tells which voxels connect with each other.

## Description: 

Has settings for voxel IDs, for searches with [VoxelToolTerrain.find_connected_voxels](VoxelToolTerrain.md#i_find_connected_voxels). It only holds these settings, can be used for any number of searches, and can be saved as a resource.

Two voxels that touch connect if all of this is true:

- Both IDs belong, which means that they were added with [set_voxel](VoxelConnectionRules.md#i_set_voxel) or [set_voxels](VoxelConnectionRules.md#i_set_voxels). At first no ID belongs.

- Both connect on the side where they touch. For example, a torch on a floor only connects downwards, so it is found together with the floor, but nothing beside the torch is.

- Their groups connect. At first each group only connects with itself, and all voxels are in group 0.

```
# Two kinds of trees, whose leaves can touch without connecting
func make_tree_rules(trunk: int, leaves: int, other_leaves: int) -> VoxelConnectionRules:
	var rules := VoxelConnectionRules.new()
	rules.set_voxel(trunk, VoxelConnectionRules.SIDE_ALL, 0)
	rules.set_voxel(leaves, VoxelConnectionRules.SIDE_ALL, 1)
	rules.set_voxel(other_leaves, VoxelConnectionRules.SIDE_ALL, 2)
	# Both have the same kind of trunk
	rules.set_groups_connected(0, 1, true)
	rules.set_groups_connected(0, 2, true)
	return rules
```
Sides are those of the terrain. If a voxel can be turned, each turned version has its own ID, and needs its own sides.

Setters print an error and change nothing if a value is not in its range. [Resource.changed](https://docs.godotengine.org/en/stable/classes/class_resource.html#class-resource-signal-changed) is emitted when something really changed.

## Methods: 


Return                                                                  | Signature                                                                                                                                                                                                                                                                                         
----------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [are_groups_connected](#i_are_groups_connected) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_a, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_b ) const                                                                              
[void](#)                                                               | [clear](#i_clear) ( )                                                                                                                                                                                                                                                                             
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)    | [get_voxel_group](#i_get_voxel_group) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                                                                                                                           
[Side](VoxelConnectionRules.md#enumerations)                            | [get_voxel_sides](#i_get_voxel_sides) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                                                                                                                           
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)  | [has_voxel](#i_has_voxel) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) const                                                                                                                                                                                       
[void](#)                                                               | [remove_voxel](#i_remove_voxel) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id )                                                                                                                                                                                       
[void](#)                                                               | [set_groups_connected](#i_set_groups_connected) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_a, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_b, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) connected )  
[void](#)                                                               | [set_voxel](#i_set_voxel) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [Side](VoxelConnectionRules.md#enumerations) sides=SIDE_ALL (63), [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group=0 )                                             
[void](#)                                                               | [set_voxels](#i_set_voxels) ( [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) ids, [Side](VoxelConnectionRules.md#enumerations) sides=SIDE_ALL (63), [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group=0 )                
<p></p>

## Enumerations: 

enum **Side**: 

- <span id="i_SIDE_NEGATIVE_X"></span>**SIDE_NEGATIVE_X** = **1** --- The side towards negative X.
- <span id="i_SIDE_POSITIVE_X"></span>**SIDE_POSITIVE_X** = **2** --- The side towards positive X.
- <span id="i_SIDE_NEGATIVE_Y"></span>**SIDE_NEGATIVE_Y** = **4** --- The lower side.
- <span id="i_SIDE_POSITIVE_Y"></span>**SIDE_POSITIVE_Y** = **8** --- The upper side.
- <span id="i_SIDE_NEGATIVE_Z"></span>**SIDE_NEGATIVE_Z** = **16** --- The side towards negative Z.
- <span id="i_SIDE_POSITIVE_Z"></span>**SIDE_POSITIVE_Z** = **32** --- The side towards positive Z.
- <span id="i_SIDE_ALL"></span>**SIDE_ALL** = **63** --- All six sides.


## Method Descriptions

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_are_groups_connected"></span> **are_groups_connected**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_a, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_b ) 

Tells if voxels of these groups connect.

### [void](#)<span id="i_clear"></span> **clear**( ) 

Removes all voxel IDs, and lets each group only connect with itself again.

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_voxel_group"></span> **get_voxel_group**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Gets the group of a voxel ID. It is 0 if the ID does not belong.

### [Side](VoxelConnectionRules.md#enumerations)<span id="i_get_voxel_sides"></span> **get_voxel_sides**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Gets the sides through which a voxel ID connects. It is 0 if the ID does not belong.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_has_voxel"></span> **has_voxel**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Tells if a voxel ID belongs.

### [void](#)<span id="i_remove_voxel"></span> **remove_voxel**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id ) 

Makes a voxel ID not belong anymore.

### [void](#)<span id="i_set_groups_connected"></span> **set_groups_connected**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_a, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group_b, [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) connected ) 

Sets if voxels of these groups connect, in both directions. Groups go from 0 to 31. Both can be the same: if it does not connect with itself, its voxels only connect with those of other groups.

### [void](#)<span id="i_set_voxel"></span> **set_voxel**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) id, [Side](VoxelConnectionRules.md#enumerations) sides=SIDE_ALL (63), [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group=0 ) 

Makes a voxel ID belong, and sets through which sides it connects and its group. IDs go from 0 to 65535, and groups from 0 to 31. If the ID belongs already, its sides and group are replaced.

Without sides, a voxel is only found if the search starts there.

### [void](#)<span id="i_set_voxels"></span> **set_voxels**( [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html) ids, [Side](VoxelConnectionRules.md#enumerations) sides=SIDE_ALL (63), [int](https://docs.godotengine.org/en/stable/classes/class_int.html) group=0 ) 

Same as [set_voxel](VoxelConnectionRules.md#i_set_voxel) for several IDs at once. If one of them is not valid, none is set.

_Generated on Jan 01, 2027_
