extends SceneTree
## Checks in rendered images that VoxelVolume gives its settings to the renderer: materials, layers, visibility, shadows,
## shadow occluders, GI mode, world and transform (fork addition, see FORK.md). Needs a screen and the Forward+ renderer,
## so it does not run in CI.
##   godot --path project -s res://tests/volume_render.gd

const SIZE := 64
const STONE := 1

var _failed := false
var _viewport := SubViewport.new()
var _volume := VoxelVolume.new()
var _parent := Node3D.new()
var _light := DirectionalLight3D.new()
var _environment := Environment.new()
var _camera := Camera3D.new()


func _initialize() -> void:
	_run.call_deferred()


func _check(condition: bool, what: String) -> void:
	print("ok   " if condition else "FAIL ", what)
	if not condition:
		_failed = true


func _make_material(color: Color, is_emissive := false) -> StandardMaterial3D:
	var material := StandardMaterial3D.new()
	material.albedo_color = color
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	if is_emissive:
		material.shading_mode = BaseMaterial3D.SHADING_MODE_PER_PIXEL
		material.emission_enabled = true
		material.emission = color
		material.emission_energy_multiplier = 8.0
	return material


func _make_mesher(material: Material, has_occluders: bool) -> VoxelMesherBlocky:
	var cube := VoxelBlockyModelCube.new()
	cube.set_material_override(0, material)
	var library := VoxelBlockyLibrary.new()
	library.models = [VoxelBlockyModelEmpty.new(), cube]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library
	for side in 6:
		mesher.set_shadow_occluder_side(side, has_occluders)
	return mesher


func _draw(frame_count := 4) -> Image:
	while not _volume.is_meshed():
		await process_frame
	for i in frame_count:
		await RenderingServer.frame_post_draw
	return _viewport.get_texture().get_image()


## Also removes what the renderer has, which would keep its settings otherwise
func _make_new_meshes() -> void:
	_volume.chunk_size = 8 if _volume.chunk_size == 16 else 16


func _is_color(image: Image, pixel: Vector2i, color: Color) -> bool:
	var c := image.get_pixelv(pixel)
	return absf(c.r - color.r) < 0.1 and absf(c.g - color.g) < 0.1 and absf(c.b - color.b) < 0.1


