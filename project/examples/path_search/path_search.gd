extends Node3D
## Many agents of three kinds search their ways through a small blocky world with VoxelPathfinder, and walk along them
## with VoxelBoxMover (fork addition, see doc/source/navigation.md). Everything is made in code.
##
## Left click: all agents go there. Right click: places a voxel. Shift and right click: removes one.
##
## Without a window, it can check itself. It exits with 1 if anything is wrong:
##   godot --headless --path project res://examples/path_search/path_search.tscn -- --check
## --seed=N gives the agents other targets, and --threads=N sets the number of voxel threads, also with a window.

const World := preload("world_generator.gd")
const Walker := preload("walker.gd")
const Check := preload("check.gd")

const CHANNEL := VoxelBuffer.CHANNEL_TYPE
## How far targets are from agents along X and Z. Ways can be a lot longer.
const TARGET_DISTANCE := 20
## Steps that agents rest at the end of a way
const REST_STEPS := 40
const FULL_WAY_COLOR := Color(0.1, 0.9, 1.0)
const PARTIAL_WAY_COLOR := Color(1.0, 0.45, 0.0)
const WAY_WIDTH := 0.16

## Bits of VoxelBlockyModel.collision_mask
const MASK_BLOCKS := 1
const MASK_DOORS := 2

## Everything about one kind of agent
class Kind:
	var path_agent := VoxelPathAgent.new()
	var box_mover := VoxelBoxMover.new()
	var color: Color
	var count: int

class Request:
	var walker: Walker
	var time_usec: int
	var step: int
	## Boxes of voxels that changed since the request. The search may have seen them or not.
	var edited_boxes: Array[AABB] = []

var terrain: VoxelTerrain
var voxel_tool: VoxelTool
var pathfinder: VoxelPathfinder
var camera: Camera3D
var walkers: Array[Walker] = []
## Agents choose other targets with another number
var first_seed := 1
## Number of steps since the start
var step_count := 0
## By ID
var requests := {}
## The ID of the pending request of each agent that has one
var request_ids := {}

## In which step agents that have arrived go on
var _rest_ends := {}
var _way_meshes := {}
var _way_materials: Array[StandardMaterial3D] = []
var _label: Label
## Average of the last results
var _msec_per_result := 0.0
var _frame_times: Array[float] = []


func _ready() -> void:
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--seed="):
			first_seed = int(arg.get_slice("=", 1))
		elif arg.begins_with("--threads="):
			VoxelEngine.set_thread_count(int(arg.get_slice("=", 1)))
	_create_view()
	_create_terrain()
	pathfinder = VoxelPathfinder.new()
	pathfinder.terrain = terrain
	pathfinder.table = _create_path_table()
	pathfinder.path_completed.connect(_on_path_completed)
	add_child(pathfinder)
	set_physics_process(false)

	while not voxel_tool.is_area_editable(World.BOUNDS):
		await get_tree().process_frame
	_create_walkers()
	if "--check" in OS.get_cmdline_user_args():
		add_child(Check.new(self))
	else:
		set_physics_process(true)


func _physics_process(_delta: float) -> void:
	step()


## Moves all agents, by a fixed distance
func step() -> void:
	step_count += 1
	for walker in walkers:
		walker.move(terrain)
		if is_waiting(walker):
			continue
		if walker.is_stuck():
			request(walker, walker.target)
		elif walker.path == null or walker.has_arrived():
			if not _rest_ends.has(walker):
				_rest_ends[walker] = step_count + REST_STEPS
			elif step_count >= _rest_ends[walker]:
				request(walker, get_random_target(walker.rng, walker.position, TARGET_DISTANCE))


#region Requests

func request(walker: Walker, target: Vector3) -> void:
	cancel(walker)
	walker.target = target
	_rest_ends.erase(walker)
	var id := pathfinder.request_path(walker.position, target, walker.path_agent)
	if id == 0:
		return
	var new_request := Request.new()
	new_request.walker = walker
	new_request.time_usec = Time.get_ticks_usec()
	new_request.step = step_count
	requests[id] = new_request
	request_ids[walker] = id


