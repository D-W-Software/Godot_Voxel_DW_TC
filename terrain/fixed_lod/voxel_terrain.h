#ifndef VOXEL_TERRAIN_H
#define VOXEL_TERRAIN_H

#include "../../constants/voxel_constants.h"
#include "../../engine/meshing_dependency.h"
#include "../../storage/voxel_data.h"
#include "../../storage/voxel_light.h"
#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_unordered_set.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/core/gdvirtual.h"
#include "../../util/godot/memory.h"
#include "../../util/math/box3i.h"
#include "../unreadable_blocks.h"
#include "../voxel_data_block_enter_info.h"
#include "../voxel_mesh_map.h"
#include "../voxel_node.h"
#include "mesh_block_visibility.h"
#include "voxel_mesh_block_vt.h"
#include "voxel_terrain_multiplayer_synchronizer.h"

#ifdef TOOLS_ENABLED
#include "../../util/godot/debug_renderer.h"
#endif

namespace zylann {

class AsyncDependencyTracker;

namespace voxel {

class VoxelTool;
class VoxelSaveCompletionTracker;
class VoxelTerrainMultiplayerSynchronizer;
class BufferedTaskScheduler;
struct VoxelTerrainLightTaskOutput;

#ifdef VOXEL_ENABLE_INSTANCER
class VoxelInstancer;
#endif

// Infinite paged terrain made of voxel blocks all with the same level of detail.
// Voxels are polygonized around the viewer by distance in a large cubic space.
// Data is streamed using a VoxelStream.
class VoxelTerrain : public VoxelNode {
	GDCLASS(VoxelTerrain, VoxelNode)
public:
	// Maximum view distance when any terrain boundary is larger than it
	static const unsigned int MAX_VIEW_DISTANCE_FOR_LARGE_VOLUME = 512;

	VoxelTerrain();
	~VoxelTerrain();

	void set_stream(Ref<VoxelStream> p_stream) override;
	Ref<VoxelStream> get_stream() const override;

	void set_generator(Ref<VoxelGenerator> p_generator) override;
	Ref<VoxelGenerator> get_generator() const override;

	void set_mesher(Ref<VoxelMesher> mesher) override;
	Ref<VoxelMesher> get_mesher() const override;

	unsigned int get_data_block_size_pow2() const;
	inline unsigned int get_data_block_size() const {
		return 1 << get_data_block_size_pow2();
	}
	// void set_data_block_size_po2(unsigned int p_block_size_po2);

	unsigned int get_mesh_block_size_pow2() const;
	inline unsigned int get_mesh_block_size() const {
		return 1 << get_mesh_block_size_pow2();
	}
	void set_mesh_block_size(unsigned int p_block_size);

	void post_edit_voxel(Vector3i pos);
	// `update_mesh` is false if the edit cannot change meshes nor light (voxel metadata)
	void post_edit_area(Box3i box_in_voxels, bool update_mesh);
	// Fork addition: same for an edit that can change meshes and light, if it is known which blocks in the box it
	// concerns. Only `changed_blocks` are marked as modified, and only the meshes of `blocks_to_mesh` are updated.
	// These are data blocks that have changed voxels in them or right beside them. Everything else is done with the
	// box.
	void post_edit_blocks(
			const Box3i box_in_voxels,
			Span<const Vector3i> changed_blocks,
			StdVector<Vector3i> blocks_to_mesh
	);

	void set_generate_collisions(bool enabled);
	bool get_generate_collisions() const {
		return _generate_collisions;
	}

	void set_collision_layer(int layer);
	int get_collision_layer() const;

	void set_collision_mask(int mask);
	int get_collision_mask() const;

	void set_collision_margin(float margin);
	float get_collision_margin() const;

	int get_max_view_distance() const;
	void set_max_view_distance(int distance_in_voxels);

	// Fork patch: mesh blocks further than this many mesh blocks from the camera are not drawn (0 = off).
	int get_mesh_visibility_range() const;
	void set_mesh_visibility_range(int distance_in_blocks);

	void set_block_enter_notification_enabled(bool enable);
	bool is_block_enter_notification_enabled() const;

	void set_area_edit_notification_enabled(bool enable);
	bool is_area_edit_notification_enabled() const;

	void set_automatic_loading_enabled(bool enable);
	bool is_automatic_loading_enabled() const;

