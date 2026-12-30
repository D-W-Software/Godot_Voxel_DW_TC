#include "voxel_pathfinder.h"
#include "../../constants/voxel_string_names.h"
#include "../../engine/streaming_dependency.h"
#include "../../engine/voxel_engine.h"
#include "../../util/errors.h"
#include "../../util/math/funcs.h"
#include "../../util/profiling.h"
#include <limits>
#include <utility>

namespace zylann::voxel {

VoxelPathfinder::~VoxelPathfinder() {
	_queue->cancel_all();
}

void VoxelPathfinder::set_terrain(VoxelTerrain *terrain) {
	if (terrain != get_terrain()) {
		_queue->end_all();
		_dependency = nullptr;
	}
	_terrain.set(terrain);
}

VoxelTerrain *VoxelPathfinder::get_terrain() const {
	return _terrain.get();
}

void VoxelPathfinder::set_table(Ref<VoxelPathTable> table) {
	_table = table;
}

Ref<VoxelPathTable> VoxelPathfinder::get_table() const {
	return _table;
}

UniquePtr<PathRequest> VoxelPathfinder::make_request(
		const Vector3 from,
		const Vector3 to,
		const Ref<VoxelPathAgent> &agent
) {
	const VoxelTerrain *terrain = get_terrain();
	ERR_FAIL_COND_V_MSG(terrain == nullptr, nullptr, "Can't search a path without a terrain");
	ERR_FAIL_COND_V_MSG(agent.is_null(), nullptr, "Can't search a path without an agent");
	ERR_FAIL_COND_V_MSG(
			!from.is_finite() || !to.is_finite(),
			nullptr,
			"Can't search a path from or to a position that is not finite"
	);
	const Ref<VoxelMesher> mesher = terrain->get_mesher();
	ERR_FAIL_COND_V_MSG(mesher.is_null(), nullptr, "Can't search a path in a terrain without a mesher");

	std::shared_ptr<const PathTableSettings> table_settings;
	if (_table.is_valid()) {
		table_settings = _table->get_shared_settings();
	}
	std::shared_ptr<const PathVoxels> path_voxels = _path_voxels_cache.get(mesher.ptr(), std::move(table_settings));
	if (path_voxels == nullptr) {
		// It printed an error
		return nullptr;
	}

	UniquePtr<PathRequest> request = make_unique_instance<PathRequest>();
	request->from = from;
	request->to = to;
	request->voxel_data = terrain->get_storage_shared();
	request->path_voxels = std::move(path_voxels);
	request->settings = agent->get_shared_settings();
	return request;
}

Ref<VoxelPathResult> VoxelPathfinder::find_path(const Vector3 from, const Vector3 to, Ref<VoxelPathAgent> agent) {
	ZN_PROFILE_SCOPE();
	Ref<VoxelPathResult> path_result;
	path_result.instantiate();

	// Keeps everything alive while searching
	const UniquePtr<PathRequest> request = make_request(from, to, agent);
	if (request == nullptr) {
		// It printed an error
		return path_result;
	}

	UniquePtr<PathSearch> search;
	{
		MutexLock mlock(_idle_search_mutex);
		search = std::move(_idle_search);
	}
	if (search == nullptr) {
		search = make_unique_instance<PathSearch>();
	}

	search->start(*request->voxel_data, request->path_voxels, *request->settings, from, to);
	search->run(std::numeric_limits<unsigned int>::max());
	path_result->set_result(search->get_result());

	{
		MutexLock mlock(_idle_search_mutex);
		_idle_search = std::move(search);
	}
	return path_result;
}

int64_t VoxelPathfinder::request_path(
		const Vector3 from,
		const Vector3 to,
		Ref<VoxelPathAgent> agent,
		const int64_t priority
) {
	ZN_PROFILE_SCOPE();
	ERR_FAIL_COND_V_MSG(
			!is_inside_tree(), 0, "Can't request a path while the pathfinder is not in the scene tree, use find_path"
	);
	UniquePtr<PathRequest> request = make_request(from, to, agent);
	if (request == nullptr) {
		// It printed an error
		return 0;
	}

	end_outdated_requests();
	_dependency = get_terrain()->get_streaming_dependency();
	request->dependency = _dependency;
	request->priority = priority;
	++_last_request_id;
	request->id = _last_request_id;

	_queue->add(std::move(request));
	begin_tasks();
	set_process_internal(true);
	return _last_request_id;
}

bool VoxelPathfinder::cancel_request(const int64_t id) {
	return _queue->cancel(id);
}

void VoxelPathfinder::cancel_all_requests() {
	_queue->cancel_all();
}

int VoxelPathfinder::get_pending_request_count() const {
	return static_cast<int>(_queue->get_pending_count());
}

void VoxelPathfinder::set_max_results_per_frame(const int count) {
	_max_results_per_frame = math::max(count, 0);
}

int VoxelPathfinder::get_max_results_per_frame() const {
	return _max_results_per_frame;
}

void VoxelPathfinder::set_max_threads(const int count) {
	_max_threads = math::clamp(count, 0, static_cast<int>(ThreadedTaskRunner::MAX_THREADS));
}

int VoxelPathfinder::get_max_threads() const {
	return _max_threads;
}

unsigned int VoxelPathfinder::get_max_task_count() const {
	const int thread_count = VoxelEngine::get_singleton().get_thread_count();
	// With more tasks than threads, they would only take turns
	const int max_task_count = _max_threads == 0 ? thread_count / 2 : math::min(_max_threads, thread_count);
	return static_cast<unsigned int>(math::max(max_task_count, 1));
}

void VoxelPathfinder::end_outdated_requests() {
	if (_dependency != nullptr && !_dependency->valid) {
		_queue->end_all();
		_dependency = nullptr;
	}
}

void VoxelPathfinder::begin_tasks() {
	end_outdated_requests();
	if (_dependency == nullptr) {
		// Nothing to search. Without a terrain, nothing would wait for the tasks when the program ends.
		return;
	}
	const unsigned int count = _queue->begin_tasks(get_max_task_count());
	for (unsigned int i = 0; i < count; ++i) {
		VoxelEngine::get_singleton().push_async_task(ZN_NEW(PathSearchTask(_queue)));
	}
}

void VoxelPathfinder::send_results() {
	ZN_PROFILE_SCOPE();
	end_outdated_requests();

	// Not checked again later, because handlers can request more, and without a limit this could go on forever
	unsigned int count = _queue->get_finished_count();
	if (_max_results_per_frame > 0) {
		count = math::min(count, static_cast<unsigned int>(_max_results_per_frame));
	}

	zylann::godot::ObjectWeakRef<VoxelPathfinder> self;
	self.set(this);
	for (unsigned int i = 0; i < count; ++i) {
		UniquePtr<PathRequest> request = _queue->pop_finished();
		if (request == nullptr) {
			// A handler cancelled the others
			break;
		}
		Ref<VoxelPathResult> path_result;
		// Has `STATUS_CANCELLED`
		path_result.instantiate();
		// Handlers can change the terrain, and it can have changed since the search ended
		if (!request->is_outdated()) {
			path_result->set_result(request->result);
		}
		const int64_t id = request->id;
		request = nullptr;

		emit_signal(VoxelStringNames::get_singleton().path_completed, id, path_result);
		if (self.get() == nullptr) {
			// A handler freed this node, so nothing of it can be used
			return;
		}
	}

	begin_tasks();
	if (!_queue->clean_up()) {
		set_process_internal(false);
	}
}

void VoxelPathfinder::drop_queue() {
	_queue->cancel_all();
	// Tasks that still use the old one stop, and destroy it. So this node doesn't have to wait for them.
	_queue = make_shared_instance<PathSearchQueue>();
	_dependency = nullptr;
	set_process_internal(false);
}

void VoxelPathfinder::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_INTERNAL_PROCESS:
			send_results();
			break;

