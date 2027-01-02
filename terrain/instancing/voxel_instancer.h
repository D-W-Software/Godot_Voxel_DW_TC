#ifndef VOXEL_INSTANCER_H
#define VOXEL_INSTANCER_H

#include "../../constants/voxel_constants.h"
#include "../../streams/instance_data.h"
#include "../../util/containers/fixed_array.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/node_3d.h"
#include "../../util/godot/direct_multimesh_instance.h"
#include "../../util/math/box3i.h"
#include "../../util/memory/memory.h"
#include "instance_library_item_listener.h"
#include "kept_instance_layer.h"
#include "up_mode.h"

#ifdef TOOLS_ENABLED
#include "../../util/godot/core/version.h"
#include "../../util/godot/debug_renderer.h"
#endif

#include <limits>

// I implemented an alternate API to customize instance queries more easily. The approach was to use virtuals and
// temporary buffers instead of templates, because templates would cause a lot of bloat. But when used on the existing
// floating removal function, it made it slightly slower (up to 20% longer). So this keeps the old implementation.
// Note: if we used our own instance cache instead of grabbing it from Godot, the performance difference might be ruled
// out.
#define VOXEL_INSTANCER_USE_SPECIALIZED_FLOATING_INSTANCE_REMOVAL_IMPLEMENTATION

ZN_GODOT_FORWARD_DECLARE(class PhysicsBody3D);

namespace zylann {

class AsyncDependencyTracker;

namespace voxel {

class VoxelNode;
class VoxelInstancerRigidBody;
class VoxelInstanceComponent;
class VoxelInstanceLibrary;
class VoxelInstanceLibraryItem;
class VoxelInstanceLibrarySceneItem;
class VoxelInstanceLibraryMultiMeshItem;
class VoxelTool;
class SaveBlockDataTask;
class InstanceGroundFinder;
class BufferedTaskScheduler;
struct InstanceBlockData;
struct InstancerQuickReloadingCache;
struct InstancerTaskOutputQueue;
struct InstanceLibraryMultiMeshItemSettings;

// Note: a large part of this node could be made generic to support the sole idea of instancing within octants?
// Even nodes like gridmaps could be rebuilt on top of this, if its concept of "grid" was decoupled.
// It is coupled to terrain at the moment because of performance.

// Add-on to voxel nodes, allowing to spawn elements on the surface.
// These elements are rendered with hardware instancing, can have collisions, and also be persistent.
class VoxelInstancer : public Node3D, public IInstanceLibraryItemListener {
	GDCLASS(VoxelInstancer, Node3D)
public:
	static const int MAX_LOD = 8;

	// I didn't want this enum to be here on the C++ side, because it prevents forward-declaring the class it is in.
	// However Godot is forcing me to.
	// `VARIANT_ENUM_CAST(ns1::ns2::Enum)` assumes the enum is in a class, so it generates its name as being `ns2.Enum`,
	// which confuses docs and GDExtension dumps. There doesn't seem to be a way to register that enum as global either.
	using UpMode = zylann::voxel::UpMode;

	VoxelInstancer();
	~VoxelInstancer();

	// Properties

	void set_up_mode(UpMode mode);
	UpMode get_up_mode() const;

	void set_library(Ref<VoxelInstanceLibrary> library);
	Ref<VoxelInstanceLibrary> get_library() const;

	int get_mesh_lod_update_budget_microseconds() const;
	void set_mesh_lod_update_budget_microseconds(const int p_micros);

	int get_collision_update_budget_microseconds() const;
	void set_collision_update_budget_microseconds(const int p_micros);

	void set_fading_enabled(const bool enabled);
	bool get_fading_enabled() const;

	void set_fading_duration(const float fading);
	float get_fading_duration() const;

	// Actions

	void save_all_modified_blocks(
			BufferedTaskScheduler &tasks,
			std::shared_ptr<AsyncDependencyTracker> tracker,
			bool with_flush
	);

	void remove_instances_in_sphere(const Vector3 p_center, const float p_radius);

	enum NodeConversionFlags {
		NODE_CONVERSION_DUPLICATE_MESHES = 1 << 0,
		NODE_CONVERSION_DUPLICATE_MULTIMESHES = 1 << 1,
		NODE_CONVERSION_INCLUDE_MATERIAL_OVERRIDES = 1 << 2
	};

	Node3D *convert_to_nodes(const uint32_t flags) const;

