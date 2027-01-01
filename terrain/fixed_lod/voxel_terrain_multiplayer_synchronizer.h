#ifndef VOXEL_NETWORK_TERRAIN_SYNC_H
#define VOXEL_NETWORK_TERRAIN_SYNC_H

#include "../../util/containers/std_unordered_map.h"
#include "../../util/containers/std_vector.h"
#include "../../util/godot/classes/node.h"
#include "../../util/math/box3i.h"

#ifdef TOOLS_ENABLED
#include "../../util/godot/core/version.h"
#endif

namespace zylann::voxel {

class VoxelTerrain;

// Implements multiplayer replication for `VoxelTerrain`
class VoxelTerrainMultiplayerSynchronizer : public Node {
	GDCLASS(VoxelTerrainMultiplayerSynchronizer, Node)
public:
	VoxelTerrainMultiplayerSynchronizer();

	bool is_server() const;

	// Fork patch
	enum PeerRole {
		// Not connected (yet, or anymore), so the peer can't tell
		PEER_ROLE_UNKNOWN,
		// Server, or offline
		PEER_ROLE_OWNER,
		PEER_ROLE_CLIENT
	};
	PeerRole get_peer_role() const;

	// Fork patch: only queues the position. The block is read when it is sent, so it has the edits done in between.
	void send_block(int viewer_peer_id, Vector3i bpos);
	void send_area(Box3i voxel_box);

#ifdef TOOLS_ENABLED
#if defined(ZN_GODOT)
	PackedStringArray get_configuration_warnings() const override;
#elif defined(ZN_GODOT_EXTENSION)
	PackedStringArray _get_configuration_warnings() const override;
#endif
	void get_configuration_warnings(PackedStringArray &warnings) const;
#endif

private:
	void _notification(int p_what);

	void process();

	bool is_block_needed_by_peer(Vector3i bpos, int peer_id) const;
	bool serialize_block(Vector3i bpos, PackedByteArray &out_message_data) const;

	void _b_receive_blocks(PackedByteArray message_data);
	void _b_receive_area(PackedByteArray message_data);

	static void _bind_methods();

	VoxelTerrain *_terrain = nullptr;
	int _rpc_channel = 0;

	// Positions of the blocks to send in the next `process()`
	StdUnorderedMap<int, StdVector<Vector3i>> _deferred_blocks_per_peer;
};

} // namespace zylann::voxel

#endif // VOXEL_NETWORK_TERRAIN_SYNC_H
