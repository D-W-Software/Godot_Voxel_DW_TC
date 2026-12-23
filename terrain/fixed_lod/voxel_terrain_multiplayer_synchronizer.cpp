#include "voxel_terrain_multiplayer_synchronizer.h"
#include "../../constants/voxel_string_names.h"
#include "../../storage/voxel_buffer.h"
#include "../../storage/voxel_light.h"
#include "../../streams/voxel_block_serializer.h"
#include "../../util/containers/container_funcs.h"
#include "../../util/godot/classes/multiplayer_api.h"
#include "../../util/godot/classes/multiplayer_peer.h"
#include "../../util/godot/classes/scene_tree.h"
#include "../../util/godot/core/array.h"
#include "../../util/io/serialization.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "voxel_terrain.h"

#ifdef TOOLS_ENABLED
#include "../../util/godot/core/packed_arrays.h"
#include "../../util/godot/core/string.h"
#endif

namespace zylann::voxel {

VoxelTerrainMultiplayerSynchronizer::VoxelTerrainMultiplayerSynchronizer() {
	Dictionary config;
	config["rpc_mode"] = MultiplayerAPI::RPC_MODE_AUTHORITY;
	config["transfer_mode"] = MultiplayerPeer::TRANSFER_MODE_RELIABLE;
	config["call_local"] = false;
	config["channel"] = _rpc_channel;

	rpc_config(VoxelStringNames::get_singleton()._rpc_receive_blocks, config);
	rpc_config(VoxelStringNames::get_singleton()._rpc_receive_area, config);

	set_process(true);
}

// Helper function
bool VoxelTerrainMultiplayerSynchronizer::is_server() const {
	ZN_ASSERT_RETURN_V(is_inside_tree(), false);
	// Note, when using multiple Multiplayer branches in the scene tree, `get_multiplayer` can be significantly slower,
	// because it involves constructing a NodePath and then querying a HashMap<NodePah,V> to check which nodes have
	// custom multiplayer. In cases Godot thought of, this is not a big issue, but in our case this can have a
	// noticeable impact because `is_server()` can be called a thousand times in a frame when a viewer joins or
	// teleports.
	Ref<MultiplayerAPI> mp = get_multiplayer();
	ZN_ASSERT_RETURN_V(mp.is_valid(), false);
	return mp->is_server();
}

VoxelTerrainMultiplayerSynchronizer::PeerRole VoxelTerrainMultiplayerSynchronizer::get_peer_role() const {
	if (!is_inside_tree()) {
		return PEER_ROLE_UNKNOWN;
	}
	Ref<MultiplayerAPI> mp = get_multiplayer();
	ZN_ASSERT_RETURN_V(mp.is_valid(), PEER_ROLE_UNKNOWN);
	Ref<MultiplayerPeer> peer = mp->get_multiplayer_peer();
	// A closed or missing peer has no valid ID, even if it was a server. A connecting client has no blocks of the
	// server yet, and may never get any.
	if (peer.is_null() || peer->get_connection_status() != MultiplayerPeer::CONNECTION_CONNECTED) {
		return PEER_ROLE_UNKNOWN;
	}
	if (peer->is_class("OfflineMultiplayerPeer")) {
		return PEER_ROLE_OFFLINE;
	}
	return peer->get_unique_id() == MultiplayerPeer::TARGET_PEER_SERVER ? PEER_ROLE_SERVER : PEER_ROLE_CLIENT;
}

namespace {
// Fork patch: with lighting, each peer computes its own light: it must neither be sent nor overwritten
inline uint8_t get_synchronized_channels_mask(const VoxelTerrain &terrain) {
	return terrain.is_light_enabled() ? (0xff & ~(1 << light::CHANNEL)) : 0xff;
}
} // namespace

void VoxelTerrainMultiplayerSynchronizer::send_block(int viewer_peer_id, Vector3i bpos) {
	// Instead of sending it right away, defer it until the terrain finished processing. Sending individual blocks with
	// the RPC system is too slow.
	// Fork patch: it is also serialized then. `send_area` sends at once, so an edit done before `process()` reaches the
	// client before the block and is ignored there: the block must include it.
	_deferred_blocks_per_peer[viewer_peer_id].push_back(bpos);
}

bool VoxelTerrainMultiplayerSynchronizer::is_block_needed_by_peer(Vector3i bpos, int peer_id) const {
	StdVector<ViewerID> viewers;
	const int block_size = _terrain->get_data_block_size();
	_terrain->get_viewers_in_area(viewers, Box3i(bpos * block_size, Vector3iUtil::create(block_size)));

	for (const ViewerID viewer_id : viewers) {
		// The viewer might have been removed since the terrain last processed
		if (VoxelEngine::get_singleton().viewer_exists(viewer_id) &&
			VoxelEngine::get_singleton().get_viewer_network_peer_id(viewer_id) == peer_id) {
			return true;
		}
	}
	return false;
}

bool VoxelTerrainMultiplayerSynchronizer::serialize_block(Vector3i bpos, PackedByteArray &out_message_data) const {
	ZN_PROFILE_SCOPE();

	const std::shared_ptr<VoxelBuffer> block_voxels = _terrain->get_storage().try_get_block_voxels(bpos);
	if (block_voxels == nullptr) {
		// Unloaded since it was queued
		return false;
	}

	// Fork patch: light is not sent, clients compute it. Lighting tasks may be writing it at the same time, so the
	// block is copied without it, and under a lock.
	const VoxelBuffer *voxels = block_voxels.get();
	VoxelBuffer voxels_without_light(VoxelBuffer::ALLOCATOR_POOL);
	if (_terrain->is_light_enabled()) {
		SpatialLock3D::Read srlock(_terrain->get_storage().get_spatial_lock(0), BoxBounds3i::from_position(bpos));
		light::copy_without_light(*voxels, voxels_without_light);
		voxels = &voxels_without_light;
	}

	BlockSerializer::SerializeResult result =
			BlockSerializer::serialize_and_compress(*voxels, CompressedData::COMPRESSION_LZ4);
	ZN_ASSERT_RETURN_V(result.success, false);
	ZN_ASSERT_RETURN_V(result.data.size() <= 65535, false);

	out_message_data.resize(4 * sizeof(int16_t) + result.data.size());

	ByteSpanWithPosition mw_span(Span<uint8_t>(out_message_data.ptrw(), out_message_data.size()), 0);
	MemoryWriterExistingBuffer mw(mw_span, ENDIANNESS_LITTLE_ENDIAN);

	mw.store_16(bpos.x);
	mw.store_16(bpos.y);
	mw.store_16(bpos.z);
	mw.store_16(result.data.size());
	mw.store_buffer(to_span(result.data));

	// print_line(String("Server: send block {0}").format(varray(bpos)));

	// rpc_id(viewer_peer_id, VoxelStringNames::get_singleton().receive_block, data);
	return true;
}

// TODO Have a way to implement ghost edits?
// If someone wants to spam edits to appear smooth on clients, this would have terrible impact on networking
// performance. So perhaps the server needs to cluster edits that are close together, and send the area in batch.
// Conversely, the client would have to apply the edit locally, while having a way to revert it if the server
// isn't acknowledging it for some time.

void VoxelTerrainMultiplayerSynchronizer::send_area(Box3i voxel_box) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(_terrain != nullptr);