	// Event handlers

	// void on_data_block_loaded(Vector3i grid_position, unsigned int lod_index, UniquePtr<InstanceBlockData>
	// instances);
	void on_mesh_block_enter(
			const Vector3i render_grid_position,
			const unsigned int lod_index,
			Array surface_arrays,
			const int32_t vertex_range_end,
			const int32_t index_range_end
	);
	void on_mesh_block_exit(const Vector3i render_grid_position, const unsigned int lod_index);
	// Like `on_mesh_block_exit`, when the block will enter again because the bounds of the terrain changed. Instances
	// of edited data blocks are kept until then, also if they are not saved.
	void on_mesh_block_exit_before_reload(const Vector3i render_grid_position, const unsigned int lod_index);
	// To call when a block will not enter again after `on_mesh_block_exit_before_reload`, as it has no surface anymore
	void on_mesh_block_reload_canceled(const Vector3i render_grid_position, const unsigned int lod_index);
	// If true, the block did `on_mesh_block_exit_before_reload` and its instances are not loaded again yet
	bool is_mesh_block_reloading(const Vector3i render_grid_position, const unsigned int lod_index) const;
	// To call after `on_mesh_block_enter` if the mesh is out of date, so that instances without ground are removed
	void on_mesh_block_edited_before_enter(const Vector3i render_grid_position, const unsigned int lod_index);
	void on_area_edited(Box3i p_voxel_box);
	void on_body_removed(Vector3i data_block_position, unsigned int render_block_index, unsigned int instance_index);
	void on_scene_instance_removed(
			Vector3i data_block_position,
			unsigned int render_block_index,
			unsigned int instance_index
	);
	void on_scene_instance_modified(Vector3i data_block_position, unsigned int render_block_index);
	void on_data_block_saved(Vector3i data_grid_position, unsigned int lod_index, uint64_t save_id);
	// Forgets changes that are not saved yet or could not be saved. They belong to the previous stream.
	void discard_unsaved_blocks();

	// Internal properties

	void set_mesh_block_size_po2(unsigned int p_mesh_block_size_po2);
	void set_data_block_size_po2(unsigned int p_data_block_size_po2);
	void update_mesh_lod_distances_from_parent();

	int get_library_item_id_from_render_block_index(unsigned render_block_index) const;

	// Debug

	int debug_get_block_count() const;
	void debug_get_instance_counts(StdUnorderedMap<uint32_t, uint32_t> &counts_per_layer) const;
	void debug_dump_as_scene(String fpath) const;
	Node *debug_dump_as_nodes() const;

	void debug_set_draw_enabled(bool enabled);
	bool debug_is_draw_enabled() const;

	enum DebugDrawFlag { //
		DEBUG_DRAW_ALL_BLOCKS,
		DEBUG_DRAW_EDITED_BLOCKS,
		DEBUG_DRAW_FLAGS_COUNT
	};

	void debug_set_draw_flag(DebugDrawFlag flag_index, bool enabled);
	bool debug_get_draw_flag(DebugDrawFlag flag_index) const;

	Dictionary debug_get_block_infos(const Vector3 world_position, const int item_id);

	// Editor

#ifdef TOOLS_ENABLED
#if defined(ZN_GODOT)
	PackedStringArray get_configuration_warnings() const override;
#elif defined(ZN_GODOT_EXTENSION)
	PackedStringArray _get_configuration_warnings() const override;
#endif
	virtual void get_configuration_warnings(PackedStringArray &warnings) const;
#endif

protected:
	void _notification(int p_what);

private:
	struct Layer;
	struct Lod;

	void process();
	void process_task_results();
	void process_mesh_lods();
	void process_collision_distances();
	void process_fading();
	void retry_failed_loads();

	void add_layer(int layer_id, int lod_index);
	void remove_layer(int layer_id);
	static void clear_kept_layer(Lod &lod, const int layer_id);
	unsigned int create_block(
			Layer &layer,
			const uint16_t layer_id,
			const Vector3i grid_position,
			const uint32_t load_id
	);
	void remove_block(const unsigned int block_index, const bool with_fade_out);
	uint8_t get_octants_in_bounds(const Vector3i render_grid_position) const;
	void set_world(World3D *world);
	void clear_blocks();
	void clear_blocks_in_layer(int layer_id);
	void clear_layers();
	void update_visibility();
	SaveBlockDataTask *save_block(
			Vector3i data_grid_pos,
			int lod_index,
			std::shared_ptr<AsyncDependencyTracker> tracker,
			bool with_flush,
			bool cache_while_saving
	);