func cancel(walker: Walker) -> void:
	if is_waiting(walker):
		var id: int = request_ids[walker]
		pathfinder.cancel_request(id)
		requests.erase(id)
		request_ids.erase(walker)


func is_waiting(walker: Walker) -> bool:
	return request_ids.has(walker)


func _on_path_completed(id: int, result: VoxelPathResult) -> void:
	var done: Request = requests[id]
	requests.erase(id)
	request_ids.erase(done.walker)
	_msec_per_result = lerpf(_msec_per_result, (Time.get_ticks_usec() - done.time_usec) / 1000.0, 0.05)
	for box in done.edited_boxes:
		if _depends_on(result, box):
			request(done.walker, done.walker.target)
			return
	done.walker.set_path(result)
	_draw_way(done.walker)


## Ways that lead to the target only have to be searched again if they may be blocked. If the target was not reached,
## any change of what the search looked at can help.
func _depends_on(result: VoxelPathResult, box: AABB) -> bool:
	var is_found := result.get_status() == VoxelPathResult.STATUS_FOUND
	return (result.get_path_box() if is_found else result.get_searched_box()).intersects(box)


func set_voxel(pos: Vector3i, id: int) -> void:
	voxel_tool.set_voxel(pos, id)
	var box := AABB(pos, Vector3.ONE)
	for pending: Request in requests.values():
		pending.edited_boxes.append(box)
	for walker in walkers:
		if walker.path == null or not _depends_on(walker.path, box):
			continue
		if walker.has_arrived() and not walker.path.is_partial():
			continue
		# It stops until the new way is there
		walker.clear_path()
		_draw_way(walker)
		if not is_waiting(walker):
			request(walker, walker.target)

#endregion
#region Input

func _unhandled_input(event: InputEvent) -> void:
	var click := event as InputEventMouseButton
	if click == null or not click.pressed or walkers.is_empty():
		return
	var hit := voxel_tool.raycast(
		camera.project_ray_origin(click.position), camera.project_ray_normal(click.position), 200.0)
	if hit == null:
		return
	if click.button_index == MOUSE_BUTTON_LEFT:
		set_target_for_all(hit.previous_position)
	elif click.button_index == MOUSE_BUTTON_RIGHT:
		if click.shift_pressed:
			set_voxel(hit.position, World.AIR)
		elif can_place(hit.previous_position):
			set_voxel(hit.previous_position, World.STONE)


func set_target_for_all(pos: Vector3i) -> void:
	for walker in walkers:
		request(walker, Vector3(pos) + Vector3(0.5, 0.0, 0.5))


## Not where agents are, and only in the world
func can_place(pos: Vector3i) -> bool:
	var box := AABB(pos, Vector3.ONE)
	for walker in walkers:
		if AABB(walker.position + walker.box.position, walker.box.size).intersects(box):
			return false
	return World.BOUNDS.encloses(box)

#endregion
#region Agents

func _create_walkers() -> void:
	# 1 x 2 voxels
	var small := Kind.new()
	small.color = Color(0.95, 0.8, 0.2)
	small.count = 22
	small.path_agent.width = 0.8
	small.path_agent.height = 1.8
	small.path_agent.can_pass_closed = true
	# Doors of this demo don't open: these agents just go through
	small.box_mover.set_collision_mask(MASK_BLOCKS)

	# 2 x 3 voxels
	var large := Kind.new()
	large.color = Color(0.85, 0.25, 0.6)
	large.count = 14
	large.path_agent.width = 1.8
	large.path_agent.height = 2.8
	large.path_agent.max_step_up = 1.0

	# 1 voxel
	var climber := Kind.new()
	climber.color = Color(0.45, 0.3, 0.95)
	climber.count = 14
	climber.path_agent.width = 0.8
	climber.path_agent.height = 0.8
	climber.path_agent.can_climb = true
	climber.path_agent.can_swim = true

	for kind: Kind in [small, large, climber]:
		# Far enough for the whole world
		kind.path_agent.max_distance = World.SIZE
		var material := StandardMaterial3D.new()
		material.albedo_color = kind.color
		for i in kind.count:
			var walker := Walker.new()
			walker.setup(kind.path_agent, kind.box_mover)
			# Each agent has its own, so its targets don't depend on which results come first
			walker.rng.seed = first_seed + walkers.size()
			walker.mesh = _create_box_mesh(walker.box, material)
			terrain.add_child(walker)
			walkers.append(walker)
			walker.position = _get_random_start(walker)
			# In water or at the column
			walker.is_held = voxel_tool.get_voxel(Vector3i(walker.position.floor())) in [World.WATER, World.COLUMN]
			# So that not all begin in the same step
			_rest_ends[walker] = i * 2
			var way := MeshInstance3D.new()
			way.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
			terrain.add_child(way)
			_way_meshes[walker] = way


