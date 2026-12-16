# D-W-Software fork of godot_voxel

This is D-W-Software's fork of [Zylann/godot_voxel](https://github.com/Zylann/godot_voxel), built as a GDExtension
for the game TobyCraft (`D-W-Software/TobyCraft-Godot`, which loads it as `addons/zylann.voxel`). It is upstream plus
a small set of patches, listed at the end of this file. Keep it that way: no reformatting or unrelated refactors, so
merging upstream stays cheap.

- **Upstream base:** `5c13111d4589f0a2b0ea7fb07837776ab714230b` (Zylann/godot_voxel `master`, 2026-12-11).
- **Branches:** work goes into `dev` through pull requests; `master` gets `dev` through the release pull request.
- **Why the fork exists:** `docs/voxel_engine_audit.md` in the game repository.

## Building locally (Windows)

Needs Visual Studio 2026 with the "Desktop development with C++" workload, Python (`py`), Git and SCons
(`py -m pip install scons`).

The build needs the godot-cpp sources. `SConstruct` finds them through the `GODOT_CPP_PATH` environment variable;
the fork keeps them in `thirdparty/godot-cpp` (ignored by git), at the commit CI uses
(`godot-cpp-branch` in `.github/workflows/extension_ci.yml`):

```sh
git clone https://github.com/godotengine/godot-cpp thirdparty/godot-cpp
git -C thirdparty/godot-cpp checkout b4ce22a76b56bb5f734a5161d6105eb4b8d1021d
```

Then, from the repository root (Git Bash; in PowerShell set `$env:GODOT_CPP_PATH = "thirdparty/godot-cpp"` first):

```sh
GODOT_CPP_PATH=thirdparty/godot-cpp scons platform=windows target=editor -j8
```

(`py -m SCons` works too if `scons` is not on `PATH`.) A first build takes about 20 minutes; it writes
`project/addons/zylann.voxel/bin/libvoxel.windows.editor.x86_64.dll`. Use `target=template_release` for the release
library. To try it in the game, copy the `.dll` into the game's `game/addons/zylann.voxel/bin/`.

## Unit tests

The tests in `tests/` are compiled in with `voxel_tests=yes` and run inside Godot, by the test scene
`project/tests/runner.tscn` (it calls `VoxelEngine.run_tests()`). A failed assertion crashes Godot, so a non-zero
exit code means a failure; a passing run prints `------------ Voxel tests end -------------`.

```sh
GODOT_CPP_PATH=thirdparty/godot-cpp scons platform=windows target=editor voxel_tests=yes -j8
# project/addons/zylann.voxel/voxel.gdextension is upstream's dev setup (dev_build library names): use the release one
cp project/addons/zylann.voxel/voxel.gdextension-release project/addons/zylann.voxel/voxel.gdextension
"<godot.exe>" --headless --path project --import
"<godot.exe>" --headless --path project res://tests/runner.tscn --quit-after 60 -- \
    --exclude=test_normalmap_render_gpu,test_voxel_buffer_metadata_gd,test_block_serializer_stream_peer
git checkout project/   # undo the copy and the import files Godot rewrote; delete the new *.import files too
```

After `--`, `--include=a,b` runs only those tests and `--exclude=a,b` skips them (fork addition to
`project/tests/runner.gd`). The other 101 tests pass on Windows with Godot 4.8-stable.

In CI the `test` job of `extension_builds.yml` does the same on `windows-latest`, with the Windows editor build
(`libvoxel-windows-x86_64-single-editor`) and the Godot 4.8-stable win64 console executable.

`project/tests/occlusion_culling.gd` is a scene test of `VoxelTerrain.occlusion_culling_enabled` (a closed cave
below the camera is hidden, a cave seen through a shaft is shown); the CI test job runs it after the unit tests:

```sh
"<godot.exe>" --headless --path project -s res://tests/occlusion_culling.gd   # prints OCCLUSION CULLING OK, exit code 0
```

### Known failing tests

Each of these is a follow-up issue to open; drop a test from the lists (here and in `extension_builds.yml`) once
it is fixed.

- `test_normalmap_render_gpu` (excluded): needs a GPU, which `--headless` does not have (times out).
- `test_voxel_buffer_metadata_gd` (excluded): fails in the extension build at the upstream base, on
  `vb2->get_buffer().equals(vb->get_buffer())` (`tests/voxel/test_voxel_buffer.cpp:262`).