	// Fork patch: whether light uses the surface heights of the generator (see `VoxelGenerator::get_surface_heights`).
	void set_light_surface_heights_enabled(bool enable);
	bool is_light_surface_heights_enabled() const;

	// Fork patch: block light and sky light, computed on voxel threads (see storage/voxel_light.h).
	void set_light_enabled(bool enable);
	bool is_light_enabled() const;
	// Whether the light channel belongs to lighting: it must then be neither copied, saved, sent nor pasted.
	bool may_light_be_written() const;

	// Fork patch: colored block light, used together with `light_enabled`.
	void set_colored_light_enabled(bool enable);
	bool is_colored_light_enabled() const;

	// Takes the light channel out of a mask of channels if `may_light_be_written`.
	uint8_t exclude_computed_light(uint8_t channels_mask) const;

	// Fork patch: hides mesh blocks the camera cannot see through open space (see mesh_block_visibility.h).
	void set_occlusion_culling_enabled(bool enable);
	bool is_occlusion_culling_enabled() const;

	// Hidden blocks still cast shadows
	void set_occlusion_culling_keep_shadows(bool enable);
	bool is_occlusion_culling_keep_shadows() const;

	void set_occlusion_culling_camera_path(NodePath path);
	NodePath get_occlusion_culling_camera_path() const;

	void set_material_override(Ref<Material> material);
	Ref<Material> get_material_override() const;

#ifdef VOXEL_ENABLE_GPU
	void set_generator_use_gpu(bool enabled);
	bool get_generator_use_gpu() const;
#endif

	VoxelData &get_storage() const override;

	std::shared_ptr<VoxelData> get_storage_shared() const {
		return _data;
	}

	Ref<VoxelTool> get_voxel_tool() override;

	// Creates or overrides whatever block data there is at the given position.
	// The use case is multiplayer, client-side.
	// If no local viewer is actually in range, the data will not be applied and the function returns `false`.
	bool try_set_block_data(Vector3i position, std::shared_ptr<VoxelBuffer> &voxel_data);

	bool has_data_block(Vector3i position) const;

	void set_bounds(Box3i box);
	Box3i get_bounds() const;
	// Fork patch: bounds that loaded blocks are based on. New bounds apply in the next update.
	Box3i get_applied_bounds() const {
		return _last_bounds_in_voxels;
	}

	void restart_stream() override;
	void remesh_all_blocks() override;

	// Asks to generate (or re-generate) a block at the given position asynchronously.
	// If the block already exists once the block is generated, it will be cancelled.
	// If the block is out of range of any viewer, it will be cancelled.
	void generate_block_async(Vector3i block_position);

	struct Stats {
		int updated_blocks = 0;
		int dropped_block_loads = 0;
		int dropped_block_meshs = 0;
		uint32_t time_detect_required_blocks = 0;
		uint32_t time_request_blocks_to_load = 0;
		uint32_t time_process_load_responses = 0;
		uint32_t time_request_blocks_to_update = 0;
		// Fork patch: occlusion culling
		uint32_t time_occlusion_culling = 0;
		// Fork patch: lighting. Main-thread time of the last frame, and totals of the finished lighting tasks.
		uint32_t time_process_light = 0;
		uint64_t light_tasks = 0;
		uint64_t light_task_usec_total = 0;
		uint32_t light_task_usec_max = 0;
		uint64_t light_blocks_lit = 0;
	};

	const Stats &get_stats() const;

	// struct BlockToSave {
	// 	std::shared_ptr<VoxelBuffer> voxels;
	// 	Vector3i position;
	// };

	Node3D *convert_to_nodes(const BitField<NodeConversionFlags> flags) const override;

	// Debug

	enum DebugDrawFlag {
		DEBUG_DRAW_VOLUME_BOUNDS = 0,
		DEBUG_DRAW_VISUAL_AND_COLLISION_BLOCKS = 1,
		DEBUG_DRAW_VOXEL_METADATA = 2,

		DEBUG_DRAW_FLAGS_COUNT = 3
	};

	void debug_set_draw_enabled(bool enabled);
	bool debug_is_draw_enabled() const;

	void debug_set_draw_flag(DebugDrawFlag flag_index, bool enabled);
	bool debug_get_draw_flag(DebugDrawFlag flag_index) const;

	void debug_set_draw_shadow_occluders(bool enable);
	bool debug_get_draw_shadow_occluders() const;

