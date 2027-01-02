extends SceneTree
## Tests turning a VoxelVolume into bytes and back from a script (fork addition, see FORK.md): signals, origin, errors,
## and how much memory invalid data can make it reserve. Exits with 1 if anything is wrong. It causes some errors on
## purpose, without printing them.
##   godot --headless --path project -s res://tests/volume_bytes.gd

const MIB := 1024 * 1024
## Encoded metadata can't take more than this
const MAX_METADATA_SIZE := 16 * MIB
## Decoded, metadata takes up to about 21 times as much (empty dictionaries)
const MAX_DECODED_METADATA_SIZE := 25 * MAX_METADATA_SIZE
const DEPTHS: Array[int] = [1, 1, 0, 1, 1, 0, 0, 0]
const BLOCK_VOLUME := 16 * 16 * 16


## Notes the signals of a volume
class Listener:
	var events: Array = []

	func listen(volume: VoxelVolume) -> void:
		volume.changed.connect(func(box: AABB) -> void: events.append(box))
		volume.emptied.connect(func() -> void: events.append("emptied"))

	func take() -> Array:
		var result := events
		events = []
		return result


var _failed := false
var _crc_table := PackedInt64Array()


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	# The engine only tells the highest memory use so far, so this must come first, from low to high use
	_test_memory()
	_test_round_trip()
	_test_errors()
	_test_origin_in_scene()
	await _test_signals(false)
	await _test_signals(true)
	if _failed:
		print("Volume bytes test FAILED")
	else:
		print("Volume bytes test passed")
	quit(1 if _failed else 0)


func _make_volume() -> VoxelVolume:
	var volume := VoxelVolume.new()
	volume.get_voxel_tool().channel = VoxelBuffer.CHANNEL_TYPE
	return volume


func _fill(volume: VoxelVolume, begin: Vector3i, end: Vector3i, value := 1) -> void:
	var tool := volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = value
	tool.do_box(begin, end)


func _load_silently(volume: VoxelVolume, bytes: PackedByteArray) -> Error:
	Engine.print_error_messages = false
	var error := volume.load_from_bytes(bytes)
	Engine.print_error_messages = true
	return error


func _test_round_trip() -> void:
	var volume := _make_volume()
	_fill(volume, Vector3i(-20, -3, -3), Vector3i(3, 3, 3))
	var metadata := {"items": [1, "two", 3.5], Vector3i(1, 2, 3): null}
	volume.get_voxel_tool().set_voxel_metadata(Vector3i(-1, 0, 0), metadata)
	volume.origin = Vector3i(-500, 60, 7)
	var bytes := volume.save_to_bytes()

	var loaded := _make_volume()
	_check(loaded.load_from_bytes(bytes) == OK, "the volume was not loaded")
	_check(loaded.origin == Vector3i(-500, 60, 7), "wrong origin")
	_check(loaded.get_used_box() == volume.get_used_box(), "wrong used box")
	_check(loaded.get_voxel_count() == 24 * 7 * 7, "wrong number of voxels")
	_check(loaded.get_voxel_tool().get_voxel_metadata(Vector3i(-1, 0, 0)) == metadata, "wrong metadata")
	_check(loaded.save_to_bytes() == bytes, "other bytes after loading")

	# The loaded volume can be edited
	_fill(loaded, Vector3i(-20, -3, -3), Vector3i(3, 3, 3), 0)
	_check(loaded.is_empty(), "the loaded voxels were not removed")
	_check(loaded.get_used_box() == _box(-1, 0, 0, 1, 1, 1), "wrong used box after removing voxels")
	loaded.clear()
	_check(loaded.origin == Vector3i(-500, 60, 7), "the origin was lost with the voxels")

	# Metadata is not shared with the other volume
	metadata["items"].append(4)
	loaded.load_from_bytes(bytes)
	var loaded_metadata: Dictionary = loaded.get_voxel_tool().get_voxel_metadata(Vector3i(-1, 0, 0))
	_check(loaded_metadata["items"] == [1, "two", 3.5], "metadata is shared")
	volume.free()
	loaded.free()