- `test_block_serializer_stream_peer` (excluded): fails in the extension build at the upstream base, on
  `dst.size() == src_size`.
- `test_region_file` and `test_voxel_stream_region_files` (not excluded; the reason CI runs on Windows): on
  Linux (`ubuntu-22.04`) `test_region_file` cannot remove its test directory (`util/testing/test_directory.cpp:46`),
  then `test_voxel_stream_region_files` traps on `test_dir.is_valid()`. They pass on Windows.

### TobyCraft generator parity

`VoxelGeneratorTobyCraft` (`generators/tobycraft/`) must generate exactly what the game's GDScript generator
(`game/features/world/worldgen.gd`) does. `project/tests/tobycraft/worldgen_reference.gd` is a test fixture, never
shipped: a copy of that script with the generator helpers it calls (`cave_gen.gd`, `hush_gen.gd`, `seabed.gd`,
`canes.gd`, `flora.gd`, `structures.gd`, `site_gen.gd`, `deep_gen.gd`, `manor_gen.gd`, `pack_sites.gd` and the
generation part of `hamlets.gd`) as inner classes (its header says what changed and which game commit it copies;
`pack_sites.gd` and the matching `structures.gd` changes come from the next game commit, 2d9e3b4, as `pack_sites.gd`
does not exist at 6475dbd; refresh it when the game changes that code). `project/tests/tobycraft/parity.gd`
generates blocks with both and compares every voxel, then compares `height_at` and `biome_at`:

```sh
cp project/addons/zylann.voxel/voxel.gdextension-release project/addons/zylann.voxel/voxel.gdextension
"<godot.exe>" --headless --path project --import
"<godot.exe>" --headless --path project -s res://tests/tobycraft/parity.gd   # prints PARITY OK, exit code 0
git checkout project/
```

- Seeds: `12345`, `-987654321`, `20261215`.
- Blocks (16^3, per seed): origins x, z in {-1600, -752, 96, 944} (a 4 x 4 grid), each at y -64 (bedrock), -16 (sea
  floor), 0 (sea level) and the block holding the ground at the column's middle (`floor(height_at(x + 8, z + 8) / 16) * 16`,
  or 16 if that is one of the others): 64 blocks. Then 8 blocks through the middles of the first 8 ravines
  (`ravine_in_cell` over cells -20..20, z then x), which the grid may miss; with the feature flags on, also blocks
  through the first 8 Chime Geodes, round the first 8 Pale Hollow trees and at the foot of the first tree of each
  rarer kind (mangrove, ice spike, acacia, red and brown caps, poplar, blossom, jungle). In every configuration, blocks
  centred on the first 8 structures of the region scan over -40..40 (z then x) and on the first of each other built-in
  kind found later (ruin, watchtower, shrine, dungeon, mineshaft, witch hut), and, with the flags on, on the first 4
  hamlets: their well, field and every cottage, and just outside two corners of their tree-free land (the harness fails
  if the scan finds fewer). With the flags on, also 2 blocks (centre and a corner) on each of the first 2 sites per
  seed of every explorer site, deep hall, manor and pack kind found by a region scan over -300..300 (sand temple,
  jungle shrine, proving halls, sunken keep, abandoned camp, snow hut, shipwreck, ocean ruin, fallen gate, Hushed Hall,
  Tidewatch Temple, Old Manor and the test pack template); the harness fails if it finds fewer than 2 of a kind over the
  three seeds of a world type (Old Manors are rare on islands), except kinds a flat world cannot have, in `flat`. The reference's structure caches are cleared after the scans so both generators start cold.
- World types and features: `default` with every feature flag on and with all off, `large_biomes`, `tall_peaks`,
  `islands` and `flat` with every flag on (the flags: `new_biomes`, `more_biomes`, `rivers`, `deep_ocean`,
  `swamp_clay`, `cave_biomes`, `ravines`, `stone_palette`, `aquifers`, `more_flowers`, `cold_fruit`, `seabed`,
  `glow_pods`, `hush`, `pale_hollows`, `reedwood`, `tall_flora`, the structure families `mineshafts`, `hamlets`,
  `witch_huts`, and `explorer_sites`, `sifting`, `fallen_gates`, `tidewatch`, `burrow_mites`, `old_manors`; `flat`
  gets `flat_structures` with them). Hushed Halls follow `hush`. One pack structure template (docs/PACKS.md's
  `old_well` example in the game) is given as `pack_structures` in every configuration, as packs are not a feature
  flag. Structures are on in every configuration (ruins,
  watchtowers, shrines and dungeons need no flag).