	// Get a layer assuming it exists
	Layer &get_layer(int id);
	const Layer &get_layer_const(int id) const;

	// Creates blocks of the layer where there is a mesh, or updates the existing ones
	void regenerate_layer(uint16_t layer_id, bool regenerate_blocks);
	void save_modified_blocks_of_layer(const int layer_id);
	void update_layer_meshes(int layer_id);
	void update_layer_scenes(int layer_id);
	// If `only_layer_id` is -1, blocks of all layers at this LOD are created
	void create_render_blocks(
			const Vector3i grid_position,
			const int lod_index,
			Array surface_arrays,
			const int32_t vertex_range_end,
			const int32_t index_range_end,
			const int only_layer_id = -1
	);
	// Requests loading instances of blocks that are in the loading state, and have the last load ID
	void push_loading_task(
			const Vector3i render_grid_position,
			const int lod_index,
			Array surface_arrays,
			const int32_t vertex_range_end,
			const int32_t index_range_end,
			StdVector<uint16_t> &&pending_layer_ids
	);
	void increment_last_load_id();

	struct Block;

	class IAreaOperation {
	public:
		struct Result {
			bool modified;
		};
		virtual ~IAreaOperation() {}
		virtual Result execute(Block &block) = 0;
	};

	void do_area_operation(const AABB p_aabb, IAreaOperation &op);
	static Box3i get_voxel_box(const AABB &aabb);
	void do_area_operation(const Box3i p_voxel_box, IAreaOperation &op);

#ifdef TOOLS_ENABLED
	void process_gizmos();
#endif

	struct SceneInstance {
		// Owned by the scene tree.
		VoxelInstanceComponent *component = nullptr;
		Node3D *root = nullptr;
	};

	Vector3 get_block_origin(const Block &block) const;
	Vector3i get_data_block_position(const Block &block, const Vector3 instance_position_in_block) const;
	void mark_moved_scenes_as_modified(const unsigned int lod_index, const Vector3i render_grid_position);

	SceneInstance create_scene_instance(
			const VoxelInstanceLibrarySceneItem &scene_item,
			int instance_index,
			unsigned int block_index,
			Transform3D transform
	);

	void update_block_from_transforms(
			int block_index,
			Span<const Transform3f> transforms,
			const Vector3i grid_position,
			Layer &layer,
			const VoxelInstanceLibraryItem &item_base,
			const uint16_t layer_id,
			World3D &world,
			const Transform3D &block_transform,
			const Vector3 block_local_position
	);

	void update_multimesh_block_from_transforms(
			Block &block,
			const unsigned int block_index,
			const Transform3D &block_global_transform,
			const Vector3 block_local_position,
			Span<const Transform3f> transforms,
			const VoxelInstanceLibraryMultiMeshItem &item,
			World3D &world
	);

	void update_scene_block_from_transforms(
			Block &block,
			const unsigned int block_index,
			const Vector3 block_local_position,
			Span<const Transform3f> transforms,
			const VoxelInstanceLibrarySceneItem &scene_item
	);

	void update_multimesh_block_colliders(
			Block &block,
			const uint32_t block_index,
			const InstanceLibraryMultiMeshItemSettings &settings,
			Span<const Transform3f> transforms,
			const Vector3 block_local_position
	);

	void destroy_multimesh_block_colliders(Block &block);

	void on_library_item_changed(int item_id, IInstanceLibraryItemListener::ChangeType change) override;

	struct MMRemovalAction {
		struct Context {
			VoxelInstancer *instancer = nullptr;
			// Keeps the item alive, because user code can remove it from the library
			Ref<VoxelInstanceLibraryMultiMeshItem> item;
		};
		Context context;

		typedef void (*Callback)(const Context &, const Transform3D &);
		Callback callback = nullptr;

		inline bool is_valid() const {
			return callback != nullptr;
		}

		inline void call(const Transform3D &t) const {
#ifdef DEV_ENABLED
			ZN_ASSERT(callback != nullptr);
#endif
			(*callback)(context, t);
		}
	};

	// Removal actions can run user code, which can edit the terrain, remove more instances or unload blocks. So they
	// are collected while instances are removed, and run when nothing refers to blocks anymore.
	class PendingRemovalActions {
	public:
		void add(const MMRemovalAction &action, const Transform3D &trans);
		// Must be the last thing an operation does, because user code can also destroy the instancer.
		void run();