func _test_errors() -> void:
	var volume := _make_volume()
	_fill(volume, Vector3i(0, 0, 0), Vector3i(19, 0, 0))
	var bytes := volume.save_to_bytes()
	var damaged := bytes.duplicate()
	damaged[40] ^= 1

	var other_format := VoxelFormat.new()
	other_format.set_channel_depth(VoxelBuffer.CHANNEL_TYPE, VoxelBuffer.DEPTH_8_BIT)
	var target := _make_volume()
	_fill(target, Vector3i(5, 5, 5), Vector3i(6, 6, 6))
	target.origin = Vector3i(1, 2, 3)
	var target_bytes := target.save_to_bytes()
	target.max_size = 19
	_check(_load_silently(target, PackedByteArray()) == ERR_FILE_UNRECOGNIZED, "wrong error without data")
	_check(_load_silently(target, "not a volume".to_ascii_buffer()) == ERR_FILE_UNRECOGNIZED, "wrong error of text")
	_check(_load_silently(target, damaged) == ERR_FILE_CORRUPT, "wrong error of damaged data")
	_check(_load_silently(target, bytes) == ERR_PARAMETER_RANGE_ERROR, "wrong error of a large volume")
	_check(target.save_to_bytes() == target_bytes, "a failed loading changed the volume")
	var target_8_bit := _make_volume()
	target_8_bit.format = other_format
	_check(_load_silently(target_8_bit, bytes) == ERR_INVALID_PARAMETER, "wrong error of another format")
	# It was not loaded with the default format by accident
	target.max_size = 20
	_check(target.load_from_bytes(bytes) == OK, "not loaded with a sufficient maximum size")

	Engine.print_error_messages = false
	volume.get_voxel_tool().set_voxel_metadata(Vector3i.ZERO, [volume])
	_check(volume.save_to_bytes().is_empty(), "an object was saved")
	Engine.print_error_messages = true
	volume.get_voxel_tool().set_voxel_metadata(Vector3i.ZERO, null)
	_check(volume.save_to_bytes() == bytes, "other bytes after the object was removed")
	volume.free()
	target.free()
	target_8_bit.free()


func _test_origin_in_scene() -> void:
	var volume := _make_volume()
	_check(volume.origin == Vector3i.ZERO, "wrong default of the origin")
	volume.origin = Vector3i(4, -5, 6)
	var scene := PackedScene.new()
	_check(scene.pack(volume) == OK, "the scene was not packed")
	var copy: VoxelVolume = scene.instantiate()
	_check(copy.origin == Vector3i(4, -5, 6), "the origin is not stored with scenes")
	volume.free()
	copy.free()


func _test_signals(in_tree: bool) -> void:
	var where := " (in the tree)" if in_tree else " (outside of the tree)"
	var source := _make_volume()
	var empty_bytes := source.save_to_bytes()
	_fill(source, Vector3i(-2, 0, 0), Vector3i(1, 3, 5))
	var bytes := source.save_to_bytes()
	source.free()

	var volume := _make_volume()
	if in_tree:
		root.add_child(volume)
	var listener := Listener.new()
	listener.listen(volume)

	volume.load_from_bytes(empty_bytes)
	await _wait_frames()
	_check_events(listener, [], "empty into empty" + where)

	volume.load_from_bytes(bytes)
	_check_events(listener, [], "right after loading" + where)
	await _wait_frames()
	_check_events(listener, [_box(-2, 0, 0, 4, 4, 6)], "into empty" + where)

	# A box around what was there before and what is there now
	_fill(volume, Vector3i(10, 3, 3), Vector3i(11, 3, 3))
	await _wait_frames()
	listener.take()
	volume.load_from_bytes(bytes)
	await _wait_frames()
	_check_events(listener, [_box(-2, 0, 0, 14, 4, 6)], "into other voxels" + where)

	_load_silently(volume, bytes.slice(0, 50))
	await _wait_frames()
	_check_events(listener, [], "after an error" + where)

	volume.load_from_bytes(empty_bytes)
	await _wait_frames()
	_check_events(listener, [_box(-2, 0, 0, 4, 4, 6), "emptied"], "empty into voxels" + where)
	volume.free()