	// Internal

#ifdef VOXEL_ENABLE_INSTANCER
	void set_instancer(VoxelInstancer *instancer);
#endif
	void get_meshed_block_positions(StdVector<Vector3i> &out_positions) const;
	Array get_mesh_block_surface(Vector3i block_pos) const;

	VolumeID get_volume_id() const override {
		return _volume_id;
	}

	std::shared_ptr<StreamingDependency> get_streaming_dependency() const override {
		return _streaming_dependency;
	}

	void get_viewers_in_area(StdVector<ViewerID> &out_viewer_ids, Box3i voxel_box) const;

	void set_multiplayer_synchronizer(VoxelTerrainMultiplayerSynchronizer *synchronizer);
	const VoxelTerrainMultiplayerSynchronizer *get_multiplayer_synchronizer() const;
	// Fork patch: must run before blocks of a server are added
	void update_multiplayer_role();

#ifdef TOOLS_ENABLED
	void get_configuration_warnings(PackedStringArray &warnings) const override;
#endif // TOOLS_ENABLED

	void on_format_changed() override;

protected:
	void _notification(int p_what);

	void _on_gi_mode_changed() override;
	void _on_shadow_casting_changed() override;
	void _on_render_layers_mask_changed() override;

private:
	float get_mesh_visibility_range_end() const;
	void process();
	void process_viewers();
	void process_viewer_data_box_change(
			const ViewerID viewer_id,
			const Box3i prev_data_box,
			const Box3i new_data_box,
			const bool can_load_blocks
	);
	// void process_received_data_blocks();
	void process_meshing();
	void apply_mesh_update(const VoxelEngine::BlockMeshOutput &ob);
	bool try_merge_mesh_request(
			const VoxelMeshBlockVT &mesh_block,
			const Span<const std::shared_ptr<VoxelBuffer>> buffers,
			const bool require_visual,
			const bool collision_hint
	) const;
	void apply_data_block_response(VoxelEngine::BlockDataOutput &ob);

	void _on_stream_params_changed();
	// void _set_block_size_po2(int p_block_size_po2);
	// void make_all_view_dirty();
	void start_updater();
	void stop_updater();
	void start_streamer();
	void stop_streamer();
	void reset_map();
	void clear_mesh_map();

	// void view_data_block(Vector3i bpos, uint32_t viewer_id, bool require_notification);
	void view_mesh_block(Vector3i bpos, bool mesh_flag, bool collision_flag);
	// void unview_data_block(Vector3i bpos);
	void unview_mesh_block(Vector3i bpos, bool mesh_flag, bool collision_flag);
	// void unload_data_block(Vector3i bpos);
	void unload_mesh_block(Vector3i bpos);
	// Fork patch: unloads queued by viewer box changes, processed under a time budget
	void process_queued_unloads();
	void emit_queued_mesh_block_exited_signals();
	void flush_queued_data_block_unloaded(Vector3i bpos);
	// void make_data_block_dirty(Vector3i bpos);
	void try_schedule_mesh_update(VoxelMeshBlockVT &block);
	void update_blocks_at_changed_bounds();
	void try_schedule_mesh_update_from_data(const Box3i &box_in_voxels);
	void schedule_mesh_updates_of_edit(const Box3i &box_in_voxels, Span<const Vector3i> blocks_to_mesh);
	void on_area_modified(Box3i box_in_voxels, bool update_mesh, StdVector<Vector3i> blocks_to_mesh);

	// Fork patch: lighting
	void queue_light_block(Vector3i bpos);
	void unqueue_light_block(Vector3i bpos);
	void queue_light_box(Box3i box_in_voxels, StdVector<Vector3i> blocks_to_mesh);
	void update_light_table();
	bool has_colored_light_mismatch() const;
	void report_colored_light_mismatch();
	void relight_all_blocks();
	void mesh_late_light_edits();
	void process_light_results();
	void start_light_tasks();
	void emit_queued_light_signals();
	void process_light();
	void cancel_light();
	bool is_light_pending_in_area(const Box3i &data_blocks_box) const;

	// Fork patch: occlusion culling
	void process_occlusion_culling();
	bool get_occlusion_culling_viewpoint(Vector3 &out_position) const;
	void set_all_mesh_blocks_occlusion_visible();
	void update_mesh_block_visibility(VoxelMeshBlockVT &block) const;
	void update_occlusion_culling_block(const VoxelMeshBlockVT &block);
	Box3i get_viewers_mesh_box() const;