	private:
		struct PendingAction {
			MMRemovalAction action;
			Transform3D transform;
		};
		StdVector<PendingAction> _actions;
	};

	static MMRemovalAction get_mm_removal_action(VoxelInstancer *instancer, VoxelInstanceLibraryMultiMeshItem *mm_item);

	enum RenderBlockState { //
		RENDER_BLOCK_NOT_LOADED,
		RENDER_BLOCK_LOADING,
		// Some items are loading, others are there
		RENDER_BLOCK_PARTLY_LOADED,
		RENDER_BLOCK_LOADED
	};

	RenderBlockState get_render_block_state(
			const unsigned int lod_index,
			const Vector3i render_grid_position,
			const bool only_persistent
	) const;
	void apply_edits_made_while_loading();

	// Only processes render blocks touching the box
	void remove_instances_in_sphere_and_box(
			const Vector3 center,
			const float radius,
			const Box3i voxel_box,
			PendingRemovalActions &pending_actions
	);

	// If `only_lod_index` is -1, all render blocks touching the box are processed. Otherwise, only the given one.
	void remove_floating_instances(
			const Box3i voxel_box,
			const int only_lod_index,
			const Vector3i only_render_block,
			InstanceGroundFinder &blocky_ground_finder,
			PendingRemovalActions &pending_actions
	);

#ifdef VOXEL_INSTANCER_USE_SPECIALIZED_FLOATING_INSTANCE_REMOVAL_IMPLEMENTATION
	// `ground_finder` is null if the terrain has SDF. Returns true if instances were removed.
	static bool remove_floating_multimesh_instances(
			Block &block,
			const Transform3D &parent_transform,
			const Box3i p_voxel_box,
			const VoxelTool &voxel_tool,
			InstanceGroundFinder *ground_finder,
			const int block_size_po2,
			const float sd_threshold,
			const float sd_offset,
			const bool bidirectional,
			const MMRemovalAction &removal_action,
			PendingRemovalActions &pending_actions
	);

	bool remove_floating_scene_instances(
			Block &block,
			const Box3i p_voxel_box,
			const VoxelTool &voxel_tool,
			InstanceGroundFinder *ground_finder,
			const float sd_threshold,
			const float sd_offset,
			const bool bidirectional
	);
#endif

	// Transforms of multimesh instances must be accessed with these, so it also works without a renderer
	static Transform3D get_multimesh_instance_transform(
			const Block &block,
			const MultiMesh &multimesh,
			const unsigned int instance_index
	);
	static void set_multimesh_instance_transform(
			Block &block,
			MultiMesh &multimesh,
			const unsigned int instance_index,
			const Transform3D &transform
	);

	static void get_instance_positions_local(
			const Block &block,
			const unsigned int base_block_size,
			StdVector<Vector3f> &dst_positions,
			StdVector<Vector3f> *dst_normals
	);

	static void get_instance_transforms_local(const Block &block, StdVector<Transform3f> &dst);

	void remove_instances_by_index(
			Block &block,
			const uint32_t base_block_size,
			Span<const uint32_t> ascending_indices,
			const MMRemovalAction &mm_removal_action,
			PendingRemovalActions &pending_actions
	);

	void remove_scene_instances_by_index(Block &block, Span<const uint32_t> ascending_indices);

	static void remove_multimesh_instances_by_index(
			Block &block,
			const uint32_t base_block_size,
			Span<const uint32_t> ascending_indices,
			const MMRemovalAction &action,
			PendingRemovalActions &pending_actions
	);

	static void update_mesh_from_mesh_lod(
			Block &block,
			const InstanceLibraryMultiMeshItemSettings &settings,
			bool hide_beyond_max_lod,
			bool instancer_is_visible
	);

	Dictionary _b_debug_get_instance_counts() const;
#ifdef VOXEL_TESTS
	// Hold back results of loading tasks that are not processed yet, to test every order they can arrive in.
	// If the item ID is -1, results of all items are held.
	void _b_debug_hold_loading_results(const int item_id);
	void _b_debug_release_loading_results();
	// Gets how many render blocks wait to load again because of changed bounds, and how many areas are remembered that
	// were edited while blocks were loading
	Vector2i _b_debug_get_reload_counts() const;
	// Gets how many render blocks have a multimesh the rendering server can draw
	int _b_debug_get_shown_multimesh_count() const;
#endif