	StdVector<ViewerID> viewers;
	_terrain->get_viewers_in_area(viewers, voxel_box);

	// Not particularly efficient for single-voxel edits, but should scale ok with bigger boxes
	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_POOL);
	voxels.create(voxel_box.size);
	_terrain->get_storage().copy(voxel_box.position, voxels, get_synchronized_channels_mask(*_terrain), true);

	BlockSerializer::SerializeResult result =
			BlockSerializer::serialize_and_compress(voxels, CompressedData::COMPRESSION_LZ4);
	ZN_ASSERT_RETURN(result.success);

	PackedByteArray pba;
	pba.resize(4 * sizeof(int32_t) + result.data.size());

	ByteSpanWithPosition mw_span(Span<uint8_t>(pba.ptrw(), pba.size()), 0);
	MemoryWriterExistingBuffer mw(mw_span, ENDIANNESS_LITTLE_ENDIAN);

	mw.store_32(voxel_box.position.x);
	mw.store_32(voxel_box.position.y);
	mw.store_32(voxel_box.position.z);
	mw.store_32(result.data.size());
	mw.store_buffer(to_span(result.data));
	for (const ViewerID viewer_id : viewers) {
		const int peer_id = VoxelEngine::get_singleton().get_viewer_network_peer_id(viewer_id);
		// TODO Don't bother copying and serializing if no networked viewers are around?
		if (peer_id != -1 && peer_id != MultiplayerPeer::TARGET_PEER_SERVER) {
			rpc_id(peer_id, VoxelStringNames::get_singleton()._rpc_receive_area, pba);
		}
	}
}