func _wait_frames() -> void:
	# The signals come in the next frame. A third one shows that they don't come again.
	for i in 3:
		await process_frame


func _check_events(listener: Listener, expected: Array, what: String) -> void:
	var events := listener.take()
	_check(events == expected, "wrong signals: %s: %s instead of %s" % [what, events, expected])


func _test_memory() -> void:
	var volume := _make_volume()
	volume.max_size = 16
	# 2 blocks on each axis
	var max_voxels_size := 8 * 12 * BLOCK_VOLUME

	# Sizes that are only claimed
	var header := _make_header(1)
	var claimed := header.duplicate()
	claimed.append_array(_make_container(0xffffffff, PackedByteArray([0, 0, 0])))
	_check_memory(volume, "4 GiB claimed", _add_checksum(claimed), ERR_FILE_CORRUPT, MIB)
	claimed = _make_header(0xffffffff)
	claimed.append_array(_make_container(0xffffffff, PackedByteArray([0, 0, 0])))
	_check_memory(volume, "all sizes claimed", _add_checksum(claimed), ERR_PARAMETER_RANGE_ERROR, MIB)

	# Valid LZ4 data that is a lot larger than what it is made from
	var run := _make_repeated_lz4(PackedByteArray([0]), 100 * MIB)
	var data := header.duplicate()
	data.append_array(_make_container(run[0], run[1]))
	_check_memory(volume, "100 MiB of zeros", _add_checksum(data), ERR_FILE_CORRUPT, 2 * MIB)
	# As much as is allowed
	run = _make_repeated_lz4(PackedByteArray([0]), MAX_METADATA_SIZE)
	data = header.duplicate()
	data.append_array(_make_container(run[0], run[1]))
	_check_memory(
			volume, "16 MiB of zeros", _add_checksum(data), ERR_FILE_CORRUPT, max_voxels_size + MAX_METADATA_SIZE + MIB
	)

	# Metadata that takes a lot more memory than its encoded size: an array with many empty arrays or dictionaries
	for type: int in [TYPE_ARRAY, TYPE_DICTIONARY]:
		var block := PackedByteArray()
		var count := (MAX_METADATA_SIZE - 64) / 8
		var head := PackedByteArray([0, 1, 0, 2, 0, 3, 0, 32])
		_append_32(head, TYPE_ARRAY)
		_append_32(head, count)
		var item := PackedByteArray()
		_append_32(item, type)
		_append_32(item, 0)
		var before := _make_block_start(head.size() + count * 8)
		before.append_array(head)
		var after := PackedByteArray()
		_append_32(after, 0x900df00d)
		run = _make_repeated_lz4(item, count * 8, before, after)
		data = header.duplicate()
		data.append_array(_make_container(run[0], run[1]))
		_check_memory(volume, "2 million of %s" % type_string(type), _add_checksum(data), OK, MAX_DECODED_METADATA_SIZE)
	volume.free()


func _check_memory(volume: VoxelVolume, title: String, bytes: PackedByteArray, expected_error: Error, limit: int) -> void:
	# Use as much as the peak, so that every byte above it shows
	var ballast := PackedByteArray()
	ballast.resize(maxi(0, OS.get_static_memory_peak_usage() - OS.get_static_memory_usage()))
	var used := OS.get_static_memory_usage()
	var peak := OS.get_static_memory_peak_usage()
	var start := Time.get_ticks_msec()
	var error := _load_silently(volume, bytes)
	var time := Time.get_ticks_msec() - start
	var growth := OS.get_static_memory_peak_usage() - used
	print("%s: %d bytes, at most %.1f MiB more memory, %d ms" % [title, bytes.size(), float(growth) / MIB, time])
	_check(not ballast.is_empty() or peak == used, "%s: wrong memory use before" % title)
	_check(error == expected_error, "%s: error %d" % [title, error])
	_check(growth <= limit, "%s: took %d bytes" % [title, growth])