- Columns: 4096 per seed and world type, x and z uniform in [-20000, 20000] from `RandomNumberGenerator` seeded with
  the world seed.

- Ores, stone blobs and Underrock ores: the game's lists at the fixture's commit, with stand-in voxel ids (`parity.gd`).
- Decoration blocks: stand-in voxel ids from 100 up; wild berries and fruit trees from the game's crops at the
  fixture's commit; a stand-in set of replaceable blocks.
- Structure blocks: stand-in voxel ids 16 apart from 400 up (room for facings, crop stages and pane arms), with
  stand-in crop state counts.
- The summary line of each configuration also gives the time per block of the blocks centred on structures.

The CI test job runs the harness after the unit tests.

### Viewer box changes

`project/tests/viewer_box_change.gd` moves a `VoxelViewer` across mesh block lines over a generated, meshed terrain
with collisions (slowly, diagonally, and one line per frame so loads get cancelled), prints the worst per-frame
`time_detect_required_blocks` of `VoxelTerrain.get_statistics()` (the cost of the viewer box changes, queued unloads
included), and checks that the loaded data blocks and meshed blocks at the far end and back at the start are exactly
those of the first visit. The CI test job runs it; it prints `VIEWER BOX OK`:

```sh
"<godot.exe>" --headless --path project -s res://tests/viewer_box_change.gd
```

### Light API test

`project/tests/light_api.gd` lights a small `VoxelTerrain` over flat ground, places a light source in the air and
removes it, and checks what `VoxelTool.get_voxel_light` reads around it after `VoxelTerrain.block_light_changed`
(with the release `voxel.gdextension` copied as above; the CI test job runs it too):

```sh
"<godot.exe>" --headless --path project -s res://tests/light_api.gd   # prints "Light API test passed", exit code 0
```

## CI and artifacts

`.github/workflows/extension_ci.yml` runs on every push and pull request to `dev` and `master` (and by hand). It calls
this repository's own `extension_builds.yml` (upstream's calls `Zylann/godot_voxel`'s), which builds `editor` and
`template_release` for Windows x86_64, Linux x86_64 and arm64, Android arm64 and x86_64, macOS universal and iOS arm64,
with the unit tests compiled in, then runs the tests.

Pull requests skip the macOS and iOS builds (`with_apple: no`; GitHub's macOS runners are often not available and the
game ships only Windows and Android); pushes to `dev`/`master` and manual runs build them, and `extension_release.yml`
always builds every platform. The `test` job waits for the build matrix but needs only the Windows editor build: it
runs even when another build failed, and fails if the `libvoxel-windows-x86_64-single-editor` artifact is missing.
The `merge` job (the `libvoxel` artifact) needs every build of the run.

Artifacts are kept 30 days: one per platform and target (`libvoxel-<platform>-<arch>-single-<target>`) and `libvoxel`
with all of them. Download them by run id:

```sh
gh run list -R D-W-Software/Godot_Voxel_DW_TC --workflow extension_ci.yml --branch dev
gh run download <run-id> -R D-W-Software/Godot_Voxel_DW_TC -n libvoxel
```

`extension_release.yml` (by hand) builds without tests and packages the addon as `GodotVoxelExtension`.

The module workflows (`linux.yml`, `windows.yml`, `macos.yml`, `mono.yml`, `fuzzer.yml`) build a whole Godot with
the voxel module, which the game does not use; they only run by hand (`workflow_dispatch`).

## Merging an upstream release

```sh
git remote add upstream https://github.com/Zylann/godot_voxel   # once
git fetch upstream --tags
git switch -c feat/<issue>-merge-upstream-<tag> origin/dev
git merge <tag>          # or upstream/master
```

Resolve conflicts keeping each fork patch below (drop a patch upstream has taken, and its line here), update
"Upstream base" above, check that `godot-cpp-branch` still builds, build and run the tests as above, and open the
pull request into `dev`. Never rebase `dev` or `master`.