		case NOTIFICATION_EXIT_TREE:
			drop_queue();
			break;

		default:
			break;
	}
}

void VoxelPathfinder::_b_set_terrain(const Variant &p_terrain) {
	Object *object = p_terrain.get_validated_object();
	VoxelTerrain *terrain = Object::cast_to<VoxelTerrain>(object);
	ERR_FAIL_COND_MSG(object != nullptr && terrain == nullptr, "VoxelPathfinder only supports VoxelTerrain");
	set_terrain(terrain);
}

Object *VoxelPathfinder::_b_get_terrain() const {
	return get_terrain();
}

void VoxelPathfinder::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_terrain", "terrain"), &VoxelPathfinder::_b_set_terrain);
	ClassDB::bind_method(D_METHOD("get_terrain"), &VoxelPathfinder::_b_get_terrain);

	ClassDB::bind_method(D_METHOD("set_table", "table"), &VoxelPathfinder::set_table);
	ClassDB::bind_method(D_METHOD("get_table"), &VoxelPathfinder::get_table);

	ClassDB::bind_method(D_METHOD("find_path", "from", "to", "agent"), &VoxelPathfinder::find_path);

	ClassDB::bind_method(
			D_METHOD("request_path", "from", "to", "agent", "priority"), &VoxelPathfinder::request_path, DEFVAL(0)
	);
	ClassDB::bind_method(D_METHOD("cancel_request", "id"), &VoxelPathfinder::cancel_request);
	ClassDB::bind_method(D_METHOD("cancel_all_requests"), &VoxelPathfinder::cancel_all_requests);
	ClassDB::bind_method(D_METHOD("get_pending_request_count"), &VoxelPathfinder::get_pending_request_count);

	ClassDB::bind_method(D_METHOD("set_max_results_per_frame", "count"), &VoxelPathfinder::set_max_results_per_frame);
	ClassDB::bind_method(D_METHOD("get_max_results_per_frame"), &VoxelPathfinder::get_max_results_per_frame);

	ClassDB::bind_method(D_METHOD("set_max_threads", "count"), &VoxelPathfinder::set_max_threads);
	ClassDB::bind_method(D_METHOD("get_max_threads"), &VoxelPathfinder::get_max_threads);

	ADD_PROPERTY(
			PropertyInfo(
					Variant::OBJECT,
					"terrain",
					PROPERTY_HINT_NODE_TYPE,
					VoxelTerrain::get_class_static(),
					PROPERTY_USAGE_DEFAULT,
					VoxelTerrain::get_class_static()
			),
			"set_terrain",
			"get_terrain"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::OBJECT, "table", PROPERTY_HINT_RESOURCE_TYPE, VoxelPathTable::get_class_static()),
			"set_table",
			"get_table"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_results_per_frame", PROPERTY_HINT_RANGE, "0,100,1,or_greater"),
			"set_max_results_per_frame",
			"get_max_results_per_frame"
	);
	ADD_PROPERTY(
			PropertyInfo(Variant::INT, "max_threads", PROPERTY_HINT_RANGE, "0,128,1"),
			"set_max_threads",
			"get_max_threads"
	);

	ADD_SIGNAL(MethodInfo(
			"path_completed",
			PropertyInfo(Variant::INT, "id"),
			PropertyInfo(Variant::OBJECT, "result", PROPERTY_HINT_RESOURCE_TYPE, VoxelPathResult::get_class_static())
	));
}

} // namespace zylann::voxel
