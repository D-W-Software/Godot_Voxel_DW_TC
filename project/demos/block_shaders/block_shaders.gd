extends Node3D
## Example shaders for blocky terrain (fork addition, see doc/source/blocky_shaders.md). Everything is made in code:
## textures, models, materials and the world. It needs the Forward+ or Mobile renderer.
## Left and right change the time of day, up and down go through the views.

const BlockTextures := preload("block_textures.gd")
const WorldGenerator := preload("world_generator.gd")
const TerrainShader := preload("block_terrain.gdshader")
const WaterShader := preload("block_water.gdshader")

const SWAY_PLANT := 1
const SWAY_LEAVES := 2

## Position of the camera and what it looks at
const VIEWS := {
	"overview": [Vector3(3, 8, 23), Vector3(-1, 0, 2)],
	"plants": [Vector3(-10, 1.6, 12), Vector3(-6, 1.2, 4)],
	"water": [Vector3(15.5, 3.5, 14), Vector3(6, -1.5, 5)],
	"shiny": [Vector3(4.5, 1.8, 0.5), Vector3(4.3, 0.6, -6)],
	"cave": [Vector3(-5, -10.3, -0.5), Vector3(-15, -12, -3.5)],
	"dark cave": [Vector3(1, -10.5, 7), Vector3(-12, -12, 4)],
}

## In hours, from 0 to 24. The sun rises at 6 and sets at 18.
@export_range(0.0, 24.0) var time_of_day := 10.0:
	set(value):
		time_of_day = fposmod(value, 24.0)
		_update_time_of_day()

var terrain: VoxelTerrain
var environment: Environment
var sun: DirectionalLight3D
var camera: Camera3D
var terrain_material: ShaderMaterial
var water_material: ShaderMaterial

var _view_index := 0


func _ready() -> void:
	_create_environment()
	_create_materials()
	_create_terrain()
	camera = Camera3D.new()
	add_child(camera)
	set_view("overview")
	_update_time_of_day()


func _process(delta: float) -> void:
	var change := Input.get_axis("ui_left", "ui_right")
	if change != 0.0:
		time_of_day += change * delta * 3.0


func _unhandled_input(event: InputEvent) -> void:
	var change := int(event.is_action_pressed("ui_down")) - int(event.is_action_pressed("ui_up"))
	if change != 0:
		_view_index = posmod(_view_index + change, VIEWS.size())
		set_view(VIEWS.keys()[_view_index])


func set_view(view_name: String) -> void:
	camera.look_at_from_position(VIEWS[view_name][0], VIEWS[view_name][1])


func _update_time_of_day() -> void:
	if not is_node_ready():
		return
	var angle := (time_of_day - 6.0) / 12.0 * PI
	var sun_direction := Vector3(cos(angle), sin(angle), 0.4).normalized()
	var daylight := smoothstep(-0.15, 0.35, sun_direction.y)

	# The sun lights blocks as in any scene
	sun.basis = Basis.looking_at(-sun_direction)
	sun.light_energy = 1.1 * smoothstep(0.0, 0.2, sun_direction.y)
	sun.light_color = Color(1.0, 0.6, 0.35).lerp(Color(1.0, 0.96, 0.9), daylight)
	sun.visible = sun.light_energy > 0.0
	environment.background_energy_multiplier = lerpf(0.04, 1.0, daylight)

	# The light of the sky comes from voxels. Blocks don't have to be meshed again when it changes.
	for material: ShaderMaterial in [terrain_material, water_material]:
		material.set_shader_parameter("sky_light_color", Color(0.4, 0.5, 0.9).lerp(Color(0.75, 0.86, 1.0), daylight))
		material.set_shader_parameter("sky_light_energy", lerpf(0.06, 0.5, daylight))


func _create_environment() -> void:
	environment = Environment.new()
	environment.background_mode = Environment.BG_SKY
	environment.sky = Sky.new()
	var sky_material := ProceduralSkyMaterial.new()
	# Reflected by shiny blocks
	sky_material.ground_bottom_color = Color(0.3, 0.34, 0.26)
	environment.sky.sky_material = sky_material
	environment.tonemap_mode = Environment.TONE_MAPPER_FILMIC
	# Halos around glowing blocks
	environment.glow_enabled = true
	# Reflections of blocks in shiny blocks (Forward+ only)
	environment.ssr_enabled = true
	var world_environment := WorldEnvironment.new()
	world_environment.environment = environment
	add_child(world_environment)

	sun = DirectionalLight3D.new()
	sun.shadow_enabled = true
	# Beyond this distance the sun has no shadow, and would light caves
	sun.directional_shadow_max_distance = 120.0
	add_child(sun)


func _create_materials() -> void:
	var textures := BlockTextures.new()
	terrain_material = ShaderMaterial.new()
	terrain_material.shader = TerrainShader
	terrain_material.set_shader_parameter("albedo_atlas", textures.albedo)
	terrain_material.set_shader_parameter("normal_atlas", textures.normal)
	water_material = ShaderMaterial.new()
	water_material.shader = WaterShader