## Fork patches

One line per patch: what, why, and whether it should go upstream.

- CI builds the fork's own code on `dev`/`master`, keeps per-platform artifacts 30 days and runs the unit tests;
  pull requests skip the macOS/iOS builds and the tests need only the Windows editor build; module workflows are
  manual only; the test runner takes `--include`/`--exclude`; `thirdparty/godot-cpp` and
  `doc_data.gen.cpp` ignored (`.github/workflows/*`, `project/tests/runner.gd`, `.gitignore`). Why: the
  game needs every platform's library from fork changes. Upstream: no (fork-specific).
- `terrain/fixed_lod/voxel_terrain.cpp`: in the "Cancel missing blocks" loop, a block that was never requested no longer makes the update return early and skip the remaining blocks for that frame (`return` -> `continue`). Bug fix: send upstream.
- `engine/voxel_engine_gd.cpp`: the `voxel/threads/*` project settings are read with `get_setting_with_override`, so feature-tag overrides such as `.mobile` apply. Bug fix: send upstream.
- `engine/voxel_engine_gd.cpp`, `doc/classes/VoxelEngine.xml`: `VoxelEngine.get_main_thread_time_budget_usec` / `set_main_thread_time_budget_usec` are bound and documented, so scripts can change the main-thread time budget at runtime. Send upstream.
- Mesh block connectivity (cave culling data): the blocky mesher flood fills each block's open voxels (anything but a full opaque cube) and stores which of its six faces see each other as a 15-bit mask, `VoxelMesher::Output::connectivity_mask`, kept on `VoxelMeshBlockVT` by `VoxelTerrain` at each remesh (`meshers/blocky/blocky_connectivity.*`, `voxel_mesher_blocky.cpp`, `voxel_mesher.h`, per-model opacity baked in `blocky_baked_library.h` / `voxel_blocky_library_base.cpp`, `voxel_terrain.cpp`, `voxel_mesh_block_vt.h`, `tests/voxel/test_blocky_connectivity.*`). Why: hiding blocks the camera cannot see through open space. Upstream: maybe, together with the hiding step (it is only useful with it).
- Block light and sky light (`storage/voxel_light.*`, `terrain/fixed_lod/voxel_terrain.*`, `meshers/blocky/voxel_blocky_model*`, `meshers/blocky/blocky_baked_library.h`, `doc/classes/VoxelTerrain.xml`, `doc/classes/VoxelBlockyModel.xml`, `tests/voxel/test_voxel_light.*`): `VoxelBlockyModel.light_emission` / `light_opacity` (0-15; `VoxelBlockyModelEmpty` defaults to opacity 0) and `VoxelTerrain.light_enabled` (off by default; nothing runs when off). Light lives in `CHANNEL_DATA5` (sky light high 4 bits, block light low 4 bits) and is computed with breadth-first removal/addition queues on a voxel thread (one lighting task at a time per terrain), after a block loads (its meshing waits for it) and after edits (`post_edit_area`, so `VoxelTool` edits), relighting only what can change and remeshing the blocks whose light changed. Unloaded space above loaded blocks counts as open sky. **Light is recomputed, not saved:** `VoxelTerrain` saves blocks without the light channel and lights loaded blocks like generated ones, so saves stay small and light rules can change without migrating worlds. Why: caves lit by the world itself instead of a box around the player (`docs/voxel_engine_audit.md`). Upstream: maybe, as an optional feature; `VoxelLodTerrain` is not covered.
- Smooth light in the blocky mesher (`meshers/blocky/voxel_mesher_blocky.*`, `doc/classes/VoxelMesherBlocky.xml`, `tests/voxel/test_voxel_light.*`): `VoxelMesherBlocky.light_enabled` (off by default; nothing changes when off) reads the light channel and writes it per vertex to `CUSTOM0` (RG float: R = sky light, G = block light, 0-1), smoothed like ambient occlusion (each face corner averages the 4 voxels in front of it, skipping voxels of light opacity 15); `COLOR` stays model colour times AO. Needs `VoxelTerrain.light_enabled` for the light to be computed. Why: the game's block shader reads light from the mesh instead of a light-volume texture around the player. Upstream: maybe, with the light channel.
- Mesh block occlusion culling (`terrain/fixed_lod/mesh_block_visibility.*`, `voxel_terrain.*`, `voxel_mesh_block_vt.h`, `doc/classes/VoxelTerrain.xml`, `tests/voxel/test_mesh_block_visibility.*`, scene test `project/tests/occlusion_culling.gd`): `VoxelTerrain.occlusion_culling_enabled` (off by default; nothing runs when off) and `occlusion_culling_camera_path` (default: the viewport's camera). When the camera enters another mesh block, or blocks are added, removed or change connectivity, a breadth-first search from the blocks around the camera through the connectivity masks (only moving away from the camera on each axis, each block entered once per face, on a dense grid of the blocks within `max_view_distance`) decides which blocks are shown; the others are hidden without freeing their meshes. Runs on the main thread at the end of `process`; `get_statistics` reports `time_occlusion_culling` and `occlusion_culled_blocks`. Why: caves and buried blocks were drawn from the surface. Upstream: maybe, together with the connectivity data.
- Light for scripts (`edition/voxel_tool*.*`, `terrain/fixed_lod/voxel_terrain.cpp`, `constants/voxel_string_names.*`, `doc/classes/VoxelTool.xml`, `doc/classes/VoxelTerrain.xml`, `project/tests/light_api.gd`, CI test job): `VoxelTool.get_voxel_light(pos) -> Vector2i` (sky, block; implemented by `VoxelToolTerrain` and `VoxelToolBuffer`) and the `VoxelTerrain.block_light_changed(position)` signal, emitted once per data block when a lighting pass finishes, for newly lit blocks and blocks whose light changed. Why: gameplay (spawning, growth, visibility) reads the same light the mesher shows. Upstream: maybe, with the light channel.
- `generators/tobycraft/`, `doc/classes/VoxelGeneratorTobyCraft.xml`, `project/tests/tobycraft/`: `VoxelGeneratorTobyCraft`,
  a native port of TobyCraft's terrain generator (heights, biomes, surface, caves, ravines, stone blobs, ores, Chime
  Geodes, cave biome and Hush decoration, plants, trees, reedwood, the seabed, Pale Hollows, tall flora, and
  structures: region picking, ruins, watchtowers, shrines, dungeons, mineshafts, witch huts and hamlets, with the
  `mineshafts`, `hamlets`, `witch_huts` and `flat_structures` properties; explorer sites, Hushed Halls, Tidewatch
  Temples, Old Manors, infested keep bricks, sifting blocks and pack structures, with the `explorer_sites`, `sifting`,
  `fallen_gates`, `tidewatch`, `burrow_mites`, `old_manors` and `pack_structures` properties),
  registered with the basic generators, and its parity harness against the GDScript reference, run by the CI test
  job. Why: generating in GDScript costs several ms a block (audit row 5). Upstream: no (game-specific).
