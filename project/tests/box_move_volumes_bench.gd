extends SceneTree
## Measures how long VoxelBoxMover.move_box_against takes for 1,000 moves on a volume of 500 voxels (fork addition, see
## FORK.md), while the box stands, walks, and walks along a wall. Once alone, and once with 100 other volumes nearby.
## Checks no times. Exits with 1 if the box did not do what it should measure.
##   godot --headless --path project -s res://tests/box_move_volumes_bench.gd

const MOVE_COUNT := 1000
const ROUND_COUNT := 40
const BOX := AABB(Vector3(-0.3, -0.9, -0.3), Vector3(0.6, 1.8, 0.6))
const STEP := 4.0 / 60.0
const GRAVITY := Vector3(0.0, -0.1, 0.0)

var _failed := false


func _initialize() -> void:
	_run.call_deferred()


func _make_volume(mesher: VoxelMesherBlocky, transform: Transform3D) -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.mesher = mesher
	volume.transform = transform
	root.add_child(volume)
	var vt := volume.get_voxel_tool()
	vt.channel = VoxelBuffer.CHANNEL_TYPE
	vt.value = 1
	# 400 voxels of floor, and 100 of wall
	vt.do_box(Vector3i(-10, -1, -10), Vector3i(9, -1, 9))
	vt.do_box(Vector3i(-10, 0, 9), Vector3i(9, 4, 9))
	return volume


## Returns the microseconds for all moves
func _measure(mover: VoxelBoxMover, volume: VoxelVolume, nodes: Array, start: Vector3, step: Vector3) -> Array[float]:
	var times: Array[float] = []
	var result := VoxelBoxMoveResult.new()
	var local_step := volume.basis * step
	var walk := Vector3(local_step.x, 0.0, local_step.z)
	for i in ROUND_COUNT:
		var pos := volume.transform * start
		for j in 20:
			pos += mover.move_box_against(pos, GRAVITY, BOX, nodes, result)
		var first := pos
		var direction := 1.0
		var time := Time.get_ticks_usec()
		for j in MOVE_COUNT:
			if j % 100 == 50:
				# Walks to and fro
				direction = -direction
			var motion := walk * direction + GRAVITY
			pos += mover.move_box_against(pos, motion, BOX, nodes, result)
		times.append(Time.get_ticks_usec() - time)
		if not result.is_on_ground() or result.get_ground_node() != volume or result.is_stuck():
			_failed = true
			printerr("FAIL: the box is not on the volume, but at ", volume.transform.affine_inverse() * pos)
		if step == Vector3.ZERO and pos != first:
			_failed = true
			printerr("FAIL: the box did not stand still")
	times.sort()
	return times


func _run() -> void:
	var library := VoxelBlockyLibrary.new()
	var cube := VoxelBlockyModelCube.new()
	library.models = [VoxelBlockyModelEmpty.new(), cube]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	var mover := VoxelBoxMover.new()
	mover.set_step_climbing_enabled(true)
	var turned := Basis(Vector3.UP, deg_to_rad(30.0)) * Basis(Vector3.RIGHT, deg_to_rad(8.0))

	print("Milliseconds for %d moves: fastest, median, slowest of %d" % [MOVE_COUNT, ROUND_COUNT])
	for basis: Basis in [Basis(), Basis(Vector3.UP, deg_to_rad(30.0)), turned]:
		var volume := _make_volume(mesher, Transform3D(basis, Vector3(5.0, 6.0, 7.0)))
		if volume.get_voxel_count() != 500:
			_failed = true
			printerr("FAIL: %d voxels" % volume.get_voxel_count())
		var others: Array[VoxelVolume] = []
		for i in 100:
			# Around the box, but none touches it
			var angle := TAU * i / 100.0
			others.append(_make_volume(mesher, Transform3D(turned,
				volume.position + Vector3(cos(angle) * 40.0, (i % 5) * 4.0, sin(angle) * 40.0))))
		var what := "not turned" if basis == Basis() else "tilted" if basis == turned else "turned"
		for with_others: bool in [false, true]:
			var nodes: Array = [volume]
			if with_others:
				nodes.append_array(others)
			for test: Array in [
				["stands", Vector3(0.5, 1.5, 0.5), Vector3.ZERO],
				["walks", Vector3(0.5, 1.5, 0.5), Vector3(0.6, 0.0, 0.8) * STEP],
				["walks along the wall", Vector3(0.5, 1.5, 8.5), Vector3(0.8, 0.0, 0.6) * STEP],
			]:
				var times := _measure(mover, volume, nodes, test[1], test[2])
				print("%s, %s%s: %.2f, %.2f, %.2f" % [what, test[0], ", 100 others" if with_others else "",
					times[0] / 1000.0, times[times.size() / 2] / 1000.0, times[-1] / 1000.0])
		for other in others:
			other.free()
		volume.free()
	quit(1 if _failed else 0)
