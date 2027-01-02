# VoxelBoxMover

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

## Description: 

Utility class allowing to reproduce simple move-and-slide logic using only voxel AABBs, similar to Minecraft physics. This class may only be used with terrains having a [VoxelMesherBlocky](VoxelMesherBlocky.md) or a [VoxelMesherCubes](VoxelMesherCubes.md). With [VoxelMesherBlocky](VoxelMesherBlocky.md), boxes are those of [VoxelBlockyModel.collision_aabbs](VoxelBlockyModel.md#i_collision_aabbs). With [VoxelMesherCubes](VoxelMesherCubes.md), every voxel with a color other than 0 is a cube.

Voxels that are not loaded, or outside of the bounds of the terrain, have the value 0. This is usually air, so boxes go through them. If the voxels are loaded in a lower level of detail, that is used instead. To prevent characters from falling through ground that is still loading, use [move_box](VoxelBoxMover.md#i_move_box) and check [VoxelBoxMoveResult.is_area_loaded](VoxelBoxMoveResult.md#i_is_area_loaded) before applying the motion.

Only voxels touched by the moving box are searched. If the collision boxes of a model reach out of their voxel, the part outside of it can be missed.

Store an instance of it within a member variable of your script, and use it within [Node._process](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-process) or [Node._physics_process](https://docs.godotengine.org/en/stable/classes/class_node.html#class-node-method-physics-process) (it works wherever you like).

```
var motion = Vector3(0, 0, -10 * delta) # Move forward
motion = _box_mover.get_motion(global_position, motion, aabb, terrain_node)
global_position += motion
```
Nothing is remembered between calls except the settings and [has_stepped_up](VoxelBoxMover.md#i_has_stepped_up), so one instance can move many boxes. To move many boxes in each frame, [move_boxes](VoxelBoxMover.md#i_move_boxes) needs only one call.

Boxes never turn: their sides are always those of the axes of the world. If the terrain is turned, [get_motion](VoxelBoxMover.md#i_get_motion), [move_box](VoxelBoxMover.md#i_move_box), [move_boxes](VoxelBoxMover.md#i_move_boxes) and [intersects](VoxelBoxMover.md#i_intersects) use a larger box that encloses the box in the space of the terrain, so it stops before it touches anything. [move_box_against](VoxelBoxMover.md#i_move_box_against) uses the exact shapes at any angle, for several terrains and volumes at once.

## Methods: 


Return                                                                        | Signature                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                
----------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
[int](https://docs.godotengine.org/en/stable/classes/class_int.html)          | [get_collision_mask](#i_get_collision_mask) ( ) const                                                                                                                                                                                                                                                                                                                                                                                                                                                    
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)      | [get_max_ground_angle](#i_get_max_ground_angle) ( ) const                                                                                                                                                                                                                                                                                                                                                                                                                                                
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)      | [get_max_step_height](#i_get_max_step_height) ( ) const                                                                                                                                                                                                                                                                                                                                                                                                                                                  
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)  | [get_motion](#i_get_motion) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) pos, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) motion, [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Node](https://docs.godotengine.org/en/stable/classes/class_node.html) terrain )                                                                                                                                       
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)        | [has_stepped_up](#i_has_stepped_up) ( ) const                                                                                                                                                                                                                                                                                                                                                                                                                                                            
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)        | [intersects](#i_intersects) ( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Object](https://docs.godotengine.org/en/stable/classes/class_object.html) terrain ) const                                                                                                                                                                                                                                                                                                    
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)        | [is_falling_step_climbing_enabled](#i_is_falling_step_climbing_enabled) ( ) const                                                                                                                                                                                                                                                                                                                                                                                                                        
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)        | [is_step_climbing_enabled](#i_is_step_climbing_enabled) ( ) const                                                                                                                                                                                                                                                                                                                                                                                                                                        
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)  | [move_box](#i_move_box) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) pos, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) motion, [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Node](https://docs.godotengine.org/en/stable/classes/class_node.html) terrain, [VoxelBoxMoveResult](VoxelBoxMoveResult.md) result )                                                                                       
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)  | [move_box_against](#i_move_box_against) ( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) pos, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) motion, [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Array](https://docs.godotengine.org/en/stable/classes/class_array.html) nodes, [VoxelBoxMoveResult](VoxelBoxMoveResult.md) result )                                                                       
[void](#)                                                                     | [move_boxes](#i_move_boxes) ( [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html) positions, [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html) motions, [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html) boxes, [Object](https://docs.godotengine.org/en/stable/classes/class_object.html) terrain, [VoxelBoxMoveBatch](VoxelBoxMoveBatch.md) batch )  
[void](#)                                                                     | [set_collision_mask](#i_set_collision_mask) ( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) mask )                                                                                                                                                                                                                                                                                                                                                                                
[void](#)                                                                     | [set_falling_step_climbing_enabled](#i_set_falling_step_climbing_enabled) ( [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled )                                                                                                                                                                                                                                                                                                                                             
[void](#)                                                                     | [set_max_ground_angle](#i_set_max_ground_angle) ( [float](https://docs.godotengine.org/en/stable/classes/class_float.html) radians )                                                                                                                                                                                                                                                                                                                                                                     
[void](#)                                                                     | [set_max_step_height](#i_set_max_step_height) ( [float](https://docs.godotengine.org/en/stable/classes/class_float.html) height )                                                                                                                                                                                                                                                                                                                                                                        
[void](#)                                                                     | [set_step_climbing_enabled](#i_set_step_climbing_enabled) ( [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled )                                                                                                                                                                                                                                                                                                                                                             
<p></p>

## Method Descriptions

### [int](https://docs.godotengine.org/en/stable/classes/class_int.html)<span id="i_get_collision_mask"></span> **get_collision_mask**( ) 

Gets the collision mask used to detect collidable voxels.

This collision mask is specific to this collision system, and is defined in [VoxelBlockyModel.collision_mask](VoxelBlockyModel.md#i_collision_mask).

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_max_ground_angle"></span> **get_max_ground_angle**( ) 

Gets the angle of the steepest ground for [move_box_against](VoxelBoxMover.md#i_move_box_against), in radians. See [set_max_ground_angle](VoxelBoxMover.md#i_set_max_ground_angle).

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_max_step_height"></span> **get_max_step_height**( ) 

Gets the maximum height of steps that can be climbed. See [set_max_step_height](VoxelBoxMover.md#i_set_max_step_height).

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_get_motion"></span> **get_motion**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) pos, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) motion, [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Node](https://docs.godotengine.org/en/stable/classes/class_node.html) terrain ) 

Given a motion vector, returns a modified vector telling you by how much to move your character. This is similar to [CharacterBody3D.move_and_slide](https://docs.godotengine.org/en/stable/classes/class_characterbody3d.html#class-characterbody3d-method-move-and-slide), except you have to apply the movement.

The box stops 0.001 voxels before obstacles. If it is already closer to something in its way, the result goes back up to that distance. Further than 16384 units from the origin, this distance becomes larger, because positions are less precise there (unless the engine is built with double precision).

See [set_step_climbing_enabled](VoxelBoxMover.md#i_set_step_climbing_enabled) for how steps are climbed. To know what the box touched, use [move_box](VoxelBoxMover.md#i_move_box).

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_has_stepped_up"></span> **has_stepped_up**( ) 

When step climbing is enabled, tells when the last call to [get_motion](VoxelBoxMover.md#i_get_motion), [move_box](VoxelBoxMover.md#i_move_box) or [move_box_against](VoxelBoxMover.md#i_move_box_against) caused climbing to occur. After [move_boxes](VoxelBoxMover.md#i_move_boxes), tells if any of the boxes climbed.

Climbing modifies the motion vector upwards so that the body is snapped on top of the step. With [set_falling_step_climbing_enabled](VoxelBoxMover.md#i_set_falling_step_climbing_enabled), a falling body lands on the edge of the step instead. This can have implications in character controller code, such as considering the character to be on the floor instead of having jumped.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_intersects"></span> **intersects**( [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Object](https://docs.godotengine.org/en/stable/classes/class_object.html) terrain ) 

Tests if an axis-aligned box intersects with any voxel collision box.

Note: due to floating point precision, you might get false positives when testing against boxes that are touching voxels bounds. If this is undesired, you might want to shrink your AABB slightly.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_falling_step_climbing_enabled"></span> **is_falling_step_climbing_enabled**( ) 

Tells if falling boxes can step onto edges. See [set_falling_step_climbing_enabled](VoxelBoxMover.md#i_set_falling_step_climbing_enabled).

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_step_climbing_enabled"></span> **is_step_climbing_enabled**( ) 

Tells if step climbing is enabled.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_move_box"></span> **move_box**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) pos, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) motion, [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Node](https://docs.godotengine.org/en/stable/classes/class_node.html) terrain, [VoxelBoxMoveResult](VoxelBoxMoveResult.md) result ) 

Returns the same motion as [get_motion](VoxelBoxMover.md#i_get_motion), and overwrites the result with what the box touched: if it is on ground and on which voxel, what was in its way, and how far it climbed. Create the result once and use it for all calls. See [VoxelBoxMoveResult](VoxelBoxMoveResult.md) for an example.

If the terrain is invalid or has no mesher, this prints an error, returns zero and clears the result.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_move_box_against"></span> **move_box_against**( [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) pos, [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html) motion, [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html) aabb, [Array](https://docs.godotengine.org/en/stable/classes/class_array.html) nodes, [VoxelBoxMoveResult](VoxelBoxMoveResult.md) result ) 

Moves a box against several nodes at once, at any angle and with the exact shapes of their collision boxes. `nodes` can have terrains and [VoxelVolume](VoxelVolume.md)s in any order. Returns by how much to move the box, and overwrites the result, which also tells on which node the box stands. Volumes that the box can't reach cost little, but it is faster to only pass those that are near.

The rules are those of [move_box](VoxelBoxMover.md#i_move_box): with one terrain that is not turned, and whose voxels are loaded, the results are the same. These things are different or new:

- Ground can be tilted, see [set_max_ground_angle](VoxelBoxMover.md#i_set_max_ground_angle). Boxes walk up and down on it with the same horizontal speed, and don't slide when they stand. They slide down on what is steeper.

- Voxels that are not loaded are a wall, but not ground. [VoxelBoxMoveResult.is_area_loaded](VoxelBoxMoveResult.md#i_is_area_loaded) tells if there were any. A box that starts in an area that is not loaded does not move.

- A box that starts inside of something is let out: up if that takes no more than the maximum step height, otherwise to the nearest free side. If there is none nearby, [VoxelBoxMoveResult.is_stuck](VoxelBoxMoveResult.md#i_is_stuck) is `true`. The part of such a box that is free can still move, so the box never gets deeper into anything. If nothing of it is free, it can move where it does not get deeper into any of the voxels it is in, and all others stop it.

- Sides of the result are those of the axes of the world.

- The distance to obstacles is 0.001 units of the world, not voxels. Only with a single node nearby that is not turned, it is in voxels as in [move_box](VoxelBoxMover.md#i_move_box).

- The maximum step height is in voxels of the node that is stepped on, and measured at a right angle to the ground the box comes from. With a height of 0.5, a box climbs 1 unit of a volume with a scale of 2, but only 0.25 units of a volume with a scale of 0.5, no matter which scale the ground below the box has.

Nodes that were freed, are not voxel nodes, have no mesher, or do not have the same scale on all axes print an error and are left out. If the mesher of a node is not supported, or if the position or the motion is not finite or too large to be searched, the box does not move and [VoxelBoxMoveResult.is_area_loaded](VoxelBoxMoveResult.md#i_is_area_loaded) is `false`.

A box that is wedged between two slopes that are both too steep to stand on does not count as being on ground.

### [void](#)<span id="i_move_boxes"></span> **move_boxes**( [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html) positions, [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html) motions, [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html) boxes, [Object](https://docs.godotengine.org/en/stable/classes/class_object.html) terrain, [VoxelBoxMoveBatch](VoxelBoxMoveBatch.md) batch ) 

Moves many boxes with one call, and overwrites the batch with the results. Each box gets the same results as with [move_box](VoxelBoxMover.md#i_move_box). Boxes don't collide with each other. Create the batch once and use it for all calls. See [VoxelBoxMoveBatch](VoxelBoxMoveBatch.md) for an example.

`positions` and `motions` have one entry per box. `boxes` has the position (relative to that of `positions`) and the size of each box in turn, like an [AABB](https://docs.godotengine.org/en/stable/classes/class_aabb.html). If all boxes are the same, it can have only these two entries.

All boxes are moved in the thread that makes the call.

If the sizes of the arrays don't match, or if the terrain is invalid or has no mesher, this prints an error and the arrays of the batch are empty. Having no boxes is not an error.

### [void](#)<span id="i_set_collision_mask"></span> **set_collision_mask**( [int](https://docs.godotengine.org/en/stable/classes/class_int.html) mask ) 

Sets the collision mask used to detect collidable voxels.

Only voxels sharing at least one bit between the masks will be detected.

This collision mask is specific to this collision system, and is defined in [VoxelBlockyModel.collision_mask](VoxelBlockyModel.md#i_collision_mask).

### [void](#)<span id="i_set_falling_step_climbing_enabled"></span> **set_falling_step_climbing_enabled**( [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled ) 

When enabled, a box that falls can step onto an edge it would just miss: one that the bottom of the box passes during the call, and that is not higher than the maximum step height above where the fall of this call ends. The box never ends higher than where it was before the call. Step climbing must be enabled too. This is off by default.

### [void](#)<span id="i_set_max_ground_angle"></span> **set_max_ground_angle**( [float](https://docs.godotengine.org/en/stable/classes/class_float.html) radians ) 

Sets the largest angle between the ground and the horizontal at which boxes can stand on it, in radians. What is steeper is a wall. The default is 45 degrees. It can't be more than 85 degrees. Only [move_box_against](VoxelBoxMover.md#i_move_box_against) uses it.

### [void](#)<span id="i_set_max_step_height"></span> **set_max_step_height**( [float](https://docs.godotengine.org/en/stable/classes/class_float.html) height ) 

Sets the maximum height that can be climbed like "stairs". The default is 0.5. With 0 or less, nothing is climbed. Steps higher than 1024 are never climbed.

The height is in voxels, so it scales with the terrain: if the terrain has a scale of 2, a height of 0.5 is 1 unit in the world. With several nodes, it is in voxels of the one that is stepped on, see [move_box_against](VoxelBoxMover.md#i_move_box_against).

### [void](#)<span id="i_set_step_climbing_enabled"></span> **set_step_climbing_enabled**( [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html) enabled ) 

When enabled, [get_motion](VoxelBoxMover.md#i_get_motion), [move_box](VoxelBoxMover.md#i_move_box), [move_boxes](VoxelBoxMover.md#i_move_boxes) and [move_box_against](VoxelBoxMover.md#i_move_box_against) will attempt to climb up small steps. This allows to implement Minecraft-like stairs. It works the same at any speed and number of calls per second.

A box climbs if a step is in the way of its horizontal motion, and if there is enough space for the box on top of it. Something in the way along an axis that has less than 5% of the horizontal motion does not count, so brushing along a wall does not climb it.

The box must be walking: either the motion has no vertical part, or it goes down and there is ground right below the box. So gravity has to be part of the motion if boxes should not climb in the air.

To stand on the edge of a step, the result can be up to 0.0015 voxels longer than the given motion.

There is only one climb per call. If the motion is longer than the depth of a step, the box stops at the next step. Split such motions into several calls.

_Generated on Jan 02, 2027_