- `terrain/fixed_lod/voxel_terrain.*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `util/godot/direct_mesh_instance.*`, `doc/classes/VoxelTerrain.xml`, `tests/voxel/test_voxel_terrain_visibility_range.*`: `VoxelTerrain.mesh_visibility_range` (mesh blocks, 0 = off): mesh blocks further from the camera than this are not drawn but stay loaded, with collisions, and reappear when the camera comes closer. Applied as the visibility range end of each block's mesh and shadow-occluder instances, so the renderer culls them with no per-frame work. Why: phones can stream and keep collisions wider than they draw (audit, cave culling and streaming). Upstream: maybe (small, optional).
- `terrain/fixed_lod/voxel_terrain.*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `doc/classes/VoxelTerrain.xml`, `project/tests/viewer_box_change.gd`, `.github/workflows/extension_builds.yml`: viewer box changes are time-sliced. Mesh blocks that lose their last mesh/collision viewer are hidden (collision disabled) right away and freed later, a sixteenth of `VoxelEngine`'s main-thread time budget per frame (0.5 ms by default), unless viewed again first; `block_unloaded` signals are emitted the same way (a block loaded again gets its pending `block_unloaded` before `block_loaded`); cancelled loads and unloaded mesh blocks are no longer searched out of `_blocks_pending_load` / `_blocks_pending_update` (stale entries are skipped). Which blocks end up loaded does not change. Why: crossing a block line froze the main thread for several ms on phones (audit, cave culling and streaming). Upstream: yes.