	void save_all_modified_blocks(bool with_copy, std::shared_ptr<AsyncDependencyTracker> tracker) override;
	void get_viewer_pos_and_direction(Vector3 &out_pos, Vector3 &out_direction) const;
	void process_unreadable_blocks();
	void send_data_load_requests();
	void queue_failed_saves();
	void consume_block_data_save_requests(
			BufferedTaskScheduler &task_scheduler,
			std::shared_ptr<AsyncDependencyTracker> saving_tracker,
			bool with_flush
	);

	void emit_data_block_loaded(Vector3i bpos);
	void emit_data_block_unloaded(Vector3i bpos);

	void emit_mesh_block_entered(Vector3i bpos);
	void emit_mesh_block_exited(Vector3i bpos);

	bool try_get_paired_viewer_index(ViewerID id, size_t &out_i) const;

	void notify_data_block_enter(const VoxelDataBlock &block, Vector3i bpos, ViewerID viewer_id);

	bool is_area_meshed(const Box3i &box_in_voxels) const;

#ifdef TOOLS_ENABLED
	void process_debug_draw();
#endif

	// Called each time a data block enters a viewer's area.
	// This can be either when the block exists and the viewer gets close enough, or when it gets loaded.
	// This only happens if data block enter notifications are enabled.
	GDVIRTUAL1(_on_data_block_entered, VoxelDataBlockEnterInfo *);

	// Called each time voxels are edited within a region.
	GDVIRTUAL2(_on_area_edited, Vector3i, Vector3i);

	static void _bind_methods();

	// Bindings
	Vector3i _b_voxel_to_data_block(Vector3 pos) const;
	Vector3i _b_data_block_to_voxel(Vector3i pos) const;
	// void _force_load_blocks_binding(Vector3 center, Vector3 extents) { force_load_blocks(center, extents); }
	void _b_save_block(Vector3i p_block_pos);
	void _b_set_bounds(AABB aabb);
	AABB _b_get_bounds() const;
	bool _b_try_set_block_data(Vector3i position, Ref<godot::VoxelBuffer> voxel_data);
	Dictionary _b_get_statistics() const;
#ifdef VOXEL_TESTS
	// Gets how many meshes (X) and shadow occluders (Y) of mesh blocks the rendering server can draw
	Vector2i _b_debug_get_shown_mesh_counts() const;
#endif
	PackedInt32Array _b_get_viewer_network_peer_ids_in_area(Vector3i area_origin, Vector3i area_size) const;
	void _b_rpc_receive_block(PackedByteArray data);
	void _b_rpc_receive_area(PackedByteArray data);
	bool _b_is_area_meshed(AABB aabb) const;

	VolumeID _volume_id;

	// Paired viewers are VoxelViewers which intersect with the boundaries of the volume
	struct PairedViewer {
		struct State {
			Vector3i local_position_voxels;
			Box3i data_box; // In block coordinates
			Box3i mesh_box;
			int horizontal_view_distance_voxels = 0;
			int vertical_view_distance_voxels = 0;
			bool requires_collisions = false;
			bool requires_meshes = false;
		};
		ViewerID id;
		State state;
		State prev_state;
	};

	StdVector<PairedViewer> _paired_viewers;
	// Fork patch: bounds when viewers were last processed, to detect when they change
	Box3i _last_bounds_in_voxels;

	// Voxel storage. Using a shared_ptr so threaded tasks can use it safely.
	std::shared_ptr<VoxelData> _data;

	// Mesh storage
	VoxelMeshMap<VoxelMeshBlockVT> _mesh_map;
	uint32_t _mesh_block_size_po2 = constants::DEFAULT_BLOCK_SIZE_PO2;

	unsigned int _max_view_distance_voxels = 128;
	// Fork patch, in mesh blocks
	unsigned int _mesh_visibility_range = 0;

	// TODO Terrains only need to handle the visible portion of voxels, which reduces the bounds blocks to handle.
	// Therefore, could a simple grid be better to use than a hashmap?

	struct LoadingBlock {
		RefCount viewers;
		// TODO Optimize allocations here
		StdVector<ViewerID> viewers_to_notify;
		// Fork patch: true while its position is in `_blocks_pending_load` and the request is not sent yet. Cancelled
		// blocks are not searched out of that list: entries whose loading block is gone, or already sent, are skipped.
		bool load_request_pending = false;
	};