func _create_terrain() -> void:
	var mesher := VoxelMesherBlocky.new()
	mesher.library = _create_library()
	mesher.light_enabled = true
	mesher.shader_data_enabled = true
	# The shader applies ambient occlusion itself, to the light of voxels only
	mesher.occlusion_in_color = false

	terrain = VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = WorldGenerator.new()
	terrain.light_enabled = true
	terrain.bounds = AABB(Vector3(-48, -16, -48), Vector3(96, 48, 96))
	terrain.max_view_distance = 128
	add_child(terrain)
	terrain.add_child(VoxelViewer.new())


## Packs numbers for VoxelBlockyModel.shader_data the way block_data.gdshaderinc describes.
## `smoothness` and `metallic` go from 0 to 1.
func _pack_shader_data(sway: int, smoothness := 0.0, metallic := 0.0) -> int:
	return sway | (roundi(smoothness * 15.0) << 4) | (roundi(metallic * 15.0) << 8)


func _create_library() -> VoxelBlockyLibrary:
	var grass := _create_cube(BlockTextures.GRASS_SIDE)
	grass.set_tile(VoxelBlockyModel.SIDE_POSITIVE_Y, BlockTextures.GRASS_TOP)
	grass.set_tile(VoxelBlockyModel.SIDE_NEGATIVE_Y, BlockTextures.DIRT)

	var wood := _create_cube(BlockTextures.WOOD_SIDE)
	wood.set_tile(VoxelBlockyModel.SIDE_POSITIVE_Y, BlockTextures.WOOD_END)
	wood.set_tile(VoxelBlockyModel.SIDE_NEGATIVE_Y, BlockTextures.WOOD_END)

	var leaves := _create_cube(BlockTextures.LEAVES)
	leaves.shader_data = _pack_shader_data(SWAY_LEAVES)
	leaves.transparency_index = 1
	leaves.culls_neighbors = false
	leaves.light_opacity = 1

	var plant := VoxelBlockyModelMesh.new()
	plant.mesh = _create_plant_mesh()
	plant.set_material_override(0, terrain_material)
	plant.shader_data = _pack_shader_data(SWAY_PLANT)
	plant.transparency_index = 1
	plant.light_opacity = 0

	var lamp := _create_cube(BlockTextures.LAMP)
	lamp.light_emission = 14

	var metal := _create_cube(BlockTextures.METAL)
	metal.shader_data = _pack_shader_data(0, 0.7, 1.0)
	var tiles := _create_cube(BlockTextures.TILES)
	tiles.shader_data = _pack_shader_data(0, 0.9)

	var fluid := VoxelBlockyFluid.new()
	fluid.material = water_material

	var library := VoxelBlockyLibrary.new()
	# In the order of the IDs in world_generator.gd
	library.models = [
		VoxelBlockyModelEmpty.new(),
		_create_cube(BlockTextures.STONE),
		grass,
		_create_cube(BlockTextures.DIRT),
		wood,
		leaves,
		plant,
		lamp,
		metal,
		tiles,
		_create_water(fluid, 0),
		_create_water(fluid, 1),
	]
	# For normal maps
	library.bake_tangents = true
	return library


func _create_cube(tile: Vector2i) -> VoxelBlockyModelCube:
	var model := VoxelBlockyModelCube.new()
	model.atlas_size_in_tiles = BlockTextures.ATLAS_SIZE_IN_TILES
	for side in 6:
		model.set_tile(side, tile)
	model.set_material_override(0, terrain_material)
	return model


func _create_water(fluid: VoxelBlockyFluid, level: int) -> VoxelBlockyModelFluid:
	var model := VoxelBlockyModelFluid.new()
	model.fluid = fluid
	model.level = level
	model.transparency_index = 2
	model.light_opacity = 1
	return model


## Two crossed quads, with a front on both sides so the material can cull back faces like for other blocks.
func _create_plant_mesh() -> ArrayMesh:
	var uv_scale := Vector2.ONE / Vector2(BlockTextures.ATLAS_SIZE_IN_TILES)
	var uv_origin := Vector2(BlockTextures.PLANT) * uv_scale
	var positions := PackedVector3Array()
	var normals := PackedVector3Array()
	var uvs := PackedVector2Array()
	var indices := PackedInt32Array()
	var a := 0.15
	var b := 0.85
	for line: Array in [
			[Vector3(a, 0, a), Vector3(b, 0, b)], [Vector3(b, 0, b), Vector3(a, 0, a)],
			[Vector3(a, 0, b), Vector3(b, 0, a)], [Vector3(b, 0, a), Vector3(a, 0, b)]]:
		var first := positions.size()
		positions.append_array([line[0], line[1], line[1] + Vector3.UP, line[0] + Vector3.UP])
		# Lit like the ground they grow on
		normals.append_array([Vector3.UP, Vector3.UP, Vector3.UP, Vector3.UP])
		for uv: Vector2 in [Vector2(0, 1), Vector2(1, 1), Vector2(1, 0), Vector2(0, 0)]:
			uvs.append(uv_origin + uv * uv_scale)
		indices.append_array([first, first + 2, first + 1, first, first + 3, first + 2])

	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = positions
	arrays[Mesh.ARRAY_NORMAL] = normals
	arrays[Mesh.ARRAY_TEX_UV] = uvs
	arrays[Mesh.ARRAY_INDEX] = indices
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
	return mesh
