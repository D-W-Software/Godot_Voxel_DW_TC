# VoxelBoxMoveResult

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Tells what a box touched when it was moved with [VoxelBoxMover.move_box](VoxelBoxMover.md#i_move_box) or [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against).

## Description: 

Create it once and give it to each call of [VoxelBoxMover.move_box](VoxelBoxMover.md#i_move_box) or [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against), which overwrites everything in it. This way, no object is created for each move. It can be used for any number of boxes, one after the other.

```
var _box_mover := VoxelBoxMover.new()
var _move_result := VoxelBoxMoveResult.new()

func _physics_process(delta: float) -> void:
	_velocity.y -= GRAVITY * delta
	var motion := _box_mover.move_box(global_position, _velocity * delta, BOX, terrain, _move_result)
	if not _move_result.is_area_loaded():
		# Wait for the ground to load
		_velocity = Vector3.ZERO
		return
	global_position += motion

	if _move_result.is_on_ground() or _move_result.is_on_ceiling():
		_velocity.y = 0.0
	if _move_result.is_on_ground():
		var voxel_tool := terrain.get_voxel_tool()
		voxel_tool.channel = VoxelBuffer.CHANNEL_TYPE
		play_step_sound(voxel_tool.get_voxel(_move_result.get_ground_voxel()))
	if _move_result.get_blocked_sides() & VoxelBoxMoveResult.SIDE_POSITIVE_X:
		print("There is a wall towards positive X")
```
After [VoxelBoxMover.move_box](VoxelBoxMover.md#i_move_box), up, down and sides are those of the terrain. After [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against), they are those of the world. This only makes a difference if the terrain is rotated.

All values are 0 or `false` before the first move, and if the box could not be moved because of an error.

## Methods: 


Return                                                                          | Signature                                               
------------------------------------------------------------------------------- | --------------------------------------------------------
[Side](VoxelBoxMoveResult.md#enumerations)                                      | [get_blocked_sides](#i_get_blocked_sides) ( ) const     
[float](https://docs.godotengine.org/en/stable/classes/class_float.html)        | [get_climbed_height](#i_get_climbed_height) ( ) const   
[Object](https://docs.godotengine.org/en/stable/classes/class_object.html)      | [get_ground_node](#i_get_ground_node) ( ) const         
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)    | [get_ground_normal](#i_get_ground_normal) ( ) const     
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)    | [get_ground_position](#i_get_ground_position) ( ) const 
[Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)  | [get_ground_voxel](#i_get_ground_voxel) ( ) const       
[Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)    | [get_motion](#i_get_motion) ( ) const                   
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [is_area_loaded](#i_is_area_loaded) ( ) const           
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [is_on_ceiling](#i_is_on_ceiling) ( ) const             
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [is_on_ground](#i_is_on_ground) ( ) const               
[bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)          | [is_stuck](#i_is_stuck) ( ) const                       
<p></p>

## Enumerations: 

enum **Side**: 

- <span id="i_SIDE_NEGATIVE_X"></span>**SIDE_NEGATIVE_X** = **1** --- The side towards negative X.
- <span id="i_SIDE_POSITIVE_X"></span>**SIDE_POSITIVE_X** = **2** --- The side towards positive X.
- <span id="i_SIDE_NEGATIVE_Y"></span>**SIDE_NEGATIVE_Y** = **4** --- The bottom.
- <span id="i_SIDE_POSITIVE_Y"></span>**SIDE_POSITIVE_Y** = **8** --- The top.
- <span id="i_SIDE_NEGATIVE_Z"></span>**SIDE_NEGATIVE_Z** = **16** --- The side towards negative Z.
- <span id="i_SIDE_POSITIVE_Z"></span>**SIDE_POSITIVE_Z** = **32** --- The side towards positive Z.


## Method Descriptions

### [Side](VoxelBoxMoveResult.md#enumerations)<span id="i_get_blocked_sides"></span> **get_blocked_sides**( ) 

Gets the sides of the box on which the motion was shortened because something was in the way, as a combination of [Side](VoxelBoxMoveResult.md#enumerations) flags. Sides are those of the axes of the terrain, or of the world after [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against). A wall at an angle can block two sides at once.

A step that was climbed does not count. Standing on the ground only counts if the motion goes down, for example because of gravity.

### [float](https://docs.godotengine.org/en/stable/classes/class_float.html)<span id="i_get_climbed_height"></span> **get_climbed_height**( ) 

Gets how far the box climbed up a step, in world units. It is 0 if the box did not climb. This can be used to move a camera up smoothly.

If the box was falling (see [VoxelBoxMover.set_falling_step_climbing_enabled](VoxelBoxMover.md#i_set_falling_step_climbing_enabled)), this is the height above where the fall would have ended without the step.

It can also be 0 after a climb, if the box went over something and came down to the same height again. [VoxelBoxMover.has_stepped_up](VoxelBoxMover.md#i_has_stepped_up) is `true` in that case too.

### [Object](https://docs.godotengine.org/en/stable/classes/class_object.html)<span id="i_get_ground_node"></span> **get_ground_node**( ) 

Gets the terrain or [VoxelVolume](VoxelVolume.md) that carries the box. It is `null` if the box is not on ground, or if the node was freed since the move.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_get_ground_normal"></span> **get_ground_normal**( ) 

Gets the direction in which the ground faces, in world space. It has a length of 1. Without ground, it is zero: check [is_on_ground](VoxelBoxMoveResult.md#i_is_on_ground) first. After [VoxelBoxMover.move_box](VoxelBoxMover.md#i_move_box), it is the direction up of the terrain.

If the box stands on an edge or a corner of something turned, this is the direction of the plane that separates the two, and not that of a side of the voxel.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_get_ground_position"></span> **get_ground_position**( ) 

Gets the point on the ground nearest to the middle of the bottom of the box, in world space. It is on top of the collision box that carries the moved box. Without ground, it is zero: check [is_on_ground](VoxelBoxMoveResult.md#i_is_on_ground) first.

### [Vector3i](https://docs.godotengine.org/en/stable/classes/class_vector3i.html)<span id="i_get_ground_voxel"></span> **get_ground_voxel**( ) 

Gets the position of the voxel that carries the box, in the space of the terrain or volume (see [get_ground_node](VoxelBoxMoveResult.md#i_get_ground_node)). It can be used with [VoxelTool](VoxelTool.md). Without ground, it is zero: check [is_on_ground](VoxelBoxMoveResult.md#i_is_on_ground) first.

If several voxels carry the box, this is the one with the collision box horizontally nearest to the middle of the bottom of the box. On a slope, that is the one straight below the middle, even if the box only touches others. If they are at the same distance, it is the one with the smallest Z, then X, then Y.

### [Vector3](https://docs.godotengine.org/en/stable/classes/class_vector3.html)<span id="i_get_motion"></span> **get_motion**( ) 

Gets by how much to move the box, in world space. This is what [VoxelBoxMover.move_box](VoxelBoxMover.md#i_move_box) or [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against) returned.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_area_loaded"></span> **is_area_loaded**( ) 

Tells if all voxels searched for the move are loaded (in full detail, if the terrain has several levels of detail). Voxels that are not loaded don't stop the box in [VoxelBoxMover.move_box](VoxelBoxMover.md#i_move_box), see [VoxelBoxMover](VoxelBoxMover.md). In [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against) they do. This can be used to hold a box until its ground is loaded.

The search covers the box, its motion and a small distance around them, and also the maximum step height above them if climbing steps is enabled. Outside of the bounds of the terrain there is nothing to load, so that counts as loaded.

It is also `false` if nothing could be searched, because the position or the motion is not finite, because the motion begins or ends in the terrain but is too long for 32-bit voxel coordinates, or because the mesher of the terrain is not supported.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_on_ceiling"></span> **is_on_ceiling**( ) 

Tells if something above shortened the motion. This is the same as testing [get_blocked_sides](VoxelBoxMoveResult.md#i_get_blocked_sides) for [SIDE_POSITIVE_Y](VoxelBoxMoveResult.md#i_SIDE_POSITIVE_Y).

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_on_ground"></span> **is_on_ground**( ) 

Tells if something carries the box at the end of the motion: the bottom of the box is within 0.002 voxels above a collision box (two times the distance that [VoxelBoxMover.get_motion](VoxelBoxMover.md#i_get_motion) keeps, which is larger far from the origin). The motion does not have to go down for this.

After [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against), tilted ground counts too, up to [VoxelBoxMover.set_max_ground_angle](VoxelBoxMover.md#i_set_max_ground_angle). The distance is then measured at a right angle to it, in world units.

It is `false` if the box moved up, unless it climbed a step. So it is `false` as soon as the box jumps, even if it is still close to the ground.

### [bool](https://docs.godotengine.org/en/stable/classes/class_bool.html)<span id="i_is_stuck"></span> **is_stuck**( ) 

Tells if the box was inside of something before the move, and there was no free place near it. Only [VoxelBoxMover.move_box_against](VoxelBoxMover.md#i_move_box_against) finds this out, otherwise it is always `false`.

The box can still move as far as the part of it that is free. It is not stuck anymore as soon as it reaches a free place, or if the voxels around it are removed.

_Generated on Jan 02, 2027_