	static void _bind_methods();

	// TODO Rename RenderBlock?
	struct Block {
		uint16_t layer_id = 0;
		// Distance-based LOD index.
		// Can be one index higher than max mesh lod count in case it should hide beyond last LOD
		uint8_t current_mesh_lod = 0;
		// LOD index corresponding to the terrain's ground chunk system
		uint8_t lod_index = 0;
		// If true, the block is waiting to be populated asynchronously. We create blocks in this state so when async
		// generation completes, we can check if the block is still present. Such a block must not be saved, because it
		// looks as if it had no instances.
		bool loading = false;
		// If true, the block is still loading, but no task does it, because the stream could not read it. It loads
		// again later, see `Lod::failed_loads`.
		bool load_failed = false;
		// Load that populates or populated the block, 0 if there was none. Results of older loads can still arrive
		// after it is done, and are out of date.
		uint32_t load_id = 0;
		// Surface that the load uses, only while loading. If the load has to start again, it is not always possible to
		// get it from the terrain: there is no mesh if the viewer only needs collisions.
		Array loading_surface_arrays;
		int32_t loading_vertex_range_end = -1;
		int32_t loading_index_range_end = -1;
		// Data blocks that were inside the bounds of the terrain when the block was created, one bit each. Others have
		// no instances here, but can have saved ones, so they must not be saved.
		uint8_t octants_in_bounds = 0xff;
		// Used for distance-filtered colliders feature
		bool distance_colliders_active = false;
		// Position in mesh block coordinate system
		Vector3i grid_position;
		zylann::godot::DirectMultiMeshInstance multimesh_instance;
		// Copy of the transforms of the multimesh, only if Godot does not store them (without a renderer). Otherwise
		// empty. Can have more than the visible instances.
		StdVector<Transform3f> multimesh_transforms;
		// For physics we use nodes because it's easier to manage.
		// Such instances may be less numerous.
		// If the item associated to this block has no collisions, this will be empty.
		// Indices in the vector correspond to index of the instance in multimesh.
		StdVector<VoxelInstancerRigidBody *> bodies;
		StdVector<SceneInstance> scene_instances;
	};

	struct Layer {
		unsigned int lod_index;
		// Blocks indexed by grid position.
		// Keys follow the mesh block coordinate system.
		StdUnorderedMap<Vector3i, unsigned int> blocks;
	};

	struct MeshLodDistances {
		// Multimesh LOD updates based on the distance between the camera and the center of the block.
		// Two distances are used to implement hysteresis, which allows to avoid oscillating too fast between lods.

		// TODO Need to investigate if Godot 4 implements LOD for multimeshes
		// Despite this, due to how Godot 4 implements LOD, it may still be beneficial to have a custom LOD system,
		// so we can switch to impostors rather than only decimating geometry

		// Distance above which the mesh starts being used, taking precedence over meshes of lower distance.
		float enter_distance_squared;
		// Distance under which the mesh stops being used
		float exit_distance_squared;
	};

	struct RemovedSphere {
		Vector3 center;
		float radius;
	};

	static void remember_removed_sphere(StdVector<RemovedSphere> &spheres, const Vector3 center, const float radius);

	struct Lod : public NonCopyable {
		// Unordered list of layer IDs using this LOD level.
		StdVector<int> layers;

		// Blocks that have unsaved changes.
		// Keys follows the data block coordinate system.
		// Can contain coordinates where no instance blocks are present (can happen because of support for render blocks
		// being twice as big; not ideal, but shouldn't cause issues)
		StdUnorderedSet<Vector3i> modified_blocks;

		// This is a temporary place to store loaded instances data while it's not visible yet.
		// These instances are user-authored ones. If a block does not have an entry there,
		// it will get generated instances.
		// Keys follows the data block coordinate system.
		// Can't use Godot's `HashMap` because it lacks move semantics.
		// StdUnorderedMap<Vector3i, UniquePtr<InstanceBlockData>> loaded_instances_data;

		// Blocks that contain edited data (not generated).
		// Keys follows the data block coordinate system.
		StdUnorderedSet<Vector3i> edited_data_blocks;

		// Blocks modified since they were loaded, which are saved now.
		// Keys follows the data block coordinate system.
		StdUnorderedSet<Vector3i> saved_blocks;