## On top of a random place in the world. Some can't be reached by all agents.
func get_random_target(rng: RandomNumberGenerator, center: Vector3, distance: int) -> Vector3:
	var area := Rect2i(floori(center.x) - distance, floori(center.z) - distance, distance * 2, distance * 2)
	area = area.intersection(Rect2i(0, 0, World.SIZE, World.SIZE))
	var pos := Vector3i(rng.randi_range(area.position.x, area.end.x - 1), int(World.BOUNDS.end.y),
		rng.randi_range(area.position.y, area.end.y - 1))
	while pos.y > World.BOUNDS.position.y and voxel_tool.get_voxel(pos + Vector3i.DOWN) == World.AIR:
		pos.y -= 1
	return Vector3(pos) + Vector3(0.5, 0.0, 0.5)


## A place where the agent can stand, and from which it can get to the middle of the world
func _get_random_start(walker: Walker) -> Vector3:
	while true:
		var target := get_random_target(walker.rng, Vector3(), World.SIZE)
		var result := pathfinder.find_path(target, Vector3(25.5, 0.0, 19.5), walker.path_agent)
		if result.get_status() == VoxelPathResult.STATUS_FOUND:
			return result.get_points()[0]
	return Vector3()


func _create_path_table() -> VoxelPathTable:
	var table := VoxelPathTable.new()
	table.set_voxel_kind(World.COLUMN, VoxelPathTable.KIND_CLIMBABLE)
	table.set_voxel_kind(World.WATER, VoxelPathTable.KIND_LIQUID)
	# Agents that can swim still prefer to walk
	table.set_voxel_cost(World.WATER, 1.5)
	table.set_voxel_kind(World.DOOR, VoxelPathTable.KIND_CLOSED)
	table.set_voxel_kind(World.FORBIDDEN, VoxelPathTable.KIND_FORBIDDEN)
	return table

#endregion
#region World

func _create_terrain() -> void:
	var opaque := StandardMaterial3D.new()
	opaque.vertex_color_use_as_albedo = true
	opaque.vertex_color_is_srgb = true
	var transparent: StandardMaterial3D = opaque.duplicate()
	transparent.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA

	var column := _create_part(AABB(Vector3(0.3, 0, 0.3), Vector3(0.4, 1, 0.4)), Color(0.5, 0.3, 0.12), opaque)
	var water := _create_cube(Color(0.2, 0.45, 0.9, 0.6), transparent)
	water.collision_aabbs = []
	water.transparency_index = 1
	var door := _create_part(AABB(Vector3(0, 0, 0.4), Vector3(1, 1, 0.2)), Color(0.55, 0.33, 0.12), opaque)
	door.collision_aabbs = [AABB(Vector3(0, 0, 0.4), Vector3(1, 1, 0.2))]
	door.collision_mask = MASK_DOORS
	var half := _create_part(AABB(Vector3.ZERO, Vector3(1, 0.5, 1)), Color(0.5, 0.75, 0.35), opaque)
	half.collision_aabbs = [AABB(Vector3.ZERO, Vector3(1, 0.5, 1))]

	var library := VoxelBlockyLibrary.new()
	# In the order of the IDs in world_generator.gd
	library.models = [
		VoxelBlockyModelEmpty.new(),
		_create_cube(Color(0.38, 0.62, 0.27), opaque),
		half,
		_create_cube(Color(0.62, 0.62, 0.66), opaque),
		column,
		water,
		door,
		_create_cube(Color(0.85, 0.1, 0.08), opaque),
	]
	library.bake()
	var mesher := VoxelMesherBlocky.new()
	mesher.library = library

	terrain = VoxelTerrain.new()
	terrain.mesher = mesher
	terrain.generator = World.new()
	terrain.bounds = World.BOUNDS
	add_child(terrain)
	voxel_tool = terrain.get_voxel_tool()
	voxel_tool.channel = CHANNEL
	var viewer := VoxelViewer.new()
	viewer.position = World.BOUNDS.get_center()
	viewer.view_distance = World.SIZE
	terrain.add_child(viewer)