void VoxelTerrainMultiplayerSynchronizer::_notification(int p_what) {
	if (p_what == NOTIFICATION_PARENTED) {
		VoxelTerrain *terrain = Object::cast_to<VoxelTerrain>(get_parent());
		if (terrain != nullptr && terrain->get_multiplayer_synchronizer() == nullptr) {
			terrain->set_multiplayer_synchronizer(this);
			_terrain = terrain;
		}

	} else if (p_what == NOTIFICATION_UNPARENTED) {
		if (_terrain != nullptr && _terrain->get_multiplayer_synchronizer() == this) {
			_terrain->set_multiplayer_synchronizer(nullptr);
		}
		_terrain = nullptr;

	} else if (p_what == NOTIFICATION_PROCESS) {
		process();
	}
}

// template <typename T, typename F>
// inline void for_chunks(const StdVector<T> &vec, unsigned int chunk_size, F f) {
// 	for (unsigned int i = 0; i < vec.size(); i += chunk_size) {
// 		f(to_span_from_position_and_size(vec, i, i + chunk_size > vec.size() ? vec.size() - i : chunk_size));
// 	}
// }

void VoxelTerrainMultiplayerSynchronizer::process() {
	ZN_PROFILE_SCOPE();

	if (_terrain == nullptr) {
		return;
	}

	StdVector<PackedByteArray> messages;

	for (auto it = _deferred_blocks_per_peer.begin(); it != _deferred_blocks_per_peer.end(); ++it) {
		const int peer_id = it->first;
		StdVector<Vector3i> &block_positions = it->second;

		messages.clear();
		for (const Vector3i bpos : block_positions) {
			PackedByteArray message_data;
			if (is_block_needed_by_peer(bpos, peer_id) && serialize_block(bpos, message_data)) {
				messages.push_back(message_data);
			}
		}
		block_positions.clear();

		if (messages.size() == 0) {
			continue;
		}

		PackedByteArray pba;
		// Make one big fat message per frame per peer, because sending many is super-slow with Godot's ENet multiplayer
		// integration. It calls flush() on every RPC and that takes a lot of time, and there is overhead caused by
		// the high-level features...

		unsigned int size = 0;
		for (const PackedByteArray &message : messages) {
			size += message.size();
		}

		pba.resize(1 * sizeof(uint32_t) + size);

		ByteSpanWithPosition mw_span(Span<uint8_t>(pba.ptrw(), pba.size()), 0);
		MemoryWriterExistingBuffer mw(mw_span, ENDIANNESS_LITTLE_ENDIAN);
		mw.store_32(messages.size());

		for (const PackedByteArray &message : messages) {
			mw.store_buffer(Span<const uint8_t>(message.ptr(), message.size()));
		}
		ZN_ASSERT(mw.data.size() == mw.data.pos);

		ZN_PRINT_VERBOSE(format("Sending {} bytes of block data to peer {}", pba.size(), peer_id));
		// print_data_hex(Span<const uint8_t>(pba.ptr(), pba.size()));
		rpc_id(peer_id, VoxelStringNames::get_singleton()._rpc_receive_blocks, pba);
	}
}