func _run() -> void:
	_viewport.size = Vector2i(SIZE, SIZE)
	_viewport.own_world_3d = true
	_viewport.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(_viewport)

	_environment.background_mode = Environment.BG_COLOR
	_environment.background_color = Color.BLACK
	_environment.ambient_light_source = Environment.AMBIENT_SOURCE_DISABLED
	_camera.environment = _environment
	_camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	_camera.size = 64.0
	# Looks along -Z at the volume, and a little down at the floor
	_camera.transform = Transform3D(Basis(Vector3.RIGHT, -PI / 6.0), Vector3(0.0, 40.0, 69.28))
	_viewport.add_child(_camera)

	var floor_mesh := PlaneMesh.new()
	floor_mesh.size = Vector2(200.0, 200.0)
	var floor_node := MeshInstance3D.new()
	floor_node.mesh = floor_mesh
	floor_node.position.y = -12.0
	_viewport.add_child(floor_node)
	_light.rotation = Vector3(-PI / 2.0, 0.0, 0.0)
	_light.shadow_enabled = true
	_viewport.add_child(_light)

	_viewport.add_child(_parent)
	_parent.add_child(_volume)
	_volume.position = Vector3(-8.0, 8.0, -8.0)
	_volume.mesher = _make_mesher(_make_material(Color.RED), false)
	var tool := _volume.get_voxel_tool()
	tool.channel = VoxelBuffer.CHANNEL_TYPE
	tool.value = STONE
	tool.do_box(Vector3i.ZERO, Vector3i.ONE * 15)

	var volume_pixel := Vector2i(_camera.unproject_position(Vector3(0.0, 16.0, 8.0)))
	# In the middle of the shadow
	var floor_pixel := Vector2i(_camera.unproject_position(Vector3(0.0, -12.0, 0.0)))

	var image := await _draw()
	_check(_is_color(image, volume_pixel, Color.RED), "material of the library")
	_check(_get_floor(image, floor_pixel) < 0.1, "casts a shadow")

	_volume.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.RED), "visible without a shadow")
	_check(_get_floor(image, floor_pixel) > 0.5, "casts no shadow")

	_volume.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	image = await _draw()
	_check(not _is_color(image, volume_pixel, Color.RED), "only its shadow is visible")
	_check(_get_floor(image, floor_pixel) < 0.1, "casts only a shadow")

	# The occluders are all that casts a shadow here. They are between chunks.
	_volume.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_volume.chunk_size = 8
	_volume.mesher = _make_mesher(_make_material(Color.RED), true)
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.RED), "visible with shadow occluders")
	_check(_get_floor(image, floor_pixel) < 0.1, "shadow occluders cast a shadow")
	_parent.hide()
	image = await _draw()
	_check(not _is_color(image, volume_pixel, Color.RED), "hidden with its parent")
	_check(_get_floor(image, floor_pixel) > 0.5, "shadow occluders are hidden too")
	_parent.show()

	_volume.material_override = _make_material(Color.GREEN)
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.GREEN), "material override")
	_make_new_meshes()
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.GREEN), "material override after meshing")
	_volume.material_override = null
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.RED), "material override removed")

	_camera.cull_mask = 1
	_volume.render_layers_mask = 2
	image = await _draw()
	_check(not _is_color(image, volume_pixel, Color.RED), "in a layer that the camera does not see")
	_make_new_meshes()
	image = await _draw()
	_check(not _is_color(image, volume_pixel, Color.RED), "in this layer after meshing")
	_camera.cull_mask = 3
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.RED), "in a layer that the camera sees")

	_volume.position.x += 30.0
	image = await _draw()
	_check(not _is_color(image, volume_pixel, Color.RED), "moved away")
	var moved_pixel := Vector2i(_camera.unproject_position(Vector3(25.0, 16.0, 8.0)))
	_check(_is_color(image, moved_pixel, Color.RED), "moved here")
	_volume.position.x -= 30.0

	var other := SubViewport.new()
	other.own_world_3d = true
	root.add_child(other)
	_parent.reparent(other)
	image = await _draw()
	_check(not _is_color(image, volume_pixel, Color.RED), "in another world")
	_parent.reparent(_viewport)
	image = await _draw()
	_check(_is_color(image, volume_pixel, Color.RED), "back in this world")

	await _check_gi_mode()

	print("Meshes are created in threads: ", VoxelEngine.get_threaded_graphics_resource_building_enabled())
	print("Volume render test FAILED" if _failed else "Volume render test passed")
	quit(1 if _failed else 0)


func _get_floor(image: Image, pixel: Vector2i) -> float:
	return image.get_pixelv(pixel).get_luminance()


## The volume glows, which only reaches the floor through global illumination
func _check_gi_mode() -> void:
	_light.hide()
	_camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	_camera.fov = 45.0
	# In front of the volume
	var floor_pixel := Vector2i(_camera.unproject_position(Vector3(0.0, -12.0, 16.0)))
	_environment.sdfgi_use_occlusion = false
	_environment.sdfgi_min_cell_size = 1.0
	_volume.material_override = _make_material(Color.WHITE, true)
	var brightness: Array[float] = []
	for mode: GeometryInstance3D.GIMode in [GeometryInstance3D.GI_MODE_DISABLED, GeometryInstance3D.GI_MODE_STATIC]:
		_volume.gi_mode = mode
		_make_new_meshes()
		# The renderer only looks for static objects when it starts
		_environment.sdfgi_enabled = false
		await _draw()
		_environment.sdfgi_enabled = true
		var image := await _draw(90)
		brightness.append(_get_floor(image, floor_pixel))
	print("Brightness of the floor without and with GI: ", brightness)
	_check(brightness[1] > brightness[0] + 0.02, "GI mode")
