# VoxelRaycastResult

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Result of a raycast performed with [VoxelTool.raycast](VoxelTool.md#i_raycast) or [VoxelRaycaster.cast_ray](VoxelRaycaster.md#i_cast_ray)

## Properties: 


Type                                                                            | Name                                       | Default           
------------------------------------------------------------------------------- | ------------------------------------------ | ------------------
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)        | [distance](#i_distance)                    | 0.0               
[VoxelNode](VoxelNode.md)                                                       | [node](#i_node)                            |                   
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)    | [normal](#i_normal)                        | Vector3(0, 0, 0)  
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)  | [position](#i_position)                    | Vector3i(0, 0, 0) 
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)  | [previous_position](#i_previous_position)  | Vector3i(0, 0, 0) 
<p></p>

## Property Descriptions

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_distance"></span> **distance** = 0.0

Distance between the origin of the ray and the surface that was hit, in world units (the scale of the terrain is taken into account). With blocky voxels, it is measured to the collision box that was hit rather than to the cube of the voxel.

### [VoxelNode](VoxelNode.md)<span id="i_node"></span> **node**

Node that was hit by [VoxelRaycaster.cast_ray](VoxelRaycaster.md#i_cast_ray). `null` if it was freed since then, and in results of [VoxelTool.raycast](VoxelTool.md#i_raycast).

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_normal"></span> **normal** = Vector3(0, 0, 0)

Unit vector pointing away from the surface that was hit.

This is only available if [VoxelTool](VoxelTool.md) was configured to compute normals. See [VoxelTool.set_raycast_normal_enabled](VoxelTool.md#i_set_raycast_normal_enabled).

With blocky voxels, this normal will be based on collision boxes rather than the mesh.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_position"></span> **position** = Vector3i(0, 0, 0)

Integer position of the voxel that was hit. In a blocky game, this would be the position of the voxel to interact with.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_previous_position"></span> **previous_position** = Vector3i(0, 0, 0)

Integer position of the previous voxel along the ray before the final hit. In a blocky game, this would be the position of the voxel to place on top of the pointed one. In a [VoxelVolume](VoxelVolume.md), it can be outside of the used box.

_Generated on Jan 01, 2027_