	// Blocks currently being loaded.
	StdUnorderedMap<Vector3i, LoadingBlock> _loading_blocks;
	// Blocks that should be loaded on the next process call.
	// The order in that list does not matter.
	StdVector<Vector3i> _blocks_pending_load;
	// Fork patch: blocks of `_loading_blocks` that the stream could not read. They stay there until they are read.
	UnreadableBlocks _unreadable_blocks;
	UnreadableBlocksReport _unreadable_blocks_report;
	// Block meshes that should be updated on the next process call.
	// The order in that list does not matter.
	// Fork patch: unloaded blocks are not searched out of it; entries of blocks that are gone or no longer in the
	// update list are skipped.
	StdVector<Vector3i> _blocks_pending_update;
	// Fork patch: number of the last mesh request, among all blocks (they can be unloaded and loaded again)
	uint64_t _last_mesh_request = 0;
	// Fork patch: work left by viewer box changes, done a little each frame under a time budget (oldest first).
	// Mesh blocks whose mesh or collision viewers reached zero: they are hidden (or their collision disabled) right
	// away, and their mesh, collider and block are freed from here, unless they are viewed again first.
	StdVector<Vector3i> _mesh_blocks_to_unload;
	unsigned int _mesh_blocks_to_unload_begin = 0;
	// Loaded mesh blocks that lost their last viewer in the current update of viewers. `mesh_block_exited` is emitted
	// at the end of that update, because handlers could change what it iterates.
	StdVector<Vector3i> _mesh_blocks_exited_signals;
	// Data blocks unloaded whose `block_unloaded` signal is not emitted yet. The set holds the positions still due, so
	// a block loaded again first gets its `block_unloaded` before its `block_loaded`.
	StdVector<Vector3i> _data_blocks_unloaded_signals;
	unsigned int _data_blocks_unloaded_signals_begin = 0;
	StdUnorderedSet<Vector3i> _data_blocks_unloaded_signals_due;
	// Blocks that should be saved on the next process call.
	// The order in that list does not matter.
	StdVector<VoxelData::BlockToSave> _blocks_to_save;
	// Data blocks being saved. They are temporarily stored here until their newest version is saved, and are checked
	// first before loading new blocks. This is in case players leave an area and come back to it faster than saving,
	// because otherwise loading from stream would return an outdated version.
	// If saving fails, they stay here so the newest version is not lost as long as the terrain exists, and are saved
	// again when saving is requested. They also stay when the terrain restarts with the same stream.
	struct SavingBlock {
		std::shared_ptr<VoxelBuffer> voxels;
		uint64_t save_id = 0;
	};
	StdUnorderedMap<Vector3i, SavingBlock> _saving_blocks;
	// List of data blocks that will be used to simulate a loading response on the next process call.
	struct QuickReloadingBlock {
		std::shared_ptr<VoxelBuffer> voxels;
		Vector3i position;
	};
	StdVector<QuickReloadingBlock> _quick_reloading_blocks;

	Ref<VoxelMesher> _mesher;

	// Data stored with a shared pointer so it can be sent to asynchronous tasks, and these tasks can be cancelled by
	// setting a bool to false and re-instantiating the structure
	std::shared_ptr<StreamingDependency> _streaming_dependency;
	std::shared_ptr<MeshingDependency> _meshing_dependency;

	bool _generate_collisions = true;
	unsigned int _collision_layer = 1;
	unsigned int _collision_mask = 1;
	float _collision_margin = constants::DEFAULT_COLLISION_MARGIN;
	// bool _stream_enabled = false;
	bool _block_enter_notification_enabled = false;
	bool _area_edit_notification_enabled = false;
	// If enabled, VoxelViewers will cause blocks to automatically load around them.
	bool _automatic_loading_enabled = true;
	bool _generator_use_gpu = false;

