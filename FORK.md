## Fork patches

- `terrain/fixed_lod/voxel_terrain.cpp`: in the "Cancel missing blocks" loop, a block that was never requested no longer makes the update return early and skip the remaining blocks for that frame (`return` -> `continue`). Bug fix: send upstream.
- `engine/voxel_engine_gd.cpp`: the `voxel/threads/*` project settings are read with `get_setting_with_override`, so feature-tag overrides such as `.mobile` apply. Bug fix: send upstream.
- `engine/voxel_engine_gd.cpp`, `doc/classes/VoxelEngine.xml`: `VoxelEngine.get_main_thread_time_budget_usec` / `set_main_thread_time_budget_usec` are bound and documented, so scripts can change the main-thread time budget at runtime. Send upstream.