		// Areas edited while the instances of a render block were loading. Applied when all of them are there, also if
		// the block unloads before and loads again later.
		// Keys follow the mesh block coordinate system.
		StdUnorderedMap<Vector3i, StdVector<Box3i>> edits_while_loading;

		// Render blocks that exited because of changed bounds, until all their instances are loaded again. Has the
		// instances of their edited data blocks.
		// Keys follow the mesh block coordinate system.
		StdUnorderedMap<Vector3i, StdVector<KeptInstanceLayer>> reloading_blocks;

		// Areas where instances were removed while a render block was loading or in `reloading_blocks`. Applied like
		// `edits_while_loading`.
		// Keys follow the mesh block coordinate system.
		StdUnorderedMap<Vector3i, StdVector<RemovedSphere>> removals_while_loading;

		// Render blocks with items of which the stream could not read the instances, until these are loaded,
		// and how many times they were tried again. Keys follow the mesh block coordinate system.
		StdUnorderedMap<Vector3i, unsigned int> failed_loads;

		std::shared_ptr<InstancerQuickReloadingCache> quick_reload_cache;

		// FixedArray<MeshLodDistances, VoxelInstanceLibraryMultiMeshItem::MAX_MESH_LODS> mesh_lod_distances;

		inline bool is_edited(const Vector3i data_block_pos) const {
			return edited_data_blocks.find(data_block_pos) != edited_data_blocks.end() ||
					modified_blocks.find(data_block_pos) != modified_blocks.end() ||
					saved_blocks.find(data_block_pos) != saved_blocks.end();
		}
	};

	UpMode _up_mode = UP_MODE_POSITIVE_Y;

	FixedArray<Lod, MAX_LOD> _lods;

	// Does not have nulls. Indices matter.
	StdVector<UniquePtr<Block>> _blocks;

	// Each layer corresponds to a library item. Addresses of values in the map are expected to be stable.
	StdUnorderedMap<int, Layer> _layers;

	Ref<VoxelInstanceLibrary> _library;

	VoxelNode *_parent = nullptr;
	unsigned int _parent_data_block_size_po2 = constants::DEFAULT_BLOCK_SIZE_PO2;
	unsigned int _parent_mesh_block_size_po2 = constants::DEFAULT_BLOCK_SIZE_PO2;
	FixedArray<float, MAX_LOD> _mesh_lod_distances;
	// Vector3 _mesh_lod_last_update_camera_position;
	// float _mesh_lod_update_camera_threshold_distance = 8.f;
	unsigned int _mesh_lod_time_sliced_block_index = 0;
	uint32_t _mesh_lod_update_budget_microseconds = 500;

	unsigned int _collision_distance_time_sliced_block_index = 0;
	uint32_t _collision_distance_update_budget_microseconds = 500;

	std::shared_ptr<InstancerTaskOutputQueue> _loading_results;
#ifdef VOXEL_TESTS
	std::shared_ptr<InstancerTaskOutputQueue> _debug_held_loading_results;
#endif
	uint32_t _last_load_id = 0;

	// While the stream can't read blocks, only one is tried again at a time, less and less often. Each attempt can take
	// long, for example when a database is locked. When it works, all others are loaded.
	uint32_t _load_retry_delay_ms = 0;
	// 0 if no retry is planned
	uint64_t _load_retry_time_ms = 0;
	// Load of the block that is tried, 0 if there is none
	uint32_t _load_retry_id = 0;
	bool _load_retry_worked = false;

	struct FadingInBlock {
		uint16_t layer_id = 0;
		Vector3i grid_position;
		float progress = 0.f;
	};

	struct FadingOutBlock {
		float progress = 0.f;
		zylann::godot::DirectMultiMeshInstance multimesh_instance;
	};

	StdVector<FadingInBlock> _fading_in_blocks;
	StdVector<FadingOutBlock> _fading_out_blocks;
	float _fading_duration = 0.3f;
	bool _fading_enabled = false;

#ifdef TOOLS_ENABLED
	zylann::godot::DebugRenderer _debug_renderer;
	bool _gizmos_enabled = false;
	uint8_t _debug_draw_flags = 0;
#endif
};

} // namespace voxel
} // namespace zylann

VARIANT_ENUM_CAST(zylann::voxel::VoxelInstancer::UpMode);
VARIANT_ENUM_CAST(zylann::voxel::VoxelInstancer::DebugDrawFlag);

#endif // VOXEL_INSTANCER_H
