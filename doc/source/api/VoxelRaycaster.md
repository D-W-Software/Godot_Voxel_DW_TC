# VoxelRaycaster

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Finds the first voxel that a ray hits in several terrains and volumes.

## Description: 

With [VoxelTool.raycast](VoxelTool.md#i_raycast), a ray only looks at one node. This class takes a list of nodes and returns the nearest hit of all of them, for example to find the block the player looks at in a terrain with moving [VoxelVolume](VoxelVolume.md)s. Nodes can be moved, turned, and scaled, also differently on each axis.

It works with blocky voxels ([VoxelMesherBlocky](VoxelMesherBlocky.md)) and cubes ([VoxelMesherCubes](VoxelMesherCubes.md)). It uses voxels directly, so no colliders are needed.

```
var hit := VoxelRaycaster.cast_ray(camera.global_position, -camera.global_basis.z, [terrain, volume], 10.0)
if hit != null:
    print("Hit voxel ", hit.position, " of ", hit.node.name)
```

## Methods: 


Return                                       | Signature                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  
-------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[VoxelRaycastResult](VoxelRaycastResult.md)  | [cast_ray](#i_cast_ray) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) origin, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) direction, [Array](https://docs.godotengine.org/en/stable/classes/class_array.html) nodes, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) max_distance=10.0, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) collision_mask=4294967295 ) static 
<p></p>

## Method Descriptions

### [VoxelRaycastResult](VoxelRaycastResult.md)<span id="i_cast_ray"></span> **cast_ray**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) origin, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) direction, [Array](https://docs.godotengine.org/en/stable/classes/class_array.html) nodes, [float](https://docs.godotengine.org/en/stable/classes/class_float.html) max_distance=10.0, [int](https://docs.godotengine.org/en/stable/classes/class_int.html) collision_mask=4294967295 ) 

Returns the nearest hit of a ray in world space, or `null` if it hits nothing. [VoxelRaycastResult.node](VoxelRaycastResult.md#i_node) tells which node was hit. Positions in the result are voxels of that node, and the distance and the normal are in world space. Must be called from the main thread.

`nodes` can have any number of [VoxelTerrain](VoxelTerrain.md), [VoxelLodTerrain](VoxelLodTerrain.md) and [VoxelVolume](VoxelVolume.md) nodes, in any order. If hits are equally far, the first node of the list wins. Nodes that were freed, are not voxel nodes, or have another mesher (also if they have none) are left out, and one error is printed for the call.

`max_distance` is in world units if the length of `direction` is 1. Otherwise, it is multiplied by that length. The ray stops after about 10 million units, and in terrains also after about 10 million voxels.

`collision_mask` is used with blocky voxels. Only those that have a bit of it in [VoxelBlockyModel.collision_mask](VoxelBlockyModel.md#i_collision_mask) are hit.

The same rules as for [VoxelTool.raycast](VoxelTool.md#i_raycast) with blocky voxels apply:

- The voxel in which the ray starts is never hit, not even if its collision boxes are in front of the origin. The next voxel can be hit.

- Where a terrain is not loaded, there is nothing to hit, and the ray goes on behind it. A terrain that loads everything at once counts as loaded in all of its bounds.

- Collision boxes that are larger than their voxel are only found if the ray goes through the voxel itself. If they stick out of it by more than one voxel, they may be missed, or a hit that is farther away may be returned instead.

In volumes, voxels with the value 0 are air and are never hit. Volumes of which the ray doesn't touch the used box ([VoxelVolume.get_used_box](VoxelVolume.md#i_get_used_box)) cost very little, and so do parts of the ray outside of it. In terrains, every voxel along the ray is checked, until the nearest hit of a volume.

Nodes with a scale of 0 on an axis are never hit. For nodes outside of the scene tree, their own transform is used, without that of their parents.

_Generated on Jan 02, 2027_
