# VoxelBoxMoveBatch

Inherits: [RefCounted](https://docs.godotengine.org/en/stable/classes/class_refcounted.html)

Tells what many boxes touched when they were moved with [VoxelBoxMover.move_boxes](VoxelBoxMover.md#i_move_boxes).

## Description: 

Create it once and give it to each call of [VoxelBoxMover.move_boxes](VoxelBoxMover.md#i_move_boxes), which overwrites everything in it. Each array has the results of all boxes, in the order in which the boxes were given. They are the same as those of [VoxelBoxMoveResult](VoxelBoxMoveResult.md).

```
var _box_mover := VoxelBoxMover.new()
var _batch := VoxelBoxMoveBatch.new()
var _positions := PackedVector3Array()
var _velocities := PackedVector3Array()
var _motions := PackedVector3Array()
# Position relative to the character, and size. All characters are the same.
var _box := PackedVector3Array([Vector3(-0.4, -0.9, -0.4), Vector3(0.8, 1.8, 0.8)])

func _physics_process(delta: float) -> void:
	_motions.resize(_positions.size())
	for i in _positions.size():
		_velocities[i].y -= GRAVITY * delta
		_motions[i] = _velocities[i] * delta

	_box_mover.move_boxes(_positions, _motions, _box, terrain, _batch)

	# These variables are local, so the arrays are not kept until the next call
	var results := _batch.get_motions()
	var flags := _batch.get_flags()
	for i in _positions.size():
		if not (flags[i] & VoxelBoxMoveBatch.FLAG_AREA_LOADED):
			# Wait for the ground to load
			_velocities[i] = Vector3.ZERO
			continue
		_positions[i] += results[i]
		if flags[i] & (VoxelBoxMoveBatch.FLAG_ON_GROUND | VoxelBoxMoveBatch.FLAG_ON_CEILING):
			_velocities[i].y = 0.0
```
The arrays are used again for the next call, and only allocated again if the number of boxes changes. If a script still holds one of them during the next call, for example in a member variable, the script keeps the old results, and Godot has to copy that array. To avoid this, get the arrays after each call and store them in local variables. Changing an array does not change the batch.

The arrays are empty before the first call, and if the boxes could not be moved because of an error. They are also empty while [VoxelBoxMover.move_boxes](VoxelBoxMover.md#i_move_boxes) runs, which only matters to generators that run scripts. Don't use the same batch in several threads at the same time.

## Methods: 


Return                                                                                              | Signature                                                 
--------------------------------------------------------------------------------------------------- | ----------------------------------------------------------
[PackedFloat32Array](https://docs.godotengine.org/en/stable/classes/class_packedfloat32array.html)  | [get_climbed_heights](#i_get_climbed_heights) ( ) const   
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)      | [get_flags](#i_get_flags) ( ) const                       
[PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)  | [get_ground_positions](#i_get_ground_positions) ( ) const 
[PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)      | [get_ground_voxels](#i_get_ground_voxels) ( ) const       
[PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)  | [get_motions](#i_get_motions) ( ) const                   
<p></p>

## Enumerations: 

enum **Flags**: 

- <span id="i_FLAG_BLOCKED_NEGATIVE_X"></span>**FLAG_BLOCKED_NEGATIVE_X** = **1** --- Something was in the way towards negative X. This and the next five flags have the same values as [Side](VoxelBoxMoveResult.md#enumerations). See [VoxelBoxMoveResult.get_blocked_sides](VoxelBoxMoveResult.md#i_get_blocked_sides).
- <span id="i_FLAG_BLOCKED_POSITIVE_X"></span>**FLAG_BLOCKED_POSITIVE_X** = **2** --- Something was in the way towards positive X.
- <span id="i_FLAG_BLOCKED_NEGATIVE_Y"></span>**FLAG_BLOCKED_NEGATIVE_Y** = **4** --- Something was in the way at the bottom. To know if the box stands on something, use [FLAG_ON_GROUND](VoxelBoxMoveBatch.md#i_FLAG_ON_GROUND).
- <span id="i_FLAG_BLOCKED_POSITIVE_Y"></span>**FLAG_BLOCKED_POSITIVE_Y** = **8** --- Something was in the way at the top.
- <span id="i_FLAG_BLOCKED_NEGATIVE_Z"></span>**FLAG_BLOCKED_NEGATIVE_Z** = **16** --- Something was in the way towards negative Z.
- <span id="i_FLAG_BLOCKED_POSITIVE_Z"></span>**FLAG_BLOCKED_POSITIVE_Z** = **32** --- Something was in the way towards positive Z.
- <span id="i_FLAG_ON_GROUND"></span>**FLAG_ON_GROUND** = **64** --- Something carries the box at the end of the motion. See [VoxelBoxMoveResult.is_on_ground](VoxelBoxMoveResult.md#i_is_on_ground).
- <span id="i_FLAG_ON_CEILING"></span>**FLAG_ON_CEILING** = **128** --- Something above shortened the motion. A box has this flag exactly if it has [FLAG_BLOCKED_POSITIVE_Y](VoxelBoxMoveBatch.md#i_FLAG_BLOCKED_POSITIVE_Y). See [VoxelBoxMoveResult.is_on_ceiling](VoxelBoxMoveResult.md#i_is_on_ceiling).
- <span id="i_FLAG_CLIMBED"></span>**FLAG_CLIMBED** = **256** --- The box climbed a step. This is what [VoxelBoxMover.has_stepped_up](VoxelBoxMover.md#i_has_stepped_up) tells after moving only this box.
- <span id="i_FLAG_AREA_LOADED"></span>**FLAG_AREA_LOADED** = **512** --- All voxels searched for the box are loaded. See [VoxelBoxMoveResult.is_area_loaded](VoxelBoxMoveResult.md#i_is_area_loaded).


## Method Descriptions

### [PackedFloat32Array](https://docs.godotengine.org/en/stable/classes/class_packedfloat32array.html)<span id="i_get_climbed_heights"></span> **get_climbed_heights**( ) 

Gets how far each box climbed up a step, in world units. See [VoxelBoxMoveResult.get_climbed_height](VoxelBoxMoveResult.md#i_get_climbed_height).

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_flags"></span> **get_flags**( ) 

Gets what each box touched, as a combination of [Flags](VoxelBoxMoveBatch.md#enumerations).

### [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)<span id="i_get_ground_positions"></span> **get_ground_positions**( ) 

Gets the point on the ground below each box, in world space. It is zero for boxes without [FLAG_ON_GROUND](VoxelBoxMoveBatch.md#i_FLAG_ON_GROUND). See [VoxelBoxMoveResult.get_ground_position](VoxelBoxMoveResult.md#i_get_ground_position).

### [PackedInt32Array](https://docs.godotengine.org/en/stable/classes/class_packedint32array.html)<span id="i_get_ground_voxels"></span> **get_ground_voxels**( ) 

Gets the position of the voxel that carries each box, in the space of the terrain. There are three numbers per box, X, Y and Z. They are zero for boxes without [FLAG_ON_GROUND](VoxelBoxMoveBatch.md#i_FLAG_ON_GROUND). See [VoxelBoxMoveResult.get_ground_voxel](VoxelBoxMoveResult.md#i_get_ground_voxel).

```
var ground_voxels := _batch.get_ground_voxels()
var voxel := Vector3i(ground_voxels[i * 3], ground_voxels[i * 3 + 1], ground_voxels[i * 3 + 2])
```

### [PackedVector3Array](https://docs.godotengine.org/en/stable/classes/class_packedvector3array.html)<span id="i_get_motions"></span> **get_motions**( ) 

Gets by how much to move each box, in world space. These are the motions that [VoxelBoxMover.get_motion](VoxelBoxMover.md#i_get_motion) would return.

_Generated on Jan 01, 2027_