func _create_cube(color: Color, material: Material) -> VoxelBlockyModelCube:
	var model := VoxelBlockyModelCube.new()
	model.color = color
	model.set_material_override(0, material)
	return model


## A model that only fills a part of its voxel. It has no collision boxes.
func _create_part(part: AABB, color: Color, material: Material) -> VoxelBlockyModelMesh:
	var model := VoxelBlockyModelMesh.new()
	model.mesh = _create_box_mesh(part, null)
	model.color = color
	model.set_material_override(0, material)
	return model


func _create_box_mesh(box: AABB, material: Material) -> ArrayMesh:
	var box_mesh := BoxMesh.new()
	box_mesh.size = box.size
	var surface := SurfaceTool.new()
	surface.append_from(box_mesh, 0, Transform3D(Basis.IDENTITY, box.get_center()))
	surface.set_material(material)
	return surface.commit()

#endregion
#region View

func _create_view() -> void:
	var environment := Environment.new()
	environment.background_mode = Environment.BG_COLOR
	environment.background_color = Color(0.7, 0.82, 0.92)
	environment.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	environment.ambient_light_color = Color(0.75, 0.8, 0.9)
	environment.ambient_light_energy = 0.6
	var world_environment := WorldEnvironment.new()
	world_environment.environment = environment
	add_child(world_environment)
	var sun := DirectionalLight3D.new()
	sun.rotation_degrees = Vector3(-55, -35, 0)
	sun.shadow_enabled = true
	add_child(sun)
	camera = Camera3D.new()
	camera.fov = 50.0
	add_child(camera)
	camera.look_at_from_position(Vector3(24, 42, 60), Vector3(24, 0, 25))

	for color: Color in [FULL_WAY_COLOR, PARTIAL_WAY_COLOR]:
		var material := StandardMaterial3D.new()
		material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
		material.cull_mode = BaseMaterial3D.CULL_DISABLED
		material.albedo_color = color
		_way_materials.append(material)

	_label = Label.new()
	_label.position = Vector2(12, 8)
	_label.add_theme_color_override("font_color", Color.BLACK)
	add_child(_label)


func _process(delta: float) -> void:
	_frame_times.append(delta)
	if _frame_times.size() > 120:
		_frame_times.pop_front()
	var partial_count := 0
	for walker in walkers:
		if walker.path != null and walker.path.is_partial():
			partial_count += 1
	_label.text = "\n".join([
		"Left click: all agents go there",
		"Right click: place a voxel, with Shift: remove one",
		"",
		"Agents: %d, of which %d have a partial way (orange)" % [walkers.size(), partial_count],
		"Waiting requests: %d" % pathfinder.get_pending_request_count(),
		"Time from request to result: %.1f ms" % _msec_per_result,
		"Longest of the last 120 frames: %.1f ms" % (_frame_times.max() * 1000.0),
	])


func _draw_way(walker: Walker) -> void:
	var way: MeshInstance3D = _way_meshes[walker]
	way.mesh = null
	var points := walker.get_points_left()
	if points.size() < 2:
		return
	var vertices := PackedVector3Array()
	for i in points.size() - 1:
		var from := points[i] + Vector3(0, 0.1, 0)
		var to := points[i + 1] + Vector3(0, 0.1, 0)
		var side := (to - from).cross(Vector3.UP)
		# Straight up or down
		if side.is_zero_approx():
			side = Vector3.RIGHT
		side = side.normalized() * WAY_WIDTH * 0.5
		vertices.append_array([from - side, from + side, to - side, to - side, from + side, to + side])
	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = vertices
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
	mesh.surface_set_material(0, _way_materials[1 if walker.path.is_partial() else 0])
	way.mesh = mesh

#endregion