func _append_32(bytes: PackedByteArray, value: int) -> void:
	var offset := bytes.size()
	bytes.resize(offset + 4)
	bytes.encode_u32(offset, value)


func _make_header(block_count: int) -> PackedByteArray:
	var bytes := "VXVO".to_ascii_buffer()
	bytes.append(1)
	bytes.append_array(PackedByteArray(DEPTHS))
	for i in 3:
		_append_32(bytes, 0)
	_append_32(bytes, block_count)
	return bytes


## Position, size and uniform channels of a block, up to the size of its metadata
func _make_block_start(metadata_size: int) -> PackedByteArray:
	var block := PackedByteArray([4, 16, 0, 16, 0, 16, 0])
	for depth in DEPTHS:
		block.append(1 | (depth << 4))
		for i in 1 << depth:
			block.append(0)
	_append_32(block, metadata_size)
	var bytes := PackedByteArray()
	for i in 3:
		_append_32(bytes, 0)
	_append_32(bytes, block.size() + metadata_size + 4)
	bytes.append_array(block)
	return bytes


func _make_container(decompressed_size: int, compressed: PackedByteArray) -> PackedByteArray:
	# 2 is LZ4
	var bytes := PackedByteArray([2])
	_append_32(bytes, decompressed_size)
	bytes.append_array(compressed)
	return bytes


## Writes LZ4 data by hand: `before`, then `pattern` again and again up to `size`, then `after`. Returns the
## decompressed size and the data.
func _make_repeated_lz4(pattern: PackedByteArray, size: int, before := PackedByteArray(), after := PackedByteArray()
) -> Array:
	var literals := before + pattern
	# The last bytes must be literals
	var tail := PackedByteArray()
	while tail.size() < 16:
		tail.append_array(pattern)
	var match_size := size - pattern.size() - tail.size()
	tail.append_array(after)
	var bytes := PackedByteArray([0xff])
	_append_lz4_length(bytes, literals.size() - 15)
	bytes.append_array(literals)
	bytes.append(pattern.size())
	bytes.append(0)
	_append_lz4_length(bytes, match_size - 4 - 15)
	bytes.append(0xf0)
	_append_lz4_length(bytes, tail.size() - 15)
	bytes.append_array(tail)
	return [before.size() + size + after.size(), bytes]


func _append_lz4_length(bytes: PackedByteArray, length: int) -> void:
	@warning_ignore("integer_division")
	var full := length / 255
	var run := PackedByteArray()
	run.resize(full)
	run.fill(255)
	bytes.append_array(run)
	bytes.append(length % 255)


func _add_checksum(bytes: PackedByteArray) -> PackedByteArray:
	if _crc_table.is_empty():
		for i in 256:
			var v := i
			for bit in 8:
				v = (v >> 1) ^ 0xedb88320 if v & 1 else v >> 1
			_crc_table.append(v)
	var crc := 0xffffffff
	for byte in bytes:
		crc = _crc_table[(crc ^ byte) & 0xff] ^ (crc >> 8)
	var result := bytes.duplicate()
	_append_32(result, crc ^ 0xffffffff)
	return result


func _check(condition: bool, what: String) -> void:
	if not condition:
		_failed = true
		print("FAIL: ", what)


func _box(x: int, y: int, z: int, size_x: int, size_y: int, size_z: int) -> AABB:
	return AABB(Vector3(x, y, z), Vector3(size_x, size_y, size_z))