	// Fork patch: lighting. Blocks and edited boxes waiting to be relit, grouped by region (columns of
	// LIGHT_REGION_SIZE^2 data blocks, key with Y = 0), data blocks not lit yet (with how many times they are queued or
	// being lit), the lighting tasks in progress (several at once, over regions whose footprints don't overlap), and
	// the blocks waiting for their `block_light_changed` signal.
	struct LightRegionQueue {
		StdVector<Vector3i> blocks;
		StdVector<Box3i> boxes;
		// Keys in `_light_edits_to_mesh`
		StdVector<uint32_t> edits_to_mesh;
		// How many times edits were lit instead of the blocks of this region, since blocks of it were last lit
		uint32_t times_passed_by_edits = 0;
	};
	// An edited box whose mesh update waits for its light, so it does not show with light of before the edit
	struct LightEditToMesh {
		Box3i box;
		// Data blocks in the box or beside it whose meshes need the update. If empty, all do.
		StdVector<Vector3i> blocks_to_mesh;
		// Meshed anyway from there
		uint64_t deadline_usec;
	};
	struct LightRunningTask {
		std::shared_ptr<VoxelTerrainLightTaskOutput> output;
		// In data blocks; only X and Z are used, as relighting a box reads and writes every block below it
		Box3i footprint;
		StdVector<uint32_t> edits_to_mesh;
	};
	bool _light_surface_heights_enabled = true;
	bool _light_enabled = false;
	bool _colored_light_enabled = false;
	// Blocks may still hold colored light after light is turned off. Region files would refuse to save them.
	bool _colored_light_was_computed = false;
	bool _colored_light_mismatch_was_reported = false;
	// Light properties of the library's models, and the bake they come from (see `blocky::BakedLibrary::bake_id`)
	light::LightTable _light_table;
	uint32_t _light_table_bake_id = 0;
	StdUnorderedMap<uint32_t, LightEditToMesh> _light_edits_to_mesh;
	uint32_t _light_next_edit_id = 0;
	StdUnorderedMap<Vector3i, LightRegionQueue> _light_queues;
	unsigned int _light_queued_count = 0;
	StdUnorderedMap<Vector3i, unsigned int> _light_unlit_blocks;
	StdVector<LightRunningTask> _light_tasks;
	StdVector<Vector3i> _light_signal_queue;
	size_t _light_signal_queue_head = 0;

	// Fork patch: occlusion culling. The grid is rebuilt from the mesh blocks when marked dirty, moved when the camera
	// or a viewer enters other blocks, and kept up to date block by block otherwise (`update_occlusion_culling_block`).
	// The flood runs again when the blocks around the camera change, or, when blocks were added or lost connections,
	// after 20 times the duration of the last flood, and at most `OCCLUSION_CULLING_STALE_FLOOD_INTERVAL_USEC` later.
	static constexpr uint64_t OCCLUSION_CULLING_STALE_FLOOD_INTERVAL_USEC = 250000;
	bool _occlusion_culling_enabled = false;
	bool _occlusion_culling_keep_shadows = true;
	bool _occlusion_culling_dirty = true;
	bool _occlusion_culling_has_prev_camera_position = false;
	// Some mesh blocks may be hidden
	bool _occlusion_culling_active = false;
	// The camera is not in a mesh block, so every block is shown
	bool _occlusion_culling_show_all = false;
	NodePath _occlusion_culling_camera_path;
	Vector3 _occlusion_culling_prev_camera_position;
	Vector3i _occlusion_culling_seed_min;
	Vector3i _occlusion_culling_seed_max;
	MeshBlockVisibilityGrid _occlusion_culling_grid;
	uint64_t _occlusion_culling_last_flood_usec = 0;
	uint64_t _occlusion_culling_last_flood_duration_usec = 0;

	Ref<Material> _material_override;

	zylann::godot::ObjectUniquePtr<VoxelDataBlockEnterInfo> _data_block_enter_info_obj;

	// References to external nodes.
#ifdef VOXEL_ENABLE_INSTANCER
	VoxelInstancer *_instancer = nullptr;
#endif
	VoxelTerrainMultiplayerSynchronizer *_multiplayer_synchronizer = nullptr;
	// Fork patch: if true, loaded blocks belong to a server. Remembered when the connection is lost or closed.
	bool _is_multiplayer_client = false;

	Stats _stats;

#ifdef TOOLS_ENABLED
	bool _debug_draw_enabled = false;
	uint8_t _debug_draw_flags = 0;

	zylann::godot::DebugRenderer _debug_renderer;

	bool _debug_draw_shadow_occluders = false;
#endif
};

} // namespace voxel
} // namespace zylann

VARIANT_ENUM_CAST(zylann::voxel::VoxelTerrain::DebugDrawFlag)

#endif // VOXEL_TERRAIN_H