void VoxelTerrainMultiplayerSynchronizer::_b_receive_blocks(PackedByteArray message_data) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(_terrain != nullptr);

	// print_line(String("Client: receive blocks data {1}").format(varray(data.size())));
	//  print_data_hex(Span<const uint8_t>(data.ptr(), data.size()));

	MemoryReader mr(Span<const uint8_t>(message_data.ptr(), message_data.size()), ENDIANNESS_LITTLE_ENDIAN);

	// Fork patch: messages can arrive before the terrain processes for the first time since the peer connected
	_terrain->update_multiplayer_role();

	const unsigned int block_count = mr.get_32();

	for (unsigned int i = 0; i < block_count; ++i) {
		Vector3i bpos;
		// This effectively limits volume size to 1,048,576. If really required, we could double this data to cover
		// more.
		bpos.x = int16_t(mr.get_16());
		bpos.y = int16_t(mr.get_16());
		bpos.z = int16_t(mr.get_16());
		const int voxel_data_size = mr.get_16();
		// print_line(String("Client: receive block {0} data {1}").format(varray(bpos, voxel_data_size)));

		VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_POOL);
		ZN_ASSERT_RETURN(BlockSerializer::decompress_and_deserialize(mr.data.sub(mr.pos, voxel_data_size), voxels));

		mr.pos += voxel_data_size;

		std::shared_ptr<VoxelBuffer> voxels_p = make_shared_instance<VoxelBuffer>(VoxelBuffer::ALLOCATOR_POOL);
		*voxels_p = std::move(voxels);

		ZN_ASSERT_RETURN(_terrain != nullptr);
		_terrain->try_set_block_data(bpos, voxels_p);
	}
}

void VoxelTerrainMultiplayerSynchronizer::_b_receive_area(PackedByteArray message_data) {
	ZN_PROFILE_SCOPE();
	ZN_ASSERT_RETURN(_terrain != nullptr);

	MemoryReader mr(Span<const uint8_t>(message_data.ptr(), message_data.size()), ENDIANNESS_LITTLE_ENDIAN);

	Vector3i pos;
	pos.x = int32_t(mr.get_32());
	pos.y = int32_t(mr.get_32());
	pos.z = int32_t(mr.get_32());
	const int voxel_data_size = mr.get_32();

	VoxelBuffer voxels(VoxelBuffer::ALLOCATOR_POOL);
	ZN_ASSERT_RETURN(BlockSerializer::decompress_and_deserialize(mr.data.sub(mr.pos, voxel_data_size), voxels));

	_terrain->update_multiplayer_role();
	_terrain->get_storage().paste(pos, voxels, get_synchronized_channels_mask(*_terrain), false, true);
	_terrain->post_edit_area(
			Box3i(pos, voxels.get_size()),
			// Don't bother for now, update mesh regardless. If necessary we would have to add a flag with the message
			// to tell it's not actually changing voxels (if it's metadata changes), but might not be worth it
			true
	);
}

#ifdef TOOLS_ENABLED

#if defined(ZN_GODOT)
PackedStringArray VoxelTerrainMultiplayerSynchronizer::get_configuration_warnings() const {
	PackedStringArray warnings;
	get_configuration_warnings(warnings);
	return warnings;
}
#elif defined(ZN_GODOT_EXTENSION)
PackedStringArray VoxelTerrainMultiplayerSynchronizer::_get_configuration_warnings() const {
	PackedStringArray warnings;
	get_configuration_warnings(warnings);
	return warnings;
}
#endif

void VoxelTerrainMultiplayerSynchronizer::get_configuration_warnings(PackedStringArray &warnings) const {
	if (is_inside_tree()) {
		if (_terrain == nullptr) {
			warnings.append(ZN_TTR("This node must be child of {0}").format(varray(VoxelTerrain::get_class_static())));
		}

		const Node *parent_node = get_parent();

		if (parent_node != nullptr) {
			const VoxelTerrain *terrain = Object::cast_to<VoxelTerrain>(parent_node);
			if (terrain != nullptr && terrain->get_multiplayer_synchronizer() != this) {
				warnings.append(ZN_TTR("Only one instance of {0} should exist under a {1}")
										.format(
												varray(VoxelTerrainMultiplayerSynchronizer::get_class_static(),
													   VoxelTerrain::get_class_static())
										));
			}
		}
	}
}

#endif

void VoxelTerrainMultiplayerSynchronizer::_bind_methods() {
	// TODO These methods are not supposed to be exposed. They only exist for Godot's high-level multiplayer to find
	// them.
	ClassDB::bind_method(
			D_METHOD("_rpc_receive_blocks", "data"), &VoxelTerrainMultiplayerSynchronizer::_b_receive_blocks
	);
	ClassDB::bind_method(D_METHOD("_rpc_receive_area", "data"), &VoxelTerrainMultiplayerSynchronizer::_b_receive_area);
}

} // namespace zylann::voxel
