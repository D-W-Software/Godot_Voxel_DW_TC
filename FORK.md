# D-W-Software fork of godot_voxel

This is D-W-Software's fork of [Zylann/godot_voxel](https://github.com/Zylann/godot_voxel), built as a GDExtension
(`addons/zylann.voxel`) or as an engine module. It is upstream plus a small set of patches, listed at the end of
this file. Keep it that way: no reformatting or unrelated refactors, so merging upstream stays cheap. The patches are
generic engine features and fixes: nothing game-specific lives here.

- **Upstream base:** `6e520932e288a6e255eca977fb2a580351f0acf3` (Zylann/godot_voxel `master`, 2026-12-28).
- **Branches:** work goes into `dev` through pull requests; `master` gets `dev` through the release pull request.

## Building locally (Windows)

Needs Visual Studio 2026 with the "Desktop development with C++" workload, Python (`py`), Git and SCons
(`py -m pip install scons`).

The build needs the godot-cpp sources. `SConstruct` finds them through the `GODOT_CPP_PATH` environment variable;
the fork keeps them in `thirdparty/godot-cpp` (ignored by git), at the commit CI uses
(`PINNED` in `.github/actions/godot-cpp/action.yml`):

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
library. To try it in a project, copy the `.dll` into its `addons/zylann.voxel/bin/`.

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
    --exclude=test_normalmap_render_gpu
git checkout project/   # undo the copy and the import files Godot rewrote; delete the new *.import files too
```

The first import can crash when Godot closes (a segmentation fault, exit code 139 or 134). That is a Godot bug which
any extension can trigger, and the import is complete by then: continue with the next command. The comment next to the
import in `extension_builds.yml` explains the cause.

After `--`, `--include=a,b` runs only those tests and `--exclude=a,b` skips them (fork addition to
`project/tests/runner.gd`). The module build has `--run_voxel_tests` and
`--exclude_voxel_tests=a,b` (the latter is a fork addition).

CI runs them twice, on Linux with the newest stable Godot: as an extension (the `test` job of `extension_builds.yml`,
with the Linux editor build and the official editor) and as a module (the Linux Editor job of `linux.yml`). Both use
`.github/scripts/run_voxel_tests.sh`, which also fails on errors printed by the tests, except the expected ones it
lists. A new test that prints an error on purpose needs an entry there.

The scene tests described below are scripts in `project/tests/` that run without a scene file. The CI test job runs each
one with `.github/scripts/run_scene_test.sh`, which takes the name of the test, a time limit in seconds and the line the
test prints when it passes:

```sh
GODOT="<godot.exe>" bash .github/scripts/run_scene_test.sh light_api 300 "Light API test passed"
```

It writes the output to `<name>.log` and fails when the test exits with an error code, does not print that line, is still
running at the time limit, or prints a script error. A script error only stops the function it happens in, so the test
could still print its line, or wait forever. A test that causes a script error on purpose must name it with
`--expect-script-error "<text of its line>"`. `--no-errors` fails on other errors too. Arguments after the line are
passed to the test (such as `--only=...`). It also works in Git Bash on Windows. A new scene test needs a step in
`extension_builds.yml` that uses the script.

`project/tests/occlusion_culling.gd` is a scene test of `VoxelTerrain.occlusion_culling_enabled` (a closed cave
below the camera is hidden, a cave seen through a shaft is shown, and nothing visible is hidden with camera offsets, an
orthogonal camera, no camera, a camera outside of the blocks, several viewers or blocks with only collision, and the
search covers only the box of the viewers); the CI test job runs it after the unit
tests:

```sh
"<godot.exe>" --headless --path project -s res://tests/occlusion_culling.gd   # prints OCCLUSION CULLING OK, exit code 0
```

### Excluded test

`test_normalmap_render_gpu` needs a GPU, which `--headless` does not have (times out).

### Viewer box changes

`project/tests/viewer_box_change.gd` moves a `VoxelViewer` across mesh block lines over a generated, meshed terrain
with collisions (slowly, diagonally, and one line per frame so loads get cancelled), prints the worst per-frame
`time_detect_required_blocks` of `VoxelTerrain.get_statistics()` (the cost of the viewer box changes, queued unloads
included), and checks that the loaded data blocks and meshed blocks at the far end and back at the start are exactly
those of the first visit. The CI test job runs it; it prints `VIEWER BOX OK`:

```sh
"<godot.exe>" --headless --path project -s res://tests/viewer_box_change.gd
```

### Changed bounds

`project/tests/bounds_shrink.gd` shrinks and grows the bounds of a `VoxelTerrain` with mesh blocks of 16 and 32 voxels.
It checks with a ray that the ground has sides at the new edges, that instances outside are removed and come back, and
that the light of a lamp outside does not stay inside. The CI test job runs it; it prints `BOUNDS SHRINK OK`:

```sh
"<godot.exe>" --headless --path project -s res://tests/bounds_shrink.gd
```

`project/tests/instance_bounds.gd` compares the instances after such changes (count and positions, multimesh items and
scenes) with those of a new terrain that has the same bounds. It also checks that removed instances stay removed and
saved ones are not lost, when blocks are edited, saved, unloaded or still loading while the bounds are smaller, and that
blocks without a surface do not wait for instances. The same CI step runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_bounds.gd   # prints "Instance bounds test passed", exit code 0
```

### Block signals test

`project/tests/block_signals.gd` fills a `VoxelTerrain` with `try_set_block_data`, as multiplayer clients do, moves the
viewer away and back, and sets blocks again while their `block_unloaded` signal is still waiting. It checks that
`block_loaded` and `block_unloaded` alternate for each block and match the loaded blocks. The CI test job runs it; it
prints `BLOCK SIGNALS OK`:

```sh
"<godot.exe>" --headless --path project -s res://tests/block_signals.gd
```

### Instance removal callbacks test

`project/tests/instance_removal_callbacks.gd` removes instances of a `VoxelInstancer` in a sphere, by an edit and by
removing a body, with a callback (`VoxelInstanceLibraryMultiMeshItem._on_instance_removed`) that removes more of them,
edits the terrain, unloads the blocks, removes the item or clears the library. It checks that each removed instance
gives one callback and that the right instances are left. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_removal_callbacks.gd   # prints "Instance removal callbacks test passed", exit code 0
```

### Instance removal saves test

`project/tests/instance_removal_saves.gd` removes instances of a `VoxelInstancer` through their bodies and scenes, with
persistent items, unloads the blocks and loads them again. It checks that the removed instances stay away, that the
others are back, and that removal callbacks get the position of the instance. It runs with `VoxelTerrain` and both
streaming systems of `VoxelLodTerrain`, mesh blocks of 16 and 32 voxels, LOD 0 and 1, negative positions, and instances
that `offset_along_normal` moves across the middle or out of the block that spawns them. It needs Godot 4.5
or newer (`Logger`). `-- N` only runs case N. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_removal_saves.gd   # prints "Instance removal saves test passed", exit code 0
```

### Instance regeneration test

`project/tests/instance_regeneration.gd` changes the generator of an item of a `VoxelInstancer`, with and without removed
instances, and moves scenes to another part of their mesh block. It checks that edited blocks keep their instances (the
same nodes for scenes), that the others get the new ones, that an item added later is in every block, and that scenes
which moved are saved once, stay away when they are removed, and do not get into another stream. It runs with
`VoxelTerrain` and both streaming systems of `VoxelLodTerrain`, mesh blocks of 16 and 32 voxels, LOD 0 and 1, bodies and
scenes. It needs Godot 4.5 or newer (`Logger`). `-- N` only runs case N. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_regeneration.gd   # prints "Instance regeneration test passed", exit code 0
```

### Instance item changes test

`project/tests/instance_item_changes.gd` adds an item with saved instances to the library of a `VoxelInstancer` while
blocks are loaded, with and without a generator, replaces it, or changes its LOD and changes it back. It checks that its
saved instances are there, and that none are lost when edits of this item and of another one are saved before the change,
while the instances are loading, and after it. It runs with `VoxelTerrain` and both streaming systems of
`VoxelLodTerrain`, mesh blocks of 16 and 32 voxels, `VoxelStreamSQLite` and `VoxelStreamMemory`, bodies and scenes. It
needs Godot 4.5 or newer (`Logger`). `-- N` only runs case N. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_item_changes.gd   # prints "Instance item changes test passed", exit code 0
```

### Instance read errors test

`project/tests/instance_read_errors.gd` makes reading or writing saved instances of a `VoxelInstancer` fail for some
time, for all items or only one, removes instances meanwhile, and checks that the saved instances and the edits are both
there once the stream works again, and after loading what was saved. It also damages the instances in a database and
checks that these blocks can be saved again, changes the stream while it can not be read, and removes instances while they
are loading normally. It runs with `VoxelTerrain` and both streaming systems of `VoxelLodTerrain`, and mesh blocks of 16
and 32 voxels. It needs Godot 4.5 or newer (`Logger`). It prints errors about the database on purpose. `-- N` only runs
case N. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_read_errors.gd   # prints "Instance read errors test passed", exit code 0
```

### Unreadable blocks test

`project/tests/unreadable_blocks.gd` uses a `VoxelStreamScript` that fails to read one block for some time, by returning
an error, by returning an invalid result, or because of a script error. It checks that the block stays unloaded and can
not be edited meanwhile, that `get_statistics` tells it, and that the block has its saved voxels afterwards. It also
checks that a multiplayer client only gets the block once the server could read it (UDP port 29605), and that a stream
without `_load_voxel_block` lets the generator make the blocks. It needs Godot 4.5 or newer (`Logger`), and causes a
script error on purpose. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/unreadable_blocks.gd   # prints "Unreadable blocks test passed", exit code 0
```

### Instance area removal test

`project/tests/instance_area_removal.gd` removes instances of a `VoxelInstancer` in spheres
(`remove_instances_in_sphere`) and by editing the terrain, then unloads the blocks and loads them from the file. It checks
that the right instances are removed, that all others are where they were, that removal callbacks get the position of the
instance, and that bodies which only exist near the camera (`collision_distance`) are where the instances are. It runs with
`VoxelTerrain` and both streaming systems of `VoxelLodTerrain`, mesh blocks of 16 and 32 voxels, LOD 0 and 1, scenes, and
multimesh items with and without bodies. It also edits the terrain while the instances around it are still loading, then
saves or unloads the blocks, and checks that saved instances are not lost, and that edits of a blocky terrain keep its
scenes. With the blocky and the cubes mesher, edits of the air must remove nothing, and digging must remove exactly the
instances that lost their ground, on cubes, slabs, overhangs, posts, sides and the floor of a pool, on models that reach
several voxels out of theirs (also into the next block), and on models slightly smaller than their voxel. Results of older
loads that arrive last, and items that are there while another one still loads, are tested too; this needs a build with
`voxel_tests=yes`. Edits where voxels are loaded but instances are not must keep the saved ones, with
`VoxelStreamSQLite` and `VoxelStreamMemory`. It must pass with and without a renderer (`--headless`). It needs Godot 4.5
or newer (`Logger`). `-- N` only runs case N. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/instance_area_removal.gd   # prints "Instance area removal test passed", exit code 0
```

### Light API test

`project/tests/light_api.gd` lights a small `VoxelTerrain` over flat ground, places a light source in the air and
removes it, and checks what `VoxelTool.get_voxel_light` reads around it after `VoxelTerrain.block_light_changed`
(with the release `voxel.gdextension` copied as above; the CI test job runs it too):

```sh
"<godot.exe>" --headless --path project -s res://tests/light_api.gd   # prints "Light API test passed", exit code 0
```

### Block shaders demo test

`project/tests/block_shaders_demo.gd` checks the example shaders of `project/demos/block_shaders`: the code on the page
`doc/source/blocky_shaders.md` must be the code of the demo, and the lamp in its closed cave must give the expected voxel
light, and none to the cave beside it. With a renderer it also checks that floor without voxel light is black and floor
with it is not, and that the shadow of leaves moves with the wind. It can save screenshots. The CI does not run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/block_shaders_demo.gd   # prints "Block shaders demo test passed", exit code 0
"<godot.exe>" --path project --resolution 960x540 -s res://tests/block_shaders_demo.gd -- --screenshots=<folder>   # opens a window
```

### Light updates test

`project/tests/light_updates.gd` checks that light follows library and mesher changes, that edits are not meshed before
their light is computed, that they get it soon while blocks around them load or are edited all the time, that blocks
beside constant edits are lit within a fixed number of lighting tasks, that the region nearest to a viewer is lit
first, also after the viewer moved and in tall terrains, that edits
which change no visible light (and voxel metadata) mesh nothing else, that light
is not sent to multiplayer clients (two peers on localhost, on a free UDP port), that colored light mixes across
block borders and can be switched while blocks load, that blocks with colored light are saved to region files, that
meshes get its colors, that a terrain and a mesher that do not agree about colored light are reported once, and that
mesh blocks hidden by occlusion culling keep casting shadows.
`-- --only=library,edit,loading,unchanged,colored,multiplayer,shadows` picks parts, which can run at the same time in
separate processes, as can several runs of the whole test. `--threads=1` runs it with one voxel thread. It does not
depend on the speed of the computer: where the order of events matters, a generator script holds lighting tasks and
loading blocks until the test releases them, and waits only fail after 60 seconds, telling where and what lighting was
doing. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/light_updates.gd   # prints "Light updates test passed", exit code 0
```

### Light surface heights test

`project/tests/light_surface_heights.gd` digs a pit in a terrain whose bounds end below the generated ground, with a
built-in generator and with a script, and checks that `VoxelTerrain.light_surface_heights_enabled` decides whether the
sky lights it, also when it changes while blocks load. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/light_surface_heights.gd   # prints "Light surface heights test passed", exit code 0
```

### Failed saves test

`project/tests/failed_saves.gd` saves instances of a `VoxelInstancer` to a stream that cannot write them and checks that
they are still there when their block loads again but don't go to another stream, that
`VoxelSaveCompletionTracker.has_failed` reports failures until the blocks are saved, and that script streams still work.
It also checks that edits of which the newest save failed are still there when an older one worked, and that
voxels and instances that could not be saved are saved by the next `save_modified_blocks()`, once, with the newest
change, and that no copy of them is left in memory then. It runs with
`VoxelTerrain` and `VoxelLodTerrain`. It prints errors about blocks that could not be saved on purpose. The
CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/failed_saves.gd   # prints "Failed saves test passed", exit code 0
```

### Save unloaded instances test

`project/tests/save_unloaded_instances.gd` changes instances of a `VoxelInstancer`, unloads their block while the stream
is busy, then calls `save_modified_blocks()`. Once its tracker is complete, another connection to the database must find
the changes. It runs with `VoxelTerrain` and `VoxelLodTerrain`. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/save_unloaded_instances.gd   # prints "Save unloaded instances test passed", exit code 0
```

### Save then kill test

`project/tests/save_then_kill.gd` starts a second Godot that edits blocks, unloads some of them, saves, waits for the
tracker, writes a marker file and kills itself. The first one then looks for the edits in the files. It runs with
`VoxelStreamSQLite` and `VoxelStreamRegionFiles`, and with `VoxelTerrain` and `VoxelLodTerrain`. It shows that saves
survive a killed process, not that they survive a power failure. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/save_then_kill.gd   # prints "Save then kill test passed", exit code 0
```

### Box mover example test

`project/tests/box_mover_example.gd` runs the code of "Move and slide" in `doc/source/blocky_terrain.md`: a character waits
until the terrain is loaded, falls on the ground, walks up two steps of half a block, stops at a wall and jumps. It also
uses the falling option of `VoxelBoxMover` from a script. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/box_mover_example.gd   # prints "Box mover example test passed", exit code 0
```

### Box move result test

`project/tests/box_move_result.gd` uses `VoxelBoxMover.move_box` from a script: standing, climbing, hitting a ceiling, one
result for several boxes, and calls that can't work, which print errors on purpose. It also checks that 10,000 calls create
no objects. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/box_move_result.gd   # prints "Box move result test passed", exit code 0
```

### Box move volumes test

`project/tests/box_move_volumes.gd` uses `VoxelBoxMover.move_box_against` from a script: a box walks from a terrain up half
blocks onto a volume, through a doorway 0.1 wider than the box, and down to the terrain again, with the volume at 0, 30,
45 and 90 degrees around Y, level or tilted by 8 degrees, at 30, 60 and 144 steps a second. It also checks results, nodes
that can't be used, which print errors on purpose, and runs the example of "Walking on volumes" in
`doc/source/blocky_terrain.md`. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/box_move_volumes.gd   # prints "Box move volumes test passed", exit code 0
```

`project/tests/box_move_volumes_bench.gd` measures 1,000 moves on a volume of 500 voxels, alone and with 100 other volumes
in the list that the box can't reach. It checks no times, and CI does not run it. Use a release build without tests (see
"Blocky meshing benchmark"). Median of 40 runs on a Windows PC, from GDScript:

| Volume | Stands | Walks | Along a wall | With 100 others |
|---|---|---|---|---|
| Not turned | 2.7 ms | 2.6 ms | 2.6 ms | 14.3 to 14.5 ms |
| 30 degrees around Y | 2.1 ms | 2.5 ms | 2.6 ms | 14.0 to 14.4 ms |
| Also tilted by 8 degrees | 2.7 ms | 3.2 ms | 3.3 ms | 14.3 to 15.4 ms |

So each volume out of reach costs about 0.12 microseconds for each move. Nearly all of it is getting the node and its
transform from the engine. The test whether it is in reach takes about 0.01.

### Box move batch test

`project/tests/box_move_batch.gd` uses `VoxelBoxMover.move_boxes` from a script: all results and flags are those of
`move_box`, arrays that the script keeps don't change, 1,000 calls create no objects, and calls that can't work, which
print errors on purpose, leave an empty batch. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/box_move_batch.gd   # prints "Box move batch test passed", exit code 0
```

### Erase shapes test

`project/tests/erase_shapes.gd` edits blocky voxels of a buffer and of both terrains with each shape of `VoxelTool`. In
`MODE_REMOVE`, the same voxels as in the other modes must change, to `eraser_value`. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/erase_shapes.gd   # prints "Erase shapes test passed", exit code 0
```

### Top voxels test

`project/tests/top_voxels.gd` uses `VoxelToolTerrain.get_top_voxels` from a script: results before and after loading, after
edits and outside of the bounds, the example of the class reference, and calls that can't work, which print errors on
purpose. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/top_voxels.gd   # prints "Top voxels test passed", exit code 0
```

### Connected voxels test

`project/tests/connected_voxels.gd` uses `VoxelToolTerrain.find_connected_voxels` from a script: results compared with a
search made in the script, each limit, the examples of the class reference, callbacks that edit, search again, change the
rules, fail, or free the terrain or their own object, saving `VoxelConnectionRules`, damaged data, and calls that can't
work, which print errors on purpose. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/connected_voxels.gd   # prints "Connected voxels test passed", exit code 0
```

### Lift voxels test

`project/tests/lift_voxels.gd` lifts structures out of a terrain, places them elsewhere and back, and compares voxels,
metadata, light and meshes with a terrain that was edited voxel by voxel, with and without light. It counts how often each
mesh block is built, and for voxels that are far apart also which blocks are saved and how many meshes are built. It also
tests places that are only partly loaded, saving and loading, turned types, the examples of the documentation, and
everything that is refused, which prints errors on purpose. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/lift_voxels.gd   # prints "Lift voxels test passed", exit code 0
```

### Voxel volume test

`project/tests/voxel_volume.gd` uses `VoxelVolume` and `VoxelToolVolume` from a script: settings, signals in and outside of
the scene tree, edits in signal handlers, freeing volumes at any time, raycasts, box movement, and functions that volumes
don't support, which print errors on purpose. CI runs it. The edits themselves are compared with a plain array by the unit
tests `test_voxel_volume_*`. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/voxel_volume.gd   # prints "Voxel volume test passed", exit code 0
```

### Volume meshes test

`project/tests/volume_meshes.gd` compares the meshes of `VoxelVolume` with those of a `VoxelTerrain` with the same voxels,
triangle by triangle with all vertex attributes, for both chunk sizes, several kinds of models, both meshers, and random edits
during meshing. It also tests the signals, changes of the mesher and its library, freeing volumes at any time and physics
interpolation. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/volume_meshes.gd   # prints "Volume meshes test passed", exit code 0
```

`--only=` and a list of the names in `TESTS` runs a part of it. The unit tests `test_volume_meshes_*` count how many meshes
are requested, and compare everything that is visible at any time during random edits with the states between the edits.

Without a renderer, nothing tells what reaches it. `project/tests/volume_render.gd` looks at rendered images for that:
materials, layers, visibility, shadows, shadow occluders, GI mode, world and transform. It needs a screen and the Forward+
renderer, so CI doesn't run it:

```sh
"<godot.exe>" --path project -s res://tests/volume_render.gd   # prints "Volume render test passed", exit code 0
```

### Volume safety test

`project/tests/volume_safety.gd` creates, edits, loads, moves, changes and frees many `VoxelVolume` at random for 20 seconds
while their meshes are built, also in handlers of their signals. In between and at the end, it compares their meshes with those
of new volumes with the same voxels. Afterwards there must be no task left, and as many objects and as much voxel memory as
before. It also tests leaving the scene tree at each moment of meshing, that no meshes are built without a screen, and ends
while volumes are meshed. CI runs it. To run it, also without `--headless`:

```sh
"<godot.exe>" --headless --path project -s res://tests/volume_safety.gd   # prints "Volume safety test passed", exit code 0
```

`--seed=N` chooses other random actions, and `--seconds=N` how long they take. The order also depends on when threads finish, so
the same seed doesn't repeat a run exactly. `--only=` and a list of the names in `TESTS` runs a part of it. The option
`--no-leaks` of `.github/scripts/run_scene_test.sh` makes it fail if Godot tells at exit that something was leaked. The unit
test `test_volume_meshes_changes_during_tasks` makes each change while tasks wait, run, and are finished but not applied.

### Voxel raycaster test

`project/tests/voxel_raycaster.gd` casts rays at volumes and terrains from a script: nodes under other nodes, terrains of
which only a part is loaded (compared with `VoxelTool.raycast`), lists with nodes that can't be used, nodes that are freed
after the ray, and the example of the manual. It causes errors on purpose. CI runs it. The unit tests `test_raycast_volume_*`
and `test_raycast_nodes_*` compare random rays at random volumes and terrains, which are moved, turned, scaled, mirrored,
skewed and far away, with a slow search through the sides of all collision boxes in world space. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/voxel_raycaster.gd
```

### Volume body test

`project/tests/volume_body.gd` tests `VoxelVolume.body_enabled` without a screen: an edited voxel changes the shapes of one
chunk, an item rests on a volume, is carried along and falls through a hole, jumps give no velocity, turned, scaled and
mirrored volumes, changes in signal handlers and at random while tasks run, and what areas see. CI runs it with both physics
engines. `--physics-engine` of `.github/scripts/run_scene_test.sh` chooses one by writing `project/override.cfg` while the test
runs, so don't run other tests of the same project at that time:

```sh
bash .github/scripts/run_scene_test.sh --physics-engine "Jolt Physics" volume_body 300 "Volume body test passed" "--engine=Jolt Physics"
bash .github/scripts/run_scene_test.sh --physics-engine GodotPhysics3D volume_body 300 "Volume body test passed" --engine=GodotPhysics3D
```

`--only=` and a list of the names in `TESTS` runs a part of it. The unit tests `test_collision_box_merger_*` compare merged boxes
with a slow reference. `project/tests/volume_body_bench.gd` measures shapes, edits and moves, and checks no times.

### Volume bytes test

`project/tests/volume_bytes.gd` turns a `VoxelVolume` into bytes and back from a script: signals after loading in and outside
of the scene tree, error codes, the origin in scenes, and how much memory invalid data can make it reserve. It causes errors
on purpose, without printing them. CI runs it. The unit tests `test_volume_serializer_*` compare random volumes, change the
order of edits, cut and damage data (also with a checksum that is valid again), and have the bytes of a volume of version 1.
To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/volume_bytes.gd   # prints "Volume bytes test passed", exit code 0
```

### Path table test

`project/tests/path_table.gd` runs the example of `doc/classes/VoxelPathTable.xml` and uses a `VoxelPathTable` from a
script: `changed` is emitted once for each real change, and not for equal, invalid or default values, and a saved table
is the same after loading. It prints errors on purpose. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/path_table.gd   # prints "Path table test passed", exit code 0
```

### Path search benchmark

`test_path_search_bench` (`tests/voxel/test_path_search.cpp`) searches between the corners of a world of 48 x 24 x 48
voxels with hills made of full and half blocks, and walls with gaps. The agent is 1 or 2 wide and 1.8 high, climbs 1 and
drops 3. It cannot climb ladders or swim. "Without a way" has the target in the air, so everything that can be reached is
visited. It prints the median time of a search, including the copy of the blocks, and checks no times. Run it with a
release build, as described in "Blocky meshing benchmark", with `--include=test_path_search_bench`.

Windows, MSVC, Ryzen 7 5800X, Godot 4.7.2, 9 runs of each build, alternating (2026-12-30). "Before" is the first version
of the search, with the same results. Median of the runs, with the lowest and highest run in parentheses. Two other
programs used one hardware thread each, so the benchmark ran on a core of its own.

| Agent, target | Cells visited | Before, us per search | After, us per search | After, ns per cell |
|---|---|---|---|---|
| 1 wide, with a way | 1007 | 1083 (1068-1093) | 804 (800-812) | 798 |
| 1 wide, without a way | 1969 | 2028 (2010-2461) | 1517 (1504-1624) | 770 |
| 2 wide, with a way | 1127 | 2044 (2026-2510) | 1384 (1367-1417) | 1227 |
| 2 wide, without a way | 1830 | 3212 (3181-3637) | 2197 (2171-2209) | 1200 |

### Pathfinder test

`project/tests/pathfinder.gd` uses `VoxelPathfinder` from a script: settings of agents with limits, saving and damaged
data, a terrain and table saved in a scene, a terrain, table, agent, mesher or library that is missing or freed, every
status that a script can get, changes of the table and the library between searches, four threads that search at once, a
generator that searches while it generates blocks, and the examples of the class references. The character of one example
walks along whole paths with `VoxelBoxMover`. It prints errors on purpose. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/pathfinder.gd   # prints "Pathfinder test passed", exit code 0
```

### Path requests test

`project/tests/path_search.gd` requests paths with `VoxelPathfinder.request_path`, with one and with four threads. 500
random requests must give the same results as `find_path` and one signal each. It checks the order of priorities, that
low ones are not left out, the limit of signals per frame, cancelling at any time, and handlers that request, cancel,
change the terrain, or remove or free the pathfinder. It lowers the number of threads while requests wait. During
searches, it edits and unloads the terrain, changes its stream, generator, mesher and library, and frees the terrain or
the pathfinder. It also uses two terrains at once, saves and loads while a single thread searches, and runs the second
example of the class reference. It has no camera. It prints errors on purpose. `--rounds=N` repeats the parts with
random timing more often, `--seed=N` changes the random numbers. CI runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/path_search.gd   # prints "Path search test passed", exit code 0
```

### Path search demo

`project/examples/path_search/path_search.tscn` shows 50 agents of three sizes that search paths with `VoxelPathfinder` and
walk along them with `VoxelBoxMover`, in a small world with everything a `VoxelPathTable` can describe. The top of
`path_search.gd` tells what clicks do. With `--check` it checks itself for 5000 steps: a gap in a wall is closed, also
between a search and its result, a closed room is opened, and voxels are put in the way of agents. Each agent must reach
at least 3 targets, find another way when it has to, never get stuck and never touch what it must not. It waits for
results that take more than 30 steps, so it does not depend on the speed of the computer. `--seed=N` gives the agents
other targets, `--threads=N` sets the number of voxel threads. `project/tests/path_search_demo.gd` first runs the example of
`doc/source/navigation.md`, then this check. CI runs it:

```sh
"<godot.exe>" --path project res://examples/path_search/path_search.tscn   # opens a window
"<godot.exe>" --headless --path project res://examples/path_search/path_search.tscn -- --check   # prints "Path search demo check passed", exit code 0
"<godot.exe>" --headless --path project -s res://tests/path_search_demo.gd -- --check   # with the example of the manual
```

### Path requests benchmark

`project/tests/path_search_bench.gd` uses the generator of the terrain benchmark, without rendering. It measures 50
requests in one frame on an idle terrain at 60 frames per second (paths stay in about 48 x 24 x 48 voxels), how long
loading everything within 320 voxels takes with and without 50 requests per second, in turn, and how long freeing the
last terrain takes with a full queue. It checks no times. Run it with a release build, as described in "Blocky meshing
benchmark". `--threads=N` sets the number of voxel threads, `--rounds=N` how often each is measured, and
`--only=idle,load,free` picks some.

```sh
timeout 300 "<godot.exe>" --headless --path project -s res://tests/path_search_bench.gd
```

Windows, MSVC, Ryzen 7 5800X (16 hardware threads, 8 voxel threads, so 4 for searches), Godot 4.7.2, 5 runs
(2026-12-30). Medians of each run, from the lowest to the highest, with the lowest and highest single value in
parentheses. Two other programs were running, one of which used one hardware thread.

| Measured | Time in ms |
|---|---|
| 50 requests, targets on the ground: main thread in the slowest frame | 0.084-0.088 (0.070-0.193) |
| Until all are answered, with 8 signals per frame | 117 (100-117) |
| 50 requests, everything visited: main thread in the slowest frame | 0.073-0.081 (0.066-0.115) |
| Until all are answered | 117 (117) |
| Loading without requests | 1820-1844 (1785-1902) |
| Loading with 50 requests per second | 1819-1839 (1807-1871) |
| Freeing the last terrain, empty queue | 2.9-3.6 (2.6-30.8) |
| Freeing the last terrain, 1000 requests in the queue | 5.4-6.2 (5.0-6.6) |

### Voxel volume benchmark

`project/tests/voxel_volume_bench.gd` measures how long setting one voxel of a `VoxelVolume` takes on the main thread, with
500 and 5000 voxels, in one piece and with each voxel in its own block, which is the worst case for finding the used box
again. It also measures each edit together with the signal `changed`. It checks no times. Run it with a release build, as
described in "Blocky meshing benchmark". `--edits=N` sets how many edits are measured of each kind.

```sh
"<godot.exe>" --headless --path project -s res://tests/voxel_volume_bench.gd
```

Measured with a release build on Windows, 5 runs with 2000 edits of each kind, nothing else running. Microseconds for one
voxel, including the call from the script. Means are the lowest and highest of the 5 runs:

| Volume | Mean, edits that keep or enlarge the used box | Mean, edits that make the used box smaller | Slowest 1% start at | Slowest |
|---|---|---|---|---|
| 500 voxels in one piece | 3.2 - 4.6 | 3.2 - 3.4 | 9 | 64 |
| 500 voxels, each in its own block | 3.0 - 6.4 | 7.8 - 8.5 | 13 | 55 |
| 5000 voxels in one piece | 3.6 - 5.4 | 3.3 - 3.9 | 10 | 75 |
| 5000 voxels, each in its own block | 3.1 - 5.1 | 54 - 63 | 155 | 294 |

The signal adds about 1 microsecond. With it, the slowest edit of the volumes of 500 voxels took 137 microseconds, and
99% of each kind took at most 16.

### Volume meshes benchmark

`project/tests/volume_meshes_bench.gd` measures how much time of the main thread the meshes of `VoxelVolume` take: a hundred
volumes that stand or move, next to the same meshes in `MeshInstance3D` nodes, and edits. Each edit is also made while
the one before it is meshed, which is when voxels are copied on the main thread. It checks no times, but fails if standing
volumes have anything to do in a frame. Run it with a release build, as described in "Blocky meshing benchmark".
`--volumes=N`, `--frames=N` and `--edits=N` set how much is measured.

```sh
"<godot.exe>" --headless --path project -s res://tests/volume_meshes_bench.gd
```

Measured with a release build on Windows, 5 runs, without a renderer. Microseconds on the main thread, lowest and highest
median of the 5 runs. First a hundred nodes, including the loop of the script that moves them (17 to 23 with empty
`Node3D`):

| | 100 volumes with 8 chunks each | 100 `Node3D` with 8 `MeshInstance3D` each |
|---|---|---|
| Standing, added to a frame | 0 | not measured |
| Moved in a process frame | 82 - 83 | 113 - 117 |
| Moved in a physics frame, with physics interpolation | 33 - 42 | 102 - 125 |
| Each process frame then, for the interpolation | 88 - 92 | by the engine, not measured |

Edits of a volume of 128x64x128, with chunks of 16 / of 8. "Copied" is the start of meshing after an edit that came while
its chunks were meshed. "End" is the time in all frames together until the meshes are visible. It includes creating the mesh
resources, which happens in threads with most renderers:

| Edit | The edit itself | Start of meshing | Start, copied | End |
|---|---|---|---|---|
| One voxel, 1 chunk | 6 - 10 / 6 - 9 | 5 - 8 / 5 - 8 | 12 - 18 / 8 - 11 | 31 - 41 / 15 - 22 |
| One voxel in the corner of 8 chunks | 8 - 10 / 7 - 10 | 20 - 24 / 20 - 25 | 63 - 71 / 33 - 41 | 190 - 208 / 67 - 82 |
| Sphere with a radius of 5, 8 chunks | 36 - 39 / 35 - 40 | 20 - 24 / 20 - 26 | 63 - 72 / 33 - 40 | 190 - 207 / 71 - 86 |
| Box of 64x64x64 | 207 - 232 / 231 - 258 | 57 - 68 / 175 - 190 | 966 - 1432 / 1490 - 1630 | 4611 - 5569 / 4738 - 5498 |

### Voxel raycaster benchmark

`project/tests/voxel_raycaster_bench.gd` measures `VoxelRaycaster.cast_ray` with one ray at 100 turned volumes of 500 voxels,
of which it passes 3, and at fewer volumes and a terrain. It checks no times. Run it with a release build, as described in
"Blocky meshing benchmark". `--rays=N` sets how many rays each of the 9 rounds has. On one PC, a ray at the 100 volumes took
about 20 microseconds. About 17 of them are for finding out which volumes the ray can hit, so the time depends mostly on how
many nodes are in the list. The slowest round, with other programs running at the same time, took 36.

```sh
"<godot.exe>" --headless --path project -s res://tests/voxel_raycaster_bench.gd
```

### Volume bytes benchmark

`project/tests/volume_bytes_bench.gd` measures `VoxelVolume.save_to_bytes` and `load_from_bytes` with 10,000 voxels, in one
piece of 25x20x20 and scattered in a cube of 256 voxels, with and without metadata on each voxel (a dictionary with a number
and a text). It checks no times. Run it with a release build, as described in "Blocky meshing benchmark". `--runs=N` sets how
often each is measured.

```sh
"<godot.exe>" --headless --path project -s res://tests/volume_bytes_bench.gd
```

Measured with a release build on Windows, 5 runs with 50 repetitions each, while two other Godot processes were running.
Milliseconds, lowest and highest median of the 5 runs:

| Volume | Size | Save | Load |
|---|---|---|---|
| In one piece (a repeating pattern of 50 types) | 717 bytes | 0.02 | 0.06 |
| In one piece, each voxel with metadata | 97 KB | 18.5 - 18.9 | 18.5 - 19.1 |
| Scattered, 2 or 3 voxels in each of about 3,700 blocks | 224 KB | 27.7 - 28.0 | 30.4 - 31.2 |
| Scattered, each voxel with metadata | 395 KB | 49.7 - 50.5 | 54.4 - 55.5 |

The slowest single save took 84 ms and the slowest load 85 ms, both scattered with metadata. The
load time of the second row was measured again after the change described in "Metadata benchmark"; it was 32.5 to 33.0. The
other rows did not change. The slowest loads
of volumes with 16 MiB of metadata, the most that is allowed, took 1.1 s (2 million empty dictionaries). With 4096 entries,
one of them 15 MiB large, it took 18 ms.

### Metadata benchmark

`project/tests/metadata_bench.gd` measures how long `VoxelBlockSerializer` takes to save and load one block of 16x16x16 voxels,
without compression, depending on its metadata: small dictionaries with a number and a text, and one value of 15 MiB. It
checks no times. Run it with a release build, as described in "Blocky meshing benchmark". `--runs=N` sets how often each is
measured.

```sh
"<godot.exe>" --headless --path project -s res://tests/metadata_bench.gd
```

Measured with a release build of the GDExtension on Windows, before and after all values of a block were decoded from one
copy of its metadata. 5 runs each, alternating, with 40 repetitions (1 run with 3 for the last row), while one other Godot
process was running. Lowest and highest median of the runs:

| Entries | Save before | Save after | Load before | Load after |
|---|---|---|---|---|
| 0 | 0.3 µs | 0.3 µs | 0.1 µs | 0.1 µs |
| 1 | 1.4 - 2.3 µs | 1.4 µs | 1.3 - 2.1 µs | 1.3 µs |
| 10 | 9.8 - 10.0 µs | 9.7 - 9.9 µs | 10.6 - 10.9 µs | 9.7 - 9.9 µs |
| 100 | 92 - 94 µs | 93 - 96 µs | 123 - 128 µs | 97 - 118 µs |
| 4096 | 3.9 - 4.3 ms | 3.8 - 4.4 ms | 19.7 - 21.6 ms | 4.3 - 5.5 ms |
| 4096, one of them 15 MiB large | 16 ms | 15 ms | 12.9 s | 21 ms |

### LOD reset after an edit test

`project/tests/lod_reset_after_edit.gd` edits a `VoxelLodTerrain` and, in the same frame, sets a property that drops its
voxels (generator, stream, format, streaming system, full load mode, LOD count) or keeps them (mesh block size,
bounds), with both streaming systems. It checks that this does not crash, that edits done afterwards are meshed and
saved in each LOD, and that the first edit is too if the voxels were kept. It also keeps the thread that loads blocks
busy while full load mode starts, and checks that the terrain and its saved edits appear afterwards. With clipbox
streaming, it also edits blocks that have a mesh but are not shown yet, because one of their siblings still waits for
the generator. It needs Godot 4.5 or newer (`Logger`). `-- N` only runs case N. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/lod_reset_after_edit.gd   # prints "LOD RESET AFTER EDIT OK", exit code 0
```

### Multiplayer blocks test

`project/tests/multiplayer_blocks.gd` replicates a `VoxelTerrain` between two peers on localhost (UDP ports 29572 to
29584) and checks that the client gets an edit done between the moment blocks are queued for it and the moment they
are sent, that it is not sent queued blocks it no longer needs, that viewers removed since the terrain last processed
are skipped, and that it does not save edited blocks it unloads, even with a stream or after losing its connection. A
server still saves them after closing its peer, and edits, also those of which the save failed, are saved or discarded
as documented when a peer changes roles. It needs Godot 4.5 or newer (`Logger`). The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/multiplayer_blocks.gd   # prints "Multiplayer blocks test passed", exit code 0
```

### Connected textures edits test

`project/tests/connected_textures_edits.gd` places and removes grouped cubes on each side of the face borders, edges
and corners where eight mesh blocks meet, and checks after each edit that all meshes (UVs and all other arrays) equal
those of a terrain meshed from scratch with the same voxels. It also checks that each edit really had to change the
neighbor blocks. Cases: `VoxelTerrain` without and with light and LOD 0 of `VoxelLodTerrain`, each with mesh blocks of
16 and 32 voxels; `-- --only=terrain16,terrain32,light16,light32,lod16,lod32` picks some. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/connected_textures_edits.gd   # prints "Connected textures edits test passed", exit code 0
```

### Fluid limit test

`project/tests/blocky_fluid_limit.gd` bakes both kinds of blocky library with 255 and with 256 fluids. It checks that only
the second one prints errors, one for each model of the last fluid, that nothing is drawn for these models, and that the
first and the last supported fluid are drawn. It prints these errors on purpose. The CI test job runs it:

```sh
"<godot.exe>" --headless --path project -s res://tests/blocky_fluid_limit.gd   # prints "Blocky fluid limit test passed", exit code 0
```

### Hide terrains test

`project/tests/hide_terrains.gd` hides parents of both terrains, and counts the meshes, shadow occluders and instances
that the rendering server can draw: those that exist, those that are built while a parent is hidden, and those of
terrains that leave and enter the tree. It needs a library that was built with `voxel_tests=yes`. CI runs it. To run it:

```sh
"<godot.exe>" --headless --path project -s res://tests/hide_terrains.gd   # prints "Hide terrains test passed", exit code 0
```

### Terrain benchmark

`project/tests/terrain_bench.gd` measures a blocky `VoxelTerrain` (3D noise with overhangs and caves, one cube model,
16-voxel mesh blocks, bounds Y -128..192, a shadowed sun) at view distance 320: at a point on the surface and in a cave
after loading settles (120 frames each), then a 15 s straight flight at 40 m/s. It prints draw calls, triangles,
objects, the main-thread time of the terrain's process (measured between two probe nodes), `time_occlusion_culling`,
`occlusion_culled_blocks` and the shown mesh blocks. It needs a renderer (not `--headless`: draw calls are 0 there)
and runs with upstream builds too (fork-only properties are set only if they exist). Run it with a wall-clock limit:

```sh
timeout 280 "<godot.exe>" --path project --rendering-method forward_plus --resolution 1280x720 \
    -s res://tests/terrain_bench.gd -- --view 320 [--culling] [--gen-delay-us 3000] [--fly-seconds 15] [--dump <prefix>]
```

`--gen-delay-us N` makes each generated block N us slower (a stand-in for a generator written in script, so the
flight is limited by generation); `--dump <prefix>` writes the names of the shown mesh blocks at the two
static points, to diff two builds. `--decor` decorates the generator (light emitters and partly transparent blobs, in script), `--light` adds `--decor` and turns on `light_enabled` (terrain and mesher), `--check-light N` checks N voxels around each static point (each must equal max(its emission, neighbors' light minus opacity)), `--no-probe` drops the main-thread reads (16 `get_voxel` (+ `get_voxel_light` with `--light`) a frame around the camera, timed). It also prints stalls, the worst viewer box change, `process_light`, meshed blocks and a loading timeline. `--sqlite <file>` adds a `VoxelStreamSQLite`; with a slowed generator at view 192
or more it did not finish loading within the limit with either build (upstream too); not investigated.

**Draw calls against upstream (2026-12-16).** This benchmark, built at the upstream base
5c13111d and at 8bcf1fa3 with culling off, finds none of the fork patches adding draws: the shown mesh blocks at both
static points are the same blocks (diffed with `--dump`) and every number matches, with a fast generator and with a
3 ms and a 15 ms slower one (static: 2475 / 2539 draw calls, 6116 / 6156 blocks, 0 empty mesh instances, one surface
per block; flight 2185 vs 2174, 2161 vs 2163, 1703 vs 1720). No duplicate or empty mesh instances, queued unloads stay
hidden, and the light patches do not change meshes when off. The upstream
`return` in "Cancel missing blocks" (fixed by the skipped-mesh-blocks patch) never triggered here (no
"never requested" message in `--verbose` runs); where it does, upstream stops requesting the blocks entering the view
for that box change and leaves holes, so drawing those blocks is correct.

**Occlusion culling cost (2026-12-16).** The first version rebuilt the grid from every mesh block, flooded it and
visited every mesh block again whenever anything changed, which while streaming is every frame. Now the grid is kept up to date (see the patch line
below). Benchmark above, view 320, culling on, 8bcf1fa3 -> this change (3 runs before, 2 after):

| | before | after |
|---|---|---|
| surface / cave (static): draw calls, culled blocks | 761 / 748, 4461 / 4324 | the same |
| flight, fast generator: culling avg / worst | 0.082 / 4.77 ms | 0.021 / 4.65 ms |
| flight, generator +3 ms (streaming): culling avg / worst | 0.55-0.59 / 3.4-4.2 ms | 0.03-0.08 / 3.4-3.7 ms |
| flight, generator +3 ms: terrain process avg / worst | 0.60-0.65 / 5.3-6.0 ms | 0.12-0.13 / 4.2-5.0 ms |

The worst frames left are the full floods when the camera enters another block (about 40 000 cells at 320). A check
run (not committed) that compared every frame of a flight with a full flood from scratch found no block hidden that
should be shown, and on average 0.01 blocks a frame shown that a full flood would hide. Average draw calls in the
flight vary with frame timing (the flight is timed by the clock while streaming): 650-680 before, 760-800 after, and
720-730 vs 700 with that check slowing both to the same frame rate.

**Light channel cost (2026-12-16).** With `light_enabled`, one lighting task at a time held a write lock over its whole
area: at view 320 it took 8.3 s for 5320 blocks, then 2.2 s more for only 69 mesh blocks; the flight drew 196 draw calls
(light off 2695), the terrain process peaked at 116.6 ms and a viewer box change at 22.6 ms. Parallel tasks alone made
it worse (box changes up to 226 ms, read lock starvation of `VoxelData::view_area`). The fix is in the light patch line
below: copies and short per-block locks, parallel regions, unlit blocks treated as missing (the sky flood per block went
from about 33 000 to 1 600 voxels; about 0.3 ms a block instead of 0.7-4 ms). Final build, `--fly-seconds 15`,
light off (`--decor`) vs on (`--light`), one run each:

| | load ms | surface draws | flight draws | meshed avg | terrain process avg / max ms | worst frame ms (>25 ms) | worst box change ms | process_light avg / max ms | reads max ms |
|---|---|---|---|---|---|---|---|---|---|
| 96 off / on | 231 / 287 | 658 / 658 | 396 / 386 | 390 / 380 | 0.008 / 0.70, 0.012 / 0.72 | 1.7 / 2.6 (0 / 0) | 0.46 / 0.46 | - / 0.003 / 0.45 | 0.07 / 0.43 |
| 320 off / on | 2223 / 4281 | 3066 / 3066 | 2702 / 2702 | 6200 / 6168 | 0.129 / 2.80, 0.315 / 5.09 | 11.2 / 22.4 (0 / 0) | 1.69 / 1.84 | - / 0.047 / 0.81 | 0.13 / 0.35 |
| 320 culling off / on | 2250 / 4300 | 1048 / 1048 | 1030 / 1012 | 6195 / 6169 | 0.115 / 5.91, 0.255 / 4.77 | 17.9 / 17.9 (0 / 0) | 1.93 / 2.01 | - / 0.031 / 0.70 | 0.42 / 0.17 |
| 320 generator +3 ms off / on | 17967 / 19441 | 3066 / 3066 | 2701 / 2695 | 5890 / 5368 | 0.140 / 3.08, 0.414 / 5.60 | 11.5 / 18.1 (0 / 0) | 1.92 / 1.99 | - / 0.173 / 0.80 | 0.17 / 0.05 |

Light roughly doubles the initial load at 320 (lighting waits for the blocks above), costs 0.1-0.3 ms a frame of main
thread on average and draws the same; with a generator 3 ms slower a block, the flight shows about 9% fewer meshed
blocks (lighting trails generation). Worst frames vary by several ms between runs of the same build (an earlier 320
light run: 14.2 ms). `--check-light 20000` found 0 wrong values at both static points. Decisions: blocks do not mesh
before their light is final (they would mesh twice and flash dark), and upstream's `view_area` locking is unchanged.
The view 96-192 runs used to freeze in their second frame (also at d9542e57): the GPU task runner deadlock (see its patch line).

### Blocky meshing benchmark

`tests/voxel/test_blocky_meshing_bench.cpp` meshes 16 blocks of 16^3 voxels (an area of 64x64) many times and prints
the median time per block and the vertices of all 16 blocks, with ambient occlusion on and off, and without light, with
light and with colored light. It checks nothing. `test_blocky_meshing_bench_ungrouped` meshes cubes without a
`connect_group`: hills made of three cubes with a
few holes ("terrain"), flat ground, and separate clusters of 2x2x2 cubes. `test_blocky_meshing_bench_grouped` meshes the
flat ground and the clusters with and without a group. On the flat ground only the sides along the border of the grouped
area split in four (244 of 4096); in the clusters every side does, which is the worst case.

To repeat the measurements, build the release library with the tests, let the editor load it instead of the editor
library, and run each test in its own process, with nothing else using the processor:

```sh
GODOT_CPP_PATH=thirdparty/godot-cpp scons platform=windows target=template_release voxel_tests=yes -j8
# In project/addons/zylann.voxel/voxel.gdextension (copied from the release one, see "Unit tests"), set:
#   windows.debug.x86_64 = "./bin/libvoxel.windows.template_release.x86_64.dll"
"<godot.exe>" --headless --path project --import
"<godot.exe>" --headless --path project res://tests/runner.tscn --quit-after 100 -- \
    --include=test_blocky_meshing_bench_ungrouped      # then again with test_blocky_meshing_bench_grouped
```

To compare with a version without the benchmark, copy `test_blocky_meshing_bench.*` into it and add the file to
`common.py` and the two tests to `tests/tests.cpp`. The file sets the properties of connected textures by name, so it
also compiles without them. Alternate the runs of the two builds.

**Colored light (2026-12-23).** Before (758c90af) and after `colored_light_enabled` was added, `target=editor` instead of
the release library, Windows, MSVC, Godot 4.7.2. Lowest of 14 alternating runs, with their median in parentheses, in us
per block. Other programs used the processor at the same time, so the spread is large and only the lowest values are
worth comparing:

| | occlusion | light, before | light, after | colored light |
|---|---|---|---|---|
| terrain | off | 184.4 (198.9) | 181.4 (208.8) | 215.9 (240.6) |
| terrain | on | 236.3 (255.1) | 233.6 (248.9) | 244.1 (260.7) |
| flat ground | off | 88.6 (94.7) | 84.2 (90.1) | 91.5 (101.5) |
| flat ground | on | 98.9 (168.1) | 92.3 (112.8) | 171.6 (191.3) |
| clusters | off | 831.2 (943.6) | 811.6 (1059.9) | 999.4 (1131.8) |
| clusters | on | 1434.0 (1594.4) | 1431.4 (1678.7) | 1600.8 (1780.8) |

Light without color is not slower than before. Colored light takes 3 to 23% longer; flat ground with occlusion was too
disturbed to tell (138.2 against 134.1 in `test_blocky_meshing_bench_grouped`). A vertex of a cube takes 32 bytes without
light, 40 with light and 36 with colored light (`RenderingServer.mesh_get_surface`).

**Connected textures (2026-12-22).** Measured before block data for shaders (#176) and the order of transparent faces
(#190) were merged; not repeated since. Windows, MSVC, Ryzen 7 5800X, Godot 4.7.2. Median of the runs' medians, with the
lowest and highest run in parentheses, in us per block.

Without groups, before the model properties were added (8699bf2e) and after connected textures (43e27661), 24 runs of
each build, alternating:

| | occlusion, light | before | after |
|---|---|---|---|
| terrain | off, off | 100.2 (94.1-113.6) | 96.3 (92.3-110.5) |
| terrain | on, off | 139.6 (137.5-159.3) | 138.8 (137.6-140.6) |
| terrain | off, on | 148.8 (108.4-161.8) | 145.6 (105.7-150.8) |
| terrain | on, on | 136.8 (135.6-181.3) | 134.1 (133.1-175.3) |
| flat ground | off, off | 48.9 (48.7-49.6) | 46.4 (46.1-53.9) |
| flat ground | on, off | 56.8 (56.1-64.0) | 55.3 (55.0-62.6) |
| flat ground | off, on | 63.4 (62.8-64.0) | 60.5 (60.2-68.1) |
| flat ground | on, on | 71.6 (71.1-72.9) | 70.8 (69.7-77.6) |
| clusters | off, off | 359.6 (353.2-376.4) | 359.2 (353.3-369.8) |
| clusters | on, off | 470.1 (462.1-509.2) | 474.2 (465.4-487.8) |
| clusters | off, on | 597.8 (588.7-613.6) | 594.6 (584.5-606.3) |
| clusters | on, on | 724.6 (663.8-745.8) | 719.1 (665.6-730.0) |

Nothing is slower beyond the spread: the largest increase is 0.9% (clusters, occlusion only), and the ranges of all cases
overlap. "Terrain" with light only takes either about 107 or about 148 us for a whole run, with both builds about
equally often (before: 10 and 14 runs, after: 11 and 13), so compare many runs of it. Why was not looked into.

With groups, 12 runs, next to the same cubes without a group:

| | occlusion, light | no group | grouped | time | vertices |
|---|---|---|---|---|---|
| flat ground | off, off | 46.7 (46.4-55.4) | 58.7 (58.4-66.8) | x1.26 | 16384 -> 19312 |
| flat ground | on, off | 55.3 (55.0-63.8) | 65.8 (65.6-74.1) | x1.19 | the same |
| flat ground | off, on | 60.4 (60.2-69.6) | 73.4 (73.1-81.9) | x1.22 | the same |
| flat ground | on, on | 69.8 (69.3-78.7) | 81.7 (81.5-90.2) | x1.17 | the same |
| clusters (worst case) | off, off | 358.3 (354.2-365.6) | 1764.4 (1752.4-1798.1) | x4.9 | 244068 -> 976272 |
| clusters (worst case) | on, off | 465.3 (461.8-483.2) | 1879.6 (1866.8-1893.8) | x4.0 | the same |
| clusters (worst case) | off, on | 574.2 (567.4-595.8) | 2266.1 (2252.7-2330.9) | x3.9 | the same |
| clusters (worst case) | on, on | 705.8 (698.8-712.3) | 2406.4 (2374.8-2439.9) | x3.4 | the same |

### Box mover benchmark

`test_box_mover_bench` (`tests/voxel/test_box_mover.cpp`) counts how many moves of `VoxelBoxMover` are done per
millisecond, with the code in use (`get_motion`, then `move_box` as "with report") and with a copy of the code from before
voxels were read under one lock (`tests/voxel/old_box_mover.*`). The terrain is loaded and nothing else uses it. It prints the median of 15 runs of 20 ms
for a box of 0.6 x 1.8 x 0.6 and one of 3 x 3 x 3, walking, walking without anything in the way sideways, and in the air,
and checks no times. Run it with a release
build, as described in "Blocky meshing benchmark", with `--include=test_box_mover_bench`.

`project/tests/box_mover_bench.gd` moves 200 boxes over new ground while a viewer flies at 40 m/s in a straight line, with
light on. Boxes too far behind are placed ahead of the viewer again, on loaded ground. It prints the longest frame and what
took time in it, and the longest and average time of all moves in a frame. It only uses `get_motion`, so it also runs with
older builds. With `--move-boxes`, it moves all boxes with one call of `move_boxes` instead. It takes about 25 s:

```sh
timeout 120 "<godot.exe>" --headless --path project -s res://tests/box_mover_bench.gd   # --view, --fly-seconds, --boxes, --no-light, --move-boxes
```

Results (release builds on Windows, 16 hardware threads, headless), as median (lowest-highest). An unrelated program used
about one hardware thread during all runs. Unit benchmark, 5 runs, in moves per millisecond:

| Box | Old code | New code | Ratio |
|---|---|---|---|
| 0.6 x 1.8 x 0.6, walking | 1101 (1081-1110) | 1863 (1855-1867) | x1.7 |
| 0.6 x 1.8 x 0.6, in the air | 1573 (1542-1583) | 2140 (2111-2156) | x1.4 |
| 3 x 3 x 3, walking | 185 (180-186) | 1251 (1249-1258) | x6.8 |
| 3 x 3 x 3, in the air | 243 (238-245) | 1638 (1635-1651) | x6.7 |

What `move_box` costs compared with `get_motion`, measured later, 6 runs. Reporting what the box touched takes 14 to 49 ns
per move. `get_motion` is as fast as before `move_box` was added:

| Box | `get_motion` | `move_box` | Cost |
|---|---|---|---|
| 0.6 x 1.8 x 0.6, walking | 1758 (1715-1766) | 1660 (1635-1666) | 6% |
| 0.6 x 1.8 x 0.6, in the air | 2118 (2077-2140) | 2056 (1980-2060) | 3% |
| 3 x 3 x 3, walking | 1286 (1268-1298) | 1210 (1191-1220) | 6% |
| 3 x 3 x 3, in the air | 1688 (1667-1707) | 1648 (1616-1664) | 2% |

Flight benchmark, 6 runs with each build, alternating, in ms. The time of the moves includes the script that calls them:

| | Before | After |
|---|---|---|
| All 200 moves in a frame, average | 0.267 (0.267-0.270) | 0.172 (0.171-0.173) |
| All 200 moves in a frame, longest | 0.670 (0.569-0.846) | 0.503 (0.417-0.603) |
| Frame, average | 0.326 (0.325-0.329) | 0.227 (0.226-0.231) |
| 99.9% of frames are shorter than | 1.46 (1.44-1.50) | 1.22 (1.18-1.23) |
| Longest frame | 3.13 (2.97-3.60) | 2.88 (2.58-3.10) |
| Moves in the longest frame | 0.48 (0.46-0.52) | 0.30 (0.29-0.31) |

The longest frame is hardly better, and the runs overlap. It is caused by the terrain's own process (2.2 to 3.0 ms of it),
not by the moves.

Climbing steps at any speed was measured later in the same way, with 7 runs of each build, alternating, in moves per
millisecond. "Before" is the new code of the first table:

| Box | Before | After | Change |
|---|---|---|---|
| 0.6 x 1.8 x 0.6, walking | 1877 (1835-1885) | 1782 (1755-1786) | -5% |
| 0.6 x 1.8 x 0.6, walking without steps | 1884 (1868-1903) | 1792 (1765-1807) | -5% |
| 0.6 x 1.8 x 0.6, in the air | 2142 (2118-2171) | 2101 (2084-2120) | -2% |
| 3 x 3 x 3, walking | 1257 (1244-1264) | 1289 (1283-1301) | +3% |
| 3 x 3 x 3, walking without steps | 1269 (1249-1271) | 1303 (1296-1318) | +3% |
| 3 x 3 x 3, in the air | 1644 (1628-1661) | 1691 (1683-1695) | +3% |

The small box needs about 27 ns more per move on the ground. This is not from climbing, but from keeping the margin and
from calculating relative to the voxel of the box, also far from the origin. The large box gains more from looking up the
model of air only once.

Moving all boxes with one call was measured later with the flight benchmark, 6 runs each, alternating, in ms. Two other
programs were open. The time of the moves includes the script:

| | Before the box movement work | `get_motion` in a loop | `move_boxes` |
|---|---|---|---|
| All 200 moves in a frame, average | 0.266 (0.256-0.276) | 0.197 (0.194-0.201) | 0.159 (0.156-0.160) |
| All 200 moves in a frame, longest | 0.597 (0.555-9.804) | 0.491 (0.435-0.716) | 0.386 (0.331-0.579) |
| Frame, average | 0.319 (0.308-0.326) | 0.246 (0.240-0.249) | 0.205 (0.203-0.210) |
| 99.9% of frames are shorter than | 1.45 (1.39-1.51) | 1.22 (1.19-1.27) | 1.10 (1.07-1.13) |
| Longest frame | 3.47 (3.13-10.26) | 2.93 (2.81-3.15) | 2.97 (2.75-3.18) |
| Moves in the longest frame | 0.47 (0.44-9.80) | 0.34 (0.31-0.39) | 0.25 (0.24-0.27) |

`move_boxes` takes 19% less time than the loop, because the script makes one call instead of 200. The longest frame is not
shorter with it: the terrain's own process causes most of it. In one run of the oldest build, a frame had 9.8 ms of moves;
the cause is not known.

A single `get_motion` became 1.5 to 2.6% slower when `move_boxes` was added (6 runs of each build, alternating), and 7% for
the 3 x 3 x 3 box in the air (1668 to 1556 moves per millisecond). That is 8 to 43 ns per move.

### Area reads benchmark

`project/tests/area_reads_bench.gd` searches the highest matching voxel of each of 64 x 64 columns of 256 voxels, in hills
with caves, ore and plants made from fixed seeds. It compares `VoxelToolTerrain.get_top_voxels` with scripts that do the
same with other functions. All results have to be the same, and it checks no times. Without `get_top_voxels`, it
only runs the scripts. Run it with a release build, as described in "Blocky meshing benchmark":

```sh
"<godot.exe>" --headless --path project -s res://tests/area_reads_bench.gd   # --samples=N, --uncompressed, --offset=N, --part=top_voxels, marks or lights
```

- "`get_voxel`" calls it for each voxel, from the top of each column down.
- "Byte loop" copies the area with `VoxelTool.copy` and goes through the bytes.
- The fastest scripts run almost no line for each voxel: they copy the area in layers from the top down, turn all searched
  IDs into one with `VoxelBuffer.remap_values`, and jump from match to match with `PackedByteArray.rfind`. Which height of
  the layers is the fastest differs, so 16, 32, 64 and 128 are measured, and the table has the best one. These scripts only
  work if the voxels of the terrain have no ID above 255, and they don't notice what is not loaded.

Results (2026-12-31, release build on Windows, MSVC, 16 hardware threads, Godot 4.7.2, headless). Median of 3 runs with 15
samples each (3 for the first two scripts). Other programs used between 6% and 66% of the processor, which changes times
by up to 1.8, and the factors much less. "Factor" compares with the fastest script, with the lowest and highest run in
parentheses:

| Voxels | Searched values | `get_voxel` | Byte loop | Fastest script | `get_top_voxels` | Factor |
|---|---|---|---|---|---|---|
| 8 bit | solid (197 values) | 124 ms | 29 ms | 2078 us | 103 us | x20.2 (20.0-20.3) |
| 8 bit | ground (4 values) | 106 ms | 29 ms | 1998 us | 136 us | x14.8 (14.1-15.1) |
| 8 bit | ground and 4 absent (8 values) | 115 ms | 27 ms | 2053 us | 101 us | x20.2 (18.9-20.3) |
| 8 bit | grass | 122 ms | 28 ms | 1494 us | 128 us | x11.7 (11.2-11.7) |
| 8 bit | ore | 187 ms | 45 ms | 1241 us | 232 us | x5.3 (5.3-5.4) |
| 8 bit | ore and 7 absent (8 values) | 184 ms | 47 ms | 1767 us | 448 us | x4.0 (3.9-4.1) |
| 8 bit | ore and 79 absent (80 values) | 178 ms | 46 ms | 1759 us | 445 us | x4.1 (3.9-4.2) |
| 8 bit | absent | 216 ms | 49 ms | 750 us | 92 us | x8.1 (7.0-8.3) |
| 8 bit | 8 absent | 225 ms | 57 ms | 1304 us | 546 us | x2.4 (2.3-2.5) |
| 8 bit | 80 absent | 242 ms | 53 ms | 1299 us | 558 us | x2.3 (2.2-2.4) |
| 16 bit | solid (3997 values) | 100 ms | 27 ms | 2104 us | 123 us | x17.1 (13.6-18.5) |
| 16 bit | ground (4 values) | 110 ms | 30 ms | 2288 us | 189 us | x12.1 (11.9-14.4) |
| 16 bit | ground and 4 absent (8 values) | 106 ms | 28 ms | 2214 us | 115 us | x19.8 (19.3-19.9) |
| 16 bit | grass | 138 ms | 34 ms | 2308 us | 157 us | x14.7 (13.8-14.8) |
| 16 bit | ore | 178 ms | 43 ms | 2195 us | 314 us | x7.0 (7.0-7.8) |
| 16 bit | ore and 7 absent (8 values) | 186 ms | 45 ms | 2666 us | 514 us | x5.2 (5.0-5.4) |
| 16 bit | ore and 79 absent (80 values) | 189 ms | 49 ms | 2656 us | 514 us | x5.2 (5.1-5.3) |
| 16 bit | absent | 254 ms | 58 ms | 1587 us | 119 us | x13.0 (12.5-13.4) |
| 16 bit | 8 absent | 258 ms | 59 ms | 2008 us | 618 us | x3.2 (3.2-3.6) |
| 16 bit | 80 absent | 223 ms | 58 ms | 1976 us | 620 us | x3.2 (3.2-3.2) |

"Solid" is everything but air and plants, and "absent" values are nowhere in the terrain. With `--offset=5`, so that the
area starts inside of blocks, factors are up to 27% lower (one ore in 8 bit: x4.8). With uniform blocks that are not
compressed, they stay about the same.

**Where it gains little:** if there are more than 4 values and most columns have none of them, or only deep in the
ground, the function is 2.2 to 5.4 times as fast as the best script. It then looks at most voxels one by one. Up to 4
values are compared with many voxels at once instead. Remembering values that don't match, and comparing more values at
once, were tried for this case. Neither was faster in all of these searches.

The aim was to add the function only if it is at least 5 times as fast as the fastest script. Searches for the ground are 11
to 20 times as fast, so it was added in spite of that case.

**Marked voxels in a box** (`--part=marks`): a loaded terrain of 160 x 160 x 160 voxels with a few marked voxels, as of
lamps or machines, and boxes of 32, 64 and 128 voxels per side, which start at a block or inside of one ("+ 5"). In
"mixed" ground every block has several IDs. In "mostly uniform" ground only the blocks at the surface do. All scripts
first ask `is_area_editable` for the box, because a copy has generated voxels where the terrain is not loaded.

- "Byte loop" copies the box with `VoxelTool.copy` and goes through the bytes.
- "`find`" jumps from match to match in the copy with `PackedByteArray.find`, once through the copy for each ID. "Count,
  find" asks `PackedByteArray.count` first, so it can stop at the last match.
- "`remap_values`, find" turns all searched IDs into one with `VoxelBuffer.remap_values`, and then searches once.
- "Pieces of 16" and "pieces of 32" copy and search cubes of that size one after the other, and skip uniform ones.

As above, all of them only work if the voxels of the terrain have no ID above 255.

Results (2026-12-31, same computer and build, medians of 3 runs with 15 samples each, 3 for the byte loop) for a box of
32 x 32 x 32 voxels with 10 marked ones, which all have the same ID. Other programs used between 13% and 82% of the
processor. "Native" was a function that searches the blocks without copying them and skips uniform ones. It is not in the
fork. "Factor" compares it with the fastest script, here always "`find`", with the lowest and highest run in parentheses:

| Voxels | Ground | Byte loop | `find` | Pieces of 16 | Native | Factor |
|---|---|---|---|---|---|---|
| 8 bit | mixed | 958 us | 17 us | 20 us | 17 us | x1.0 (1.0-1.1) |
| 8 bit | mostly uniform | 963 us | 19 us | 21 us | 6.3 us | x3.0 (2.9-3.0) |
| 16 bit | mixed | 1093 us | 32 us | 34 us | 19 us | x1.6 (1.6-1.7) |
| 16 bit | mostly uniform | 990 us | 43 us | 43 us | 7.1 us | x6.0 (6.0-6.1) |

**The function was not added.** The aim was at least 5 times as fast as the fastest script in all four cases, and only one
reaches it. If the box starts inside of a block, the factors are x0.9, x2.3, x1.2 and x4.3 in the same order. It gained
more in some other searches, up to 34 times with 8 IDs in a larger box of mostly uniform ground, but with 4 IDs in mixed
ground it was slower than the fastest script.

What scripts can do today:

- **One ID:** copy the box and use `find`.
- **Several IDs:** use `remap_values` first. In the box of 32 it takes 26 to 40% less time than `find` with 4 IDs, and 56
  to 65% less with 8.
- **Large boxes:** in a box of 128 that starts at a block, "pieces of 16" takes 41 to 56% less time than `find` with one
  ID. In a box of 64 it often takes longer.

**Light at many points** (`--part=lights`): a loaded terrain of 128 x 128 x 128 voxels with light sources, and random
points, either in 32 x 32 x 32 voxels ("near") or anywhere in the terrain ("spread"). The script has to know which points
are not loaded, because they look like dark ones.

- "Single calls" asks `is_area_editable` and `get_voxel_light` for each point, and `get_voxel_light_color` with colors.
- "One check" asks `is_area_editable` once for the area with all points, then `get_voxel` for each, with a tool whose
  channel is `CHANNEL_DATA5`. That gives sky light in the highest 4 bits and block light in the lowest 4, or 4 bits each
  for sky, red, green and blue with colored light.
- "Copy" copies that channel of the whole area once, and reads the bytes.

Results (2026-12-31, same computer and build, medians of 3 runs with 15 samples each). "Native" was a function that reads
all points with one call and locks each block once. It is not in the fork:

| Light | 500 points | Single calls | One check | Copy | Native | Single calls / native |
|---|---|---|---|---|---|---|
| plain | near | 296 us | 166 us | 55 us | 15 us | x20.2 (19.3-20.4) |
| plain | spread | 316 us | 184 us | 1397 us | 64 us | x4.96 (4.89-5.01) |
| colored | near | 468 us | 167 us | 73 us | 15 us | x31.4 (30.7-31.5) |
| colored | spread | 485 us | 183 us | 3412 us | 64 us | x7.57 (7.57-7.86) |

**The function was not added.** The aim was at least 5 times as fast as single calls in all four cases, and one is just
below. Compared with the fastest script, it was only 2.9 to 4.9 times as fast. Scripts can use "copy" for many points near
each other, and "one check" otherwise, which takes 42 to 64% less time than single calls with 500 points.

### Connected voxels benchmark

`project/tests/connected_voxels_bench.gd` measures `VoxelToolTerrain.find_connected_voxels` with 10,000 connected voxels:
a solid box, one long line through many blocks, beams in stone of another group, and hills with caves. It also measures
callbacks, reading the result, and the same search as a script. It checks the results, but no times. Run it with a
release build, as described in "Blocky meshing benchmark":

```sh
"<godot.exe>" --headless --path project -s res://tests/connected_voxels_bench.gd   # -- --samples=N, --8bit, --largest
```

Measured with Godot 4.7.2 and a Windows release build: median of 31 searches for 10,000 voxels of 16 bits, on the main
thread. Two runs differed by less than 4%. 8 bit gives nearly the same times.

| 10,000 connected voxels | time |
|---|---|
| Solid box | 0.62 ms |
| Hills with caves | 0.60 ms |
| Beams, all around them is stone of another group | 1.0 to 1.1 ms |
| One long line, over many blocks | 4.3 ms (3.5 to 5.7 ms) |
| Solid box, a callback accepts all (9,999 calls) | 3.1 ms |
| Beams, a callback refuses the stone (48,056 calls) | 12.8 to 13.0 ms |
| Solid box, the same search as a script | 9.4 ms |

The goal was less than 5 ms without a callback. Time depends mostly on how many blocks are touched: the line is the worst
case, because it lies in the corner of its blocks, so about 5 blocks are copied for 16 voxels. A callback in GDScript
costs about 0.3 microseconds per call. Positions, distances and IDs as arrays take 0.02 ms, and `get_position` for each
voxel 0.22 ms. The largest search that is possible, 16,777,216 voxels, took 1.35 s and up to 885 MB of memory, of which
the result keeps 308 MB.

### Lift voxels benchmark

`project/tests/lift_voxels_bench.gd` measures how long the main thread needs to find, lift, check and place 10,000
voxels, the longest frame after that, and how long it takes until light and meshes are up to date. The shapes are a solid
box, a line through many blocks, and thin stairs in a box that is almost as large as a buffer can be. It checks the
voxels, but no times. Run it with a release build, as described in "Blocky meshing benchmark":

```sh
"<godot.exe>" --headless --path project -s res://tests/lift_voxels_bench.gd   # -- --samples=N, --light, --shape=box|line|stairs
```

Measured with Godot 4.7.2 and a Windows release build, without light, in two runs: medians of 11 samples each, 5 for the
stairs. "Before" was without the two improvements below, which were made because of these numbers:

| 10,000 voxels | Solid box | Line | Stairs |
|---|---|---|---|
| Blocks with voxels / blocks in the box | 8 / 8 | 609 / 2,016 | 379 / 15,625 |
| `find_connected_voxels` | 0.70 to 0.80 ms | 3.8 to 4.1 ms | 2.0 to 2.2 ms |
| `lift_connected_voxels` | 0.24 to 0.34 ms (before: 0.18 ms) | 4.2 to 4.3 ms | 28 ms (before: 34 ms) |
| Longest frame after it | 0.1 ms | 3.8 to 3.9 ms | 2.1 ms (before: 25 to 26 ms) |
| `place_voxels` | 0.33 to 0.49 ms (before: 0.18 ms) | 2.2 to 2.3 ms (before: 14 ms) | 6.0 to 6.1 ms (before: 135 to 140 ms) |
| Longest frame after it | 0.2 ms | 4.3 to 4.5 ms | 3.1 to 3.4 ms (before: 25 to 26 ms) |

- Only blocks with changed voxels are marked as modified, and only meshes that show them are built again. Before, this was
  done for all blocks in the box.
- Empty parts of a buffer are skipped quickly when it is placed. Small, solid shapes take a bit longer than before.
- Lifting the stairs takes long because the buffer has memory for the whole box, 62 million voxels or 125 MB.
- With light, the calls take as long as without it, and the longest frame with the line is 6 ms. But light is computed in
  the whole box, on other threads: for the line, it takes 0.86 to 0.88 s until all is up to date, before and after the
  improvements. Meshes don't wait that long, so they are built a second time when the light is there.

### Save benchmark

`project/tests/save_bench.gd` edits one voxel in each of 2048 blocks, calls `save_modified_blocks()` and measures the
time of the call and of all frames until its tracker completes, at 60 frames per second, several times. The first save of
the process is reported on its own: it takes longer, probably because its memory was never used before. It checks no times. Run it with a release
build, as described in "Blocky meshing benchmark", in several processes, with nothing else using the processor. Each
takes about 10 s:

```sh
"<godot.exe>" --headless --path project -s res://tests/save_bench.gd -- --saves 5   # prints "Save benchmark finished", exit code 0
```

`--light` turns light on and places light sources, `--lods` uses `VoxelLodTerrain` with smooth voxels, and
`--region-files` saves to region files instead of a database. `--refused` lets the database refuse all blocks first, then
measures the call that saves them again. It prints thousands of errors, so write its output to a file: through a pipe it
can take several times longer. `--loading` lets another terrain load empty blocks all the time, and prints for how long that
pauses while the first one saves.

Windows, MSVC, Ryzen 7 5800X, Godot 4.7.2, headless, SQLite, 8 processes of each kind, alternating (2026-12-31). Another
program was running. Median in ms, with the lowest and highest value in parentheses. There are no instances.

| | Saves | Longest frame, first save | Longest frame, 5 later saves | The call, later saves | Until the tracker completes, later saves |
|---|---|---|---|---|---|
| `VoxelTerrain`, light off | 2048 | 7.3 (6.5-8.1) | 2.8 (2.6-3.2) | 2.7 (2.6-3.2) | 118 (102-134) |
| `VoxelTerrain`, light on | 2048 | 14.4 (13.9-14.9) | 6.2 (5.9-6.6) | 6.1 (5.8-6.5) | 118 (117-136) |
| `VoxelLodTerrain` | 2344 | 8.1 (7.8-8.2) | 3.5 (3.2-3.9) | 3.5 (3.1-3.8) | 169 (151-202) |

The longest frame is always the one with the call, which copies the blocks on the main thread. `VoxelLodTerrain` also
saves 296 blocks of the other LODs, which the edits change too.

With `--loading`, on the same computer (2026-12-31): the call comes 150 ms after the other terrain began to load 74,000
empty blocks, so that the tasks get sorted while saves are waiting. Without urgent saves (see
`util/tasks/threaded_task_runner.*` below), the tracker completed only after all of these had loaded.

| | Processes | Loading pauses, in total | Loading pauses, longest | Until the tracker completes |
|---|---|---|---|---|
| `VoxelTerrain`, 2048 saves | 6 | 131 (123-151) | 17 (11-55) | 152 (136-169) |
| `VoxelLodTerrain`, 2344 saves | 3 | 200 (183-221) | 28 (20-37) | 220 (203-236) |

Times without any load of 1 ms or more count as pauses. In between, a few loads still run.

### Light texture benchmark

`project/tests/light_texture_bench.gd` compares ways to upload voxel light around the camera to a texture, with
synthetic data: whole 3D textures, one 3D texture per column, 2D texture arrays, an atlas, and 3D textures of which
only the changed blocks are written with `RenderingDevice`. It prints the time on the main thread, on the render
thread, while drawing and on the GPU, and the upload size, while standing, flying and editing, then checks that a
shader reads the right light. It needs a renderer (not `--headless`) but not the extension. The results and the
recommendation are in `doc/source/specs/light_texture_upload.md`:

```sh
timeout 280 "<godot.exe>" --path project --disable-vsync --resolution 320x240 \
    -s res://tests/light_texture_bench.gd -- --areas small --format rgba8   # prints LIGHT TEXTURE BENCHMARK OK, exit code 0
```

`--read` compares the cost of reading the textures instead, `--self-test` checks that wrong light is detected. Works
with `--rendering-method`, `--rendering-driver` and `--render-thread separate`.

## CI and artifacts

`.github/workflows/extension_ci.yml` runs on every push to `dev` and `master`, on pull requests into `dev` and
`release/**`, and by hand. It calls `extension_builds.yml`, which builds `editor` and `template_release` for Windows
x86_64, Linux x86_64 and arm64, Android arm64 and x86_64, plus `template_debug` for Android
arm64, with the unit tests compiled in, then runs the tests.

On Android arm64, `voxel.gdextension-release` gives debug exports the `template_debug` library, which has no editor code
(`android.debug.arm64`), and the Android editor the `editor` one (`android.debug.editor.arm64`). Both have the `debug`
feature tag, and Godot picks the entry with the most matching tags. On the other platforms, Android x86_64 included, debug
exports use the `editor` library. This fork does not build libraries for macOS and iOS, so they have no entries.

The `test` job waits for the build matrix but needs only the Linux editor build: it
runs even when another build failed, and fails if the `libvoxel-linux-x86_64-single-editor` artifact is missing.
The `merge` job (the `libvoxel` artifact) needs every build of the run.

Artifacts are kept 30 days: one per platform and target (`libvoxel-<platform>-<arch>-single-<target>`) and `libvoxel`
with all of them. Download them by run id:

```sh
gh run list -R D-W-Software/Godot_Voxel_DW_TC --workflow extension_ci.yml --branch dev
gh run download <run-id> -R D-W-Software/Godot_Voxel_DW_TC -n libvoxel
```

### Addon package

`extension_release.yml` (when a release is published, or by hand on any branch or tag) builds all libraries of one commit
without tests and without a compilation cache, makes the addon, checks it, and tests it in an empty project. On a branch
it is a trial that publishes nothing, and shows the release notes in its summary. For releases, see below. It does not
cancel a CI run of the same branch:

```sh
gh workflow run extension_release.yml -R D-W-Software/Godot_Voxel_DW_TC --ref <branch or tag>
gh run download <run-id> -R D-W-Software/Godot_Voxel_DW_TC -n GodotVoxelExtension
sha256sum -c GodotVoxelExtension.zip.sha256
```

`GodotVoxelExtension.zip` can be unpacked in the root of a project. It contains only `addons/zylann.voxel/`: `bin/`,
`editor/icons/`, `voxel.gdextension` and its `.uid`, `LICENSE.md`, `THIRD_PARTY_LICENSES.txt`, and `VERSION.txt` with the
version (the tag, or "development build"), the commit, the commit of godot-cpp and the oldest Godot version.

- `.github/scripts/package_addon.sh` lists what belongs in it, and refuses it if: a library does not contain the hash of
  the commit, or contains the unit tests; a library is missing, or not named in `voxel.gdextension-release`; an Android
  library is not aligned to 16 KB; a folder in `thirdparty/` is neither listed with its license nor marked as not
  included; `compatibility_minimum` is not the Godot version that godot-cpp was generated for.
- `.github/scripts/test_package_addon.sh` (Linux) checks these errors with small prepared files.
- `.github/scripts/test_addon.sh` unpacks the archive in an empty project and runs `addon_check/addon_check.gd` with the
  debug library, then with the release library: right commit, meshes, and an edit that is saved and read again. It runs
  with the newest stable Godot on Windows and Linux (x86_64, arm64), and with the oldest one on Linux x86_64. It needs
  the path of Godot in `GODOT`: `bash .github/scripts/test_addon.sh GodotVoxelExtension.zip windows.x86_64`.

### Releases

When a release `vX.Y.Z` is published on GitHub, `extension_release.yml` starts by itself. After about the time of a full
build, its page has two more files, `voxel-tools-dw-X.Y.Z.zip` and `voxel-tools-dw-X.Y.Z.zip.sha256`, and below its text
the part of the version from `RELEASE_NOTES.md`. A release with both files is complete, because the checksum comes last.

Before publishing, start a trial on the release branch: it builds and tests the same, and shows the notes.

Nothing is published unless every build, check and test succeeded, the tag still points to the commit that was built, and
`RELEASE_NOTES.md` of the tagged commit has a right part for the version. To correct notes later, change the file on a
branch and start the workflow there with `notes_for`: it builds nothing and only replaces the notes. They are between two
hidden lines, `<!-- release-notes:start -->` and `<!-- release-notes:end -->`, and the rest of the text stays as it is.

```sh
# Do again, or for the first time, what publishing a release does
gh workflow run extension_release.yml -R D-W-Software/Godot_Voxel_DW_TC --ref v1.2.3
# Only the notes of v1.2.3, from RELEASE_NOTES.md of dev
gh workflow run extension_release.yml -R D-W-Software/Godot_Voxel_DW_TC --ref dev -f notes_for=v1.2.3
```

| What happened | What to do |
|---|---|
| No run started | Start it by hand on the tag. It uses the workflow of the tagged commit, so this needs a tag made after the workflow was added. |
| A build, check or test failed, or the upload broke off | "Re-run failed jobs" on the page of the run. Files that are half there are replaced. |
| "points to ..., but the addon was built from ..." | The tag was moved. Start a new run on the tag. |
| "has no part" | The notes are missing in the tagged commit. The files can't be attached by the workflow: attach them by hand from the artifact `GodotVoxelExtension` of the run, under the names above and with a new checksum (it contains the name), and add the notes with `notes_for`. |
| "the markers of the notes are broken" | Edit the text of the release: remove both hidden lines, or restore the missing one. Then "Re-run failed jobs". |
| The run says "complete already" | Nothing was replaced, on purpose: two builds are not the same byte for byte, and people may use the file. To replace it, start by hand on the tag with `-f replace_files=true`. |
| A run was cancelled while it waited | Runs for the same release wait for each other, but GitHub keeps only one waiting. Start it again if the release is not complete. |

A run on a tag does not change notes that are on the page already, so it can't undo a correction.

The repository must not use immutable releases (a setting of GitHub): files can't be added to those after publishing. With
them, the release would have to be a draft first, get its files, and be published last.

Only the jobs `publish` and `notes` can write (`contents: write`). The scripts are in `.github/scripts/`:
`release_plan.sh` decides what a run does, `release_notes.sh` makes the text, `release_files.sh` has the rules for files
that are there already, and `release_page.sh` is the only one that changes a release. `test_release.sh` tests them with a
fake GitHub, in `extension_ci.yml` and at the start of each run. To see the text for a version:
`bash .github/scripts/release_notes.sh show v1.2.3 RELEASE_NOTES.md`.

`linux.yml` and `windows.yml` build a whole Godot with the voxel module, against the newest stable Godot.

The steps that download something run it through `.github/actions/retry.sh`: up to three tries, 15 seconds apart, and
the step still fails if all of them fail (`apt-get` uses its own retries, and the `actions/*` actions have theirs). The
builds of a matrix do not cancel each other when one fails (`fail-fast: false`).

## Merging an upstream release

```sh
git remote add upstream https://github.com/Zylann/godot_voxel   # once
git fetch upstream --tags
git switch -c feat/<issue>-merge-upstream-<tag> origin/dev
git merge <tag>          # or upstream/master
```

Resolve conflicts keeping each fork patch below (drop a patch upstream has taken, and its line here), update
"Upstream base" above, check that the pinned godot-cpp still builds, build and run the tests as above, and open the
pull request into `dev`. Never rebase `dev` or `master`.

## Fork patches

One line per patch: what, why, and whether it should go upstream.

- CI keeps per-platform artifacts 30 days and runs the unit and scene tests with the Linux editor build; the test
  runner takes `--include`/`--exclude`; `thirdparty/godot-cpp` and `doc_data.gen.cpp` ignored
  (`.github/workflows/extension_builds.yml`, `project/tests/runner.gd`, `.gitignore`). `.github/scripts/run_scene_test.sh`
  runs the scene tests with a time limit and fails on script errors. Upstream: no (fork-specific).
- `terrain/fixed_lod/voxel_terrain.cpp`: in the "Cancel missing blocks" loop, a block that was never requested no longer makes the update return early and skip the remaining blocks for that frame (`return` -> `continue`). Bug fix: send upstream.
- `storage/voxel_data.*`, `terrain/variable_lod/voxel_lod_terrain_update_*_streaming.cpp`, `tests/voxel/test_dropped_mesh_tasks.*`: `VoxelLodTerrain` loads all blocks of every LOD inside its bounds, and none outside. Boxes of LOD 1 and higher were clipped to bounds in blocks of LOD 0. With bounds away from the origin, blocks were not loaded: with clipbox streaming their meshes were missing, with octree streaming meshes did not show the saved voxels. With bounds around the origin, octree streaming loaded blocks outside. `view_area` and `unview_area` no longer clip boxes, their callers do, so blocks are unloaded with the box they were loaded with: they leaked when bounds changed around a viewer, in `VoxelTerrain` too. With clipbox streaming, viewers out of range of the bounds no longer keep blocks at their edge loaded. Bug fix: send upstream.
- `terrain/variable_lod/voxel_lod_terrain.*`, `doc/classes/VoxelLodTerrain.xml`, `tests/voxel/test_dropped_mesh_tasks.*`: the LOD count of a `VoxelLodTerrain` can change after its bounds are set and while blocks load. The bounds that were set are kept, and rounded again when the LOD count or the mesh block size changes, so the order of these properties does not matter and bounds shrink again with a lower LOD count. Before, a higher LOD count left bounds that were no multiple of the largest block: with clipbox streaming, meshes were missing and development builds stopped at an assertion. Blocks that are loading are requested again. Before, clipbox streaming counted viewers twice in them, so they were never unloaded, and blocks of a LOD that was removed while they loaded never loaded again. In full load mode, saved blocks are loaded again too, they stayed missing. Blocks whose save is in progress or failed are taken from the saving cache instead, because loading can run before their save, and editing old voxels would then overwrite the new ones. For the same reason `VoxelStreamSQLite` (`streams/sqlite/voxel_stream_sqlite.cpp`, `tests/voxel/test_stream_sqlite.*`) writes its cache to the database before it loads all blocks. Bug fix: send upstream.
  - `terrain/variable_lod/voxel_lod_terrain.cpp`, `terrain/variable_lod/voxel_lod_terrain_update_task.cpp`, `terrain/variable_lod/voxel_lod_terrain_update_data.h`: blocks also follow the bounds and the mesh block size when these change. When bounds grow, meshes at the old edge are updated, in streaming mode once the voxels around them are loaded; they ignored saved and generated voxels outside the old bounds. When bounds shrink while voxels are loading, meshes no longer wait for voxels outside the new bounds, and meshes at the new edge are updated; they looked as if the voxels outside still existed. With octree streaming, blocks outside smaller bounds are unloaded, after their edits are given to the stream; they stayed loaded and visible. With clipbox streaming, changing the mesh block size no longer counts viewers twice in blocks of voxels, which were never unloaded then. Meshes requested before the mesh block size changed are ignored; they were shown with the wrong size until the new ones were ready. Detail textures that finish later than their mesh are not covered. Bug fix: send upstream.
  - `terrain/variable_lod/voxel_lod_terrain_update_octree_streaming.cpp`, `terrain/variable_lod/voxel_lod_terrain_update_data.h`, `terrain/variable_lod/voxel_lod_terrain.cpp`, `doc/classes/VoxelLodTerrain.xml`: octree streaming unloads all voxels that viewers leave behind, after their edits are given to the stream. Voxels of the last LOD were never unloaded. They now have their own box, one octree larger than the area of octrees so they don't load again and again when a viewer moves back and forth, and large enough to keep the parents of the other LODs. Voxels of the other LODs stayed loaded if the viewer jumped away in the frame in which the mesh block size changed, if they were still loading when the viewer left, in a layer of blocks at the edge with mesh blocks of 32 voxels (also if the size changed to 16 later), and if they were loaded again to update the mesh of a parent LOD further away. Without a stream, edits in the last LOD are now lost when their blocks unload, as in the other LODs and with clipbox streaming, also if there is no viewer for one update. To keep them, use a stream (`VoxelStreamMemory` keeps them in memory) or full load mode. Mesh updates of removed blocks of the last LOD are cancelled; they printed an assertion error, for example if a viewer left right after an edit. Bug fix: send upstream.
- `terrain/variable_lod/voxel_lod_terrain*`, `streams/load_block_data_task.cpp`, `tests/voxel/test_voxel_lod_terrain_loading.*`: `VoxelLodTerrain` loads blocks whose loading or generating task was dropped for being too far from viewers. They stayed marked as loading, so the area kept a low level of detail, or stayed empty, until the terrain restarted. With octree streaming they are requested again once a viewer is close enough for the task not to be dropped again. With clipbox streaming only generating after a load was affected: it now gets the cancellation token of the load. Bug fix: send upstream.
  - `terrain/variable_lod/voxel_lod_terrain.cpp`, `terrain/variable_lod/voxel_lod_terrain_update_*_streaming.cpp`, `terrain/variable_lod/voxel_lod_terrain_update_data.h`, `tests/voxel/test_dropped_mesh_tasks.*`: with `threaded_update_enabled`, a block that finishes loading while the update task handles moving viewers gets the right viewer count. Both sides checked what is loading, and changed blocks after releasing the lock. A block could stay loaded without any viewer, or, with clipbox streaming, unload while a second viewer still needed it. `loading_blocks_mutex` now stays locked in between; it is always taken before the locks of `VoxelData`. Octree streaming no longer loads a block again if it arrives while octrees request missing blocks. Test builds have a hook (`LoadingTestHook`) to run one side in the middle of the other. Bug fix: send upstream.
  - `terrain/variable_lod/voxel_lod_terrain.*`, `terrain/variable_lod/voxel_lod_terrain_update_task.*`, `terrain/variable_lod/voxel_lod_terrain_update_data.h`, `tests/voxel/test_dropped_mesh_tasks.*`: with `threaded_update_enabled`, settings can change while the update task still waits in the queue of the thread pool. `wait_for_end_of_task` only waited for a task that was already running. It now runs a queued one itself, and the thread pool skips it later. Before, changing the mesh block size stopped at an assertion, and in full load mode meshes could be missing after the terrain restarted. The default setting is not affected. Bug fix: send upstream.
- `terrain/fixed_lod/voxel_terrain.*`, `terrain/variable_lod/voxel_lod_terrain*`, `engine/priority_dependency.*`, `engine/voxel_engine.h`, `meshers/mesh_block_task.cpp`, `tests/voxel/test_dropped_mesh_tasks.*`: blocks get their mesh even if its task was dropped for being too far from viewers. They stayed without it, or with an old one, until something else updated them. `VoxelTerrain`, and `VoxelLodTerrain` with octree streaming, request the mesh again if the block is still needed. With clipbox streaming, all mesh tasks now have the cancellation token of their block, so distance does not drop them: updates after edits, and updates of a parent LOD that is shown again after its children unload, had none. `VoxelLodTerrain` gives tasks the positions of viewers before each update, like `VoxelTerrain`: tasks were dropped when the first terrain and a viewer were added in the same frame. The drop distance of these mesh tasks, and of all tasks of `VoxelTerrain`, is never less than the distance at which they were requested, so a needed block is not dropped and requested over and over. That happened to corners of the area around viewers with a small view distance, which never loaded. Changing the mesher of a `VoxelLodTerrain` while blocks wait for a mesh requests them again, also if their voxels changed since the first request: they stayed without a mesh, and later edits did not update them. Blocks whose voxels are still loading keep waiting for them, whatever asks for their mesh: with clipbox streaming, a parent LOD can be shown before its voxels are loaded, and updating all meshes, a generated area or the mesher then made its mesh without the saved voxels, which stayed invisible. Detail textures are requested again too. Bug fix: send upstream.
  - `terrain/fixed_lod/voxel_terrain.*`, `tests/voxel/test_dropped_mesh_tasks.*`, `project/tests/bounds_shrink.gd`, CI test job: `VoxelTerrain` updates meshes, collision shapes and light at the edge when its bounds change. When bounds shrank, blocks at the new edge had no side there and kept the light that came from outside. Meshes no longer wait for voxels or light outside smaller bounds: they were never updated again, also after edits. Blocks away from the changed edges are not updated; if meshes show light, one more layer of them is meshed again next to blocks that were lit again. Bug fix: send upstream (light is only in this fork).
  - `terrain/fixed_lod/voxel_terrain.*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `terrain/instancing/voxel_instancer.*`, `terrain/instancing/load_instance_block_task.*`, `terrain/instancing/kept_instance_layer.h`, `project/tests/instance_bounds.gd`, CI test job: instances of a `VoxelTerrain` are the same after its bounds changed as in a new terrain with these bounds. The instancer was only told when a mesh appeared or disappeared, so mesh blocks that the bounds cut or extended (mesh blocks of 32 voxels) kept their old instances, in the air or missing. In mesh blocks right next to the edge, the mesh changes too, and with it a few of the generated instances. Now the instances of each mesh block that is updated because of the bounds are saved if they were modified, and load again with the new mesh. Data blocks with edited instances keep them, also without a stream or if the item is not persistent; only what leaves the bounds without being saved is generated again. In a mesh block that the bounds cut, nothing is generated, loaded or saved outside of them, so saved instances there stay in the stream. Edits and `remove_instances_in_sphere` also apply to blocks that wait to load again. The first bounds are not a change, and blocks without a mesh do not wait. Limits: instances at the edge can disappear for a few frames, their scenes are created again, a scene that a script moved out of the bounds is lost when its mesh block is cut, and a mesh block that has no surface left inside of the bounds forgets which instances were removed if that is not saved. `VoxelLodTerrain` is unchanged. Bug fix: send upstream.
  - `terrain/fixed_lod/voxel_terrain.cpp`, `meshers/mesh_block_task.cpp`, `tests/voxel/test_dropped_mesh_tasks.*`: mesh blocks of 32 voxels appear if the first of their 8 blocks of voxels does not exist, but others do. With `VoxelTerrain`, that is the case if bounds start in the middle of them: they never appeared in debug builds, nor in any build without a generator. With `VoxelLodTerrain` without a generator, it is the case if the stream does not have that block. Bug fix: send upstream.
- `terrain/variable_lod/voxel_lod_terrain.cpp`, `project/tests/lod_reset_after_edit.gd`, CI test job: `VoxelLodTerrain` forgets the edits it did not process yet when it drops its voxels. Setting the stream, generator, format, streaming system, full load mode or LOD count in the same frame as an edit crashed, because the next update looked for the edited blocks. Bug fix: send upstream.
- `terrain/variable_lod/voxel_lod_terrain_update_task.cpp`, `terrain/variable_lod/voxel_lod_terrain_update_clipbox_streaming.cpp`, `project/tests/lod_reset_after_edit.gd`: in full load mode, `VoxelLodTerrain` does not process viewers until all blocks are loaded. With clipbox streaming, an update during loading recorded the viewers' boxes without creating mesh blocks, so nothing was meshed until a viewer moved. With octree streaming, meshes made during loading did not show the saved blocks. Clipbox streaming also updates meshes that become active if their voxels changed while they waited for their siblings to load: such edits stayed invisible, in any mode. Bug fixes: send upstream.
- GDExtension fixes found by the unit tests. Bug fixes: send upstream.
  - `util/godot/core/variant.cpp`: `decode_variant` returns an error if the value can't be decoded, and decodes it once less. Upstream has since fixed the size it returns, and the fork uses that fix.
  - `util/godot/core/variant.cpp`, `streams/voxel_block_serializer.cpp`, `streams/sqlite/voxel_stream_sqlite.cpp`, `tests/voxel/test_block_serializer.*`: metadata that cannot be decoded gives an error, and nothing is read past its end. The voxels and the metadata stored before the error are kept. The SQLite stream reports blocks it cannot decode. Blocks saved in format versions 2 and 3 load again: the metadata size and the end marker were read as metadata, and channel 2 of version 2 was converted instead of the SDF channel (1). `util/io/text_writer.cpp`: writing a character without a staging buffer no longer writes out of bounds, which crashed development builds on blocks with a wrong end marker. Voxel data that ends too early, or a block size too large for the data, also gives an error, before memory is allocated for it.
  - `util/godot/classes/directory.cpp`: `erase_directory_contents_recursive` also erases hidden files (used by the tests only).
- `register_types.cpp`: `--exclude_voxel_tests=a,b` skips tests of `--run_voxel_tests` (module). `tests/util/test_spatial_lock.cpp`, `test_threaded_task_runner.cpp`, `tests/voxel/test_edition_funcs.cpp`, `test_voxel_graph.cpp`: fixed GCC warnings (a ` .` ends drawing lines that ended with a backslash).
- `util/tasks/threaded_task_runner.cpp`, `tests/util/test_threaded_task_runner.*`: a thread that could not check the queue of new tasks, because another thread was using it, tries again after a short time instead of going to sleep. Tasks could stay without a thread, and `wait_for_all_tasks` could wait forever. Bug fix: send upstream.
  - `util/tasks/threaded_task_runner.*`, `util/tasks/task_priority.h`, `constants/voxel_constants.h`, `streams/block_save_tracker.*`, `streams/save_block_data_task.cpp`, `streams/flush_stream_task.cpp`, `terrain/instancing/load_instance_block_task.h`, `doc/classes/VoxelNode.xml`, `doc/classes/VoxelSaveCompletionTracker.xml`, `tests/util/test_threaded_task_runner.*`, `tests/voxel/test_voxel_terrain_saving.*`, `project/tests/save_bench.gd`: the tracker of `save_modified_blocks` completes while a viewer keeps moving and blocks are loading all the time. Loads have a higher priority than saves, and tasks added since the runner last sorted its tasks (every 200 ms) run first, so saves could wait for as long as new blocks were requested. Now tasks with `TaskPriority::BAND3_URGENT_MIN` or more in `band3` are urgent: once they are sorted, tasks added later run after them. Saves a tracker waits for (`BlockSaveTracker::is_awaited`), also those queued before the call, and `FlushStreamTask` are urgent. Loading pauses while they run. It can take 200 ms, until the next sort, before saves that were already waiting become urgent. Other saves, and the order without urgent tasks, are as before. Tasks without a priority have the highest one, so they still come before urgent ones when sorted. Loading instances was the only serial task like that; it now has a priority below urgent tasks and still above other loads. Bug fix: send upstream.
  - `util/thread/*` (and the files above): in the GDExtension build, voxel threads start through a method pointer instead of a method name. Godot looked the name up in `ClassDB` from the new thread while the main thread registered the editor classes, and `ClassDB::register_extension_class` does not take the lock that readers use (seen in 4.4.1 and 4.7.2), so a thread sometimes did not start and the program hung at exit. `wait_for_all_tasks` now reports threads that did not start and does not wait for them (`Thread::has_failed_to_start`). Bug fix: send upstream; the missing lock should be reported to Godot.
  - `util/tasks/threaded_task_runner.cpp`, `tests/util/test_threaded_task_runner.*`: a task that is cancelled while it is postponed ends. It kept the status of its last run, so it was postponed again forever. No task of the library can be both today. Bug fix: send upstream.
  - `util/tasks/threaded_task_runner.*`, `tests/util/test_threaded_task_runner.*`: `wait_for_all_tasks` could return while a task was still running. It looks at the threads one after another, so it missed a task that moved to a thread it had already seen waiting: one that a running task added, or a postponed one. Now all tasks that were added must also have completed, or been cancelled or taken out. The runner counted these already, so running tasks costs nothing more. Tasks added from outside of the runner meanwhile are still not waited for, for example by the GPU task runner. With `VOXEL_TESTS`, a callback lets tests make things happen between two threads. Bug fix: send upstream.
- `storage/voxel_buffer.cpp`, `tests/voxel/test_voxel_buffer.*`: `VoxelBuffer::equals` compares the metadata values of both buffers; it compared each value with itself, so different values at the same positions went unnoticed. `VoxelBuffer::clear`, and so `create`, also clears block metadata, like voxel metadata. A block saved without metadata that was loaded into a used buffer kept the block metadata of the previous block. Scripts must set block metadata after `create`, `clear` or `VoxelFormat.configure_buffer`, because these now clear it (`VoxelTool.copy` is affected too, it configures the destination buffer). Bug fix: send upstream.
- `terrain/fixed_lod/voxel_terrain.*`, `streams/save_block_data_task.*`, `engine/voxel_engine.h`, `streams/region/voxel_stream_region_files.*`, `streams/sqlite/voxel_stream_sqlite.cpp`, `streams/voxel_stream.h`, `terrain/fixed_lod/voxel_terrain_multiplayer_synchronizer.cpp`, `tests/voxel/test_voxel_terrain_saving.*`: a `VoxelTerrain` block being saved stays in memory until its newest version is written, and a failed save (reported by the region and SQLite streams) keeps the block in memory. The next `save_modified_blocks`, or `save_block`, saves it again (`BlockSaveTracker::is_failed`), unless a newer version is waiting to be saved; before, it was only saved after another edit. Blocks waiting to be saved, or that failed, also stay when the terrain restarts with the same stream (`restart_stream`, another generator or format), so the block does not load without its last edit; another stream forgets them. Edits could be lost when a block was saved twice or reloaded before its save was written. With `light_enabled`, a block reloaded before its save is written is copied without its light, which a lighting task may still be writing, and lit again. Edited blocks that unload are saved whenever the stream can run; with `automatic_loading_enabled` off, or on a multiplayer client, they piled up in memory and were never saved. Clients with a `VoxelTerrainMultiplayerSynchronizer` now discard them, because the server owns the blocks; the terrain remembers whether it is a client when the peer is closed (`terrain/fixed_lod/voxel_terrain_multiplayer_synchronizer.*`, `doc/classes/VoxelTerrain.xml`, `project/tests/multiplayer_blocks.gd`). Bug fix: send upstream.
  - `streams/voxel_stream_cache.*`, `streams/sqlite/*`, `doc/classes/VoxelStreamSQLite.xml`, `tests/voxel/test_stream_sqlite.*`, `.github/scripts/run_voxel_tests.sh`: `VoxelStreamSQLite` keeps blocks in its cache until the transaction that writes them is committed, and tries again at the next flush. They were lost when a flush failed, and an error of one block also skipped the next one. Saving without a database path reports an error for each block. Saving only the voxels of a block no longer erases its saved instances. Blocks that cannot be written before the path changes are dropped with an error instead of going to the new database. Bug fix: send upstream.
  - `streams/voxel_stream.*`, `streams/save_block_data_task.*`, `streams/block_save_tracker.*`, `streams/flush_stream_task.*`, `engine/streaming_dependency.h`, `engine/voxel_engine.cpp`, `streams/region/*`, `streams/sqlite/voxel_stream_sqlite.*`, `util/tasks/async_dependency_tracker.*`, `terrain/voxel_node.cpp`, `streams/voxel_save_completion_tracker.*`, `terrain/instancing/*`, `terrain/*/voxel*_terrain.*`, `terrain/variable_lod/voxel_lod_terrain_update_*`, `generators/generate_block_task.cpp`, `generators/multipass/generate_block_multipass_cb_task.cpp`, their class references, `tests/voxel/test_voxel_terrain_saving.*`, `project/tests/failed_saves.gd`, `project/tests/save_unloaded_instances.gd`, `project/tests/save_then_kill.gd`, `project/tests/save_bench.gd`, CI test job: `VoxelStream::flush` returns if it worked. Scripts get the result from `VoxelStream.try_flush`, and `VoxelSaveCompletionTracker.has_failed` tells if a tracked save or its flush failed, or if any other block of the terrain is still not saved because its last save failed (`VoxelStream.flush` still returns nothing in scripts, so script streams that have such a method compile). `VoxelInstancer` keeps instances in memory until their newest version is saved, also those saved while their block stays loaded, and forgets them, like voxels, when the stream changes. They were lost when their save failed, and unsaved ones went to the new stream. `VoxelLodTerrain` keeps voxels in the same way; any older confirmation removed them. It also keeps them when it restarts with the same stream (`restart_stream`, another generator, format or streaming system, full load mode turned on or off; `tests/voxel/test_dropped_mesh_tasks.*`), so blocks do not load without edits whose save is in progress or failed; another stream forgets them. An update task still in the queue when the stream, generator or LOD count changes does nothing: it saved blocks to the previous stream, and requested blocks that never arrived. `BlockSaveTracker` knows the pending and failed saves of a terrain: an older save no longer overwrites a newer one, for voxels and instances of both terrains, also when the terrain restarts meanwhile. Output of a generator (`save_generator_output`) no longer overwrites an edit (the saving task first looks if the stream has the block), and is not reported as a failure. The tracker of `save_modified_blocks` waits for all pending saves of the terrain and its instancer, also those of blocks that unloaded before the call, then for one flush of the stream, also if nothing was modified: `BlockSaveTracker::add_group` remembers which saves it waits for, and the last of them flushes in the same task. `FlushStreamTask` flushes if there is none. Before, only blocks modified at the time of the call were tracked, and without any, nothing was flushed, so a complete tracker did not mean that everything was in the files. A tracked block without voxels no longer aborts the tracker. `VoxelStreamSQLite::flush` does nothing if its cache is empty, so it doesn't fail or create a database for nothing. The next `save_modified_blocks` of a `VoxelLodTerrain` saves voxels again that the stream refused, of all LODs, also if their block unloaded (`save_refused_blocks_again`), unless a newer version was requested since; before, only another edit did that, and `has_failed` stayed `true`. Bug fix: send upstream.
  - `streams/sqlite/*`, `streams/voxel_stream.*`, `streams/load_all_blocks_data_task.cpp`, `doc/classes/VoxelLodTerrain.xml`, `tests/voxel/test_stream_sqlite.*`, `tests/voxel/sqlite_file_simulator.h`, `tests/voxel/test_voxel_terrain_saving.*`: a full load of a `VoxelStreamSQLite` uses the blocks that are still in its cache instead of flushing them first, so they are not missing or older if the database is locked. If the database can't be read, `FullLoadingResult::result` is `RESULT_ERROR`, the load does not count as complete, and the terrain can't be edited, instead of generating blocks that were saved. An error when opening a database is no longer taken for a new database, which added a second row of metadata, after which nobody could open it. Damaged instances no longer drop the voxels of their block. Bug fix: send upstream.
  - `streams/region/*`, `util/godot/file_utils.*`, `util/godot/classes/file_access.h`, `doc/classes/VoxelStream.xml`, `doc/classes/VoxelStreamRegionFiles.xml`, `doc/classes/VoxelSaveCompletionTracker.xml`, `doc/source/streams.md`, `tests/voxel/test_region_file.*`, `tests/voxel/file_write_blocker.*`, `common.py`, `tests/voxel/test_voxel_terrain_saving.*`, `.github/scripts/run_voxel_tests.sh`: `VoxelStreamRegionFiles` tells when a block or header could not be written, for example because the disk is full. Each block is flushed when it is saved, then the error of the file and its length are checked. A block that failed counts as missing in the file until it is saved again, and moving sectors continues where it stopped. A region that can't be written stays open. A region file or metadata file that exists but can't be opened is never replaced with a new one, and if it can't be read, loading its blocks fails instead of generating them. Files that end too early no longer crash. The stream closes the region that was opened first when there are too many; it closed the newest one. The format of the files does not change. Bug fix: send upstream.
  - `streams/load_block_data_task.*`, `terrain/unreadable_blocks.*`, `terrain/fixed_lod/voxel_terrain.*`, `terrain/variable_lod/voxel_lod_terrain.*`, `terrain/variable_lod/voxel_lod_terrain_update_*`, `engine/voxel_engine.h`, `streams/voxel_stream_script.cpp`, `common.py`, the class references of both terrains, `VoxelStream` and `VoxelStreamScript`, `doc/source/streams.md`, `tests/voxel/test_unreadable_blocks.*`, `project/tests/unreadable_blocks.gd`, `.github/scripts/run_voxel_tests.sh`, CI test job: a block that the stream fails to read stays unloaded, and is read again after 0.5 s, then after a longer time following each failure, up to 5 s, as long as viewers need it. It was loaded as an empty block, which could be edited and saved over the real one. `get_statistics` of both terrains has the number of these blocks (`unreadable_blocks`), and one error tells about all new ones, at most every 5 s. In a `VoxelTerrain`, the light of blocks below does not wait for them. A `VoxelStreamScript` without `_load_voxel_block` finds no block, instead of failing. Saved instances are used if reading the instances worked, not if reading the voxels did. Bug fix: send upstream.
  - `streams/region/voxel_stream_region_files.cpp`, `doc/classes/VoxelStreamRegionFiles.xml`, `tests/voxel/test_region_file.*`, `.github/scripts/run_voxel_tests.sh`: `VoxelStreamRegionFiles.convert_files` leaves out blocks that it can't read, instead of saving them as empty blocks, and prints an error with the numbers of blocks that could not be read or saved. It also keeps the depths of the channels; they were not set, so no block could be converted. Bug fix: send upstream.
  - `streams/region/*`, `doc/classes/VoxelStreamRegionFiles.xml`, `doc/source/specs/region_format_v3.md`, `tests/voxel/test_region_file.*`, `.github/scripts/run_voxel_tests.sh`: `VoxelStreamRegionFiles.convert_files` can make blocks smaller; the new files had no blocks. Larger blocks are right at negative positions, and voxel metadata is kept when the size of blocks changes. Settings that region files can't store are refused with an error before anything is renamed or written, in `convert_files`, in the properties (`region_size_po2` 1 to 7, `block_size_po2` 1 to 6, `sector_size` 256 to 65535) and, because the depths of channels are not known earlier, when the first block of a new directory is saved (`RegionFormat::get_max_sectors_per_block`). They crashed, or wrote files that could not be read. A directory with unsupported settings from an older version gets no new region files. A block that takes more than 255 sectors because of its metadata is refused instead of crashing, and so is a block that would make a file larger than 4 GB, which was written over other blocks (`RegionFile::has_room_for_block`). If converting can't start, the directory keeps or gets back its name and the stream can still be used. Directories that end with `/` can be converted. The format of the files does not change. Bug fix: send upstream.
  - `streams/sqlite/copy_database_task.*`, `streams/sqlite/database_copy.*`, `streams/sqlite/connection.*`, `streams/sqlite/voxel_stream_sqlite.*`, `util/io/file_functions.*`, `engine/voxel_engine.cpp`, `common.py`, `doc/classes/VoxelStreamSQLite.xml`, `doc/classes/VoxelSaveCompletionTracker.xml`, `doc/source/streams.md`, `tests/voxel/test_sqlite_database_copy.*`, `tests/voxel/sqlite_file_simulator.h`, `tests/voxel/file_write_blocker.*`, `.github/scripts/run_voxel_tests.sh`: `VoxelStreamSQLite.copy_database` writes a consistent copy of the database into another file while the terrain keeps running, for example as a backup, and returns a `VoxelSaveCompletionTracker`. An urgent I/O task flushes the cache, copies all pages in one step with the backup functions of SQLite into a temporary file, then replaces the target in one step, so an earlier copy stays as it is if anything fails. It refuses the database itself as target, however the path is written, and a target beside which SQLite left files of an earlier copy, because it would apply them to the new one. Nothing is copied if the cache can't be flushed, or if the path of the stream changed meanwhile. `VoxelSaveCompletionTracker` moved from `terrain/` to `streams/`. Upstream: maybe.
- `storage/funcs.cpp`, `tests/voxel/test_storage_funcs.*`, `tests/voxel/test_voxel_buffer.*`: `get_3d_array_transform_origin` gives the right origin when a basis moves all three axes (X to Y to Z to X). It looked at the wrong axis, so `transform_3d_array_zxy` could write outside of the destination. Bug fix: send upstream.
- `storage/voxel_buffer.cpp`, `tests/voxel/test_voxel_buffer.*`: turning and mirroring voxel buffers which are not cubes gives them the right size, voxels and metadata positions. Bug fix: send upstream.
- `terrain/instancing/voxel_instancer.*`, `terrain/instancing/voxel_instancer_rigidbody.cpp`, `doc/classes/VoxelInstanceLibraryMultiMeshItem.xml`, `project/tests/instance_removal_callbacks.gd`, CI test job: `VoxelInstancer` runs the removal behaviors of items (callback or scene) when an operation has removed all its instances. They ran in the middle of it, so a callback that removed more instances, edited the terrain, unloaded blocks or removed the item gave wrong or repeated removals, or a crash. A removal scene that is missing no longer crashes release builds. Bug fix: send upstream.
  - `terrain/instancing/voxel_instancer.*`, `terrain/instancing/voxel_instance_generator.cpp`, `streams/instance_data.*`, `tests/voxel/test_voxel_instancer.*`, `project/tests/instance_removal_saves.gd`, CI test job: instances removed through their body or scene are saved in the data block that has them. The block was found from the position alone, so the wrong one was saved at LOD 1 and above, or for an instance outside of the block that spawned it (`VoxelInstanceGenerator.offset_along_normal`), and the instance came back. Removal callbacks get the right position at each LOD and with mesh blocks of 32 voxels. With mesh blocks of 32 voxels, `VoxelInstanceGenerator` skips instances in the parts of a block that are loaded from a save by their final position, the one they are saved with. It used the position on the ground, so instances moved across the middle of the block by `offset_along_normal` or by snapping to the generator were twice there, or missing, after loading. In a block of which only a part was saved, this changes the instances of the other parts: they are now the same as before anything was edited. Saved instances that are outside of their block keep their position, up to 8 times the size of the block; it wrapped around to the other side (the format has no negative positions, so these move to the side of the block). Files have the same format: older saves load as they are, without the removals that were never saved. Bug fix: send upstream.
  - `terrain/instancing/voxel_instancer.*`, `terrain/instancing/voxel_instance_component.h`, `terrain/instancing/load_instance_block_task.cpp`, `streams/voxel_stream_memory.cpp`, `tests/voxel/test_voxel_instancer.*`, `project/tests/instance_regeneration.gd`, CI test job: when the instances of an item are generated again because its generator or the up mode changes, blocks that were edited keep their instances, also those edited since they were loaded (for persistent items). Edits that were loaded from a save count for every item, also for items that are not persistent. Blocks that are created for an item at that moment (it was added, its LOD or the library changed) load its saved instances and generate the rest, see the entry with `instance_item_changes.gd`. With mesh blocks of 32 voxels, only the edited parts are kept; edited parts were mixed up before, so removed instances came back. Existing scenes are used again instead of staying at their old place. An item added at runtime is also generated in blocks whose edits were loaded from a save; it was missing there. With mesh blocks of 32 voxels, a scene that a script moves to another part of its block is no longer lost or loaded twice when one of the two parts was edited, and no longer comes back when `remove_instances_in_sphere` or an edit of the terrain removes it there. When the stream of the terrain changes, edits and moved scenes of the previous stream do not get into the new one. `VoxelStreamMemory` gives back the instances it saved. Results of loading tasks are added to their queue under its lock. Files have the same format. Bug fix: send upstream.
  - `terrain/instancing/voxel_instancer.*`, `terrain/instancing/*_task.*`, `streams/instance_data.h`, `streams/save_block_data_task.*`, `util/godot/classes/multimesh.*`, `doc/classes/VoxelNode.xml`, `doc/classes/VoxelSaveCompletionTracker.xml`, `tests/voxel/test_voxel_instancer.*`, `project/tests/instance_area_removal.gd`, CI test job: `VoxelInstancer` works without a renderer (`--headless`, for example a dedicated server). Godot does not store the transforms of multimeshes there, and the instancer read them back from it. So when a block with persistent multimesh items was edited and saved, all their instances were saved at the origin of their block. `remove_instances_in_sphere`, edits of the terrain, removal callbacks and items with a `collision_distance` used the wrong positions too. The instancer now keeps its own copy of the transforms, only without a renderer (48 bytes per instance); with one, nothing is copied. Also, with and without a renderer: scenes are removed when an edit takes away their ground in every mesh block, not only in the first one at the origin of the terrain (this includes scenes that a script placed in the air, if they are inside the box of the edit; for terrains without SDF, see below); an edit near a block of a scene item that has no scenes prints no error; and with mesh blocks of 32 voxels, an edit saves the instances of the whole mesh block. Only the parts it touched were saved, and because the mesh changed, the instances of the other parts were at other places after loading. So one edit now freezes the instances of all persistent items in the whole mesh block, at each LOD where it is loaded: if the generator of an item changes in a later version of a project, these blocks keep the old instances (items added to the library later are still generated). When a generator changes at runtime, items that are not persistent keep their instances in all of such a mesh block too, if its edits were loaded from a save. Mesh blocks next to an edit that it does not touch are not marked, although their mesh can change at the border. The exceptions are those where it removed instances that were on a large model (see the entry about terrains without SDF). Blocks whose instances are still loading are no longer saved, because they looked as if they had none, so an edit there overwrote the saved ones: `save_modified_blocks` leaves them for the next save or until they unload, and completes without them. If only some items of a block are loading, the others are saved, and the saved instances of the loading ones are kept (from the cache of unfinished saves, or read from the stream by the saving task). When their instances are there, the ones that lost their ground in the meantime are removed, also if the block unloads first and loads again later. This is not remembered if the terrain or the stream goes away first; then saved instances are all there again after loading, even over removed ground. If a block unloads and loads again before the first load is done, late results of the first load are ignored, also when the second one was faster; they could bring back removed instances. Who is affected: worlds that were edited and saved by a process without a renderer. Blocks saved that way keep the wrong positions, this patch does not repair them. The format of the files does not change. Bug fix: send upstream.
  - `terrain/instancing/voxel_instancer.*`, `doc/classes/VoxelInstanceLibraryItem.xml`, `project/tests/instance_area_removal.gd`: an edit no longer overwrites saved instances where none are loaded. An edit marks the instance blocks it touches as modified at every LOD that has items, also where voxels are loaded but no mesh block is (viewers that do not require visuals, which is enough with `VoxelTerrain` even if they require collisions, as on a dedicated server; an edit between loading the voxels and the first mesh; or `VoxelLodTerrain.full_load_mode_enabled`). These blocks were saved without instances, so the saved ones were lost and generated again. They are not saved anymore, and their instances stay as they are, even over removed ground. If only some items of a block are there, the saved instances of the others are kept too. Blocks whose instances were all removed are still saved as empty. Bug fix: send upstream.
  - `terrain/instancing/voxel_instancer.*`, `terrain/instancing/voxel_instance_library.cpp`, `terrain/instancing/load_instance_block_task.*`, `streams/instance_data.*`, `streams/save_block_data_task.*`, `doc/classes/VoxelInstanceLibraryItem.xml`, `tests/voxel/test_voxel_instancer.*`, `project/tests/instance_item_changes.gd`, CI test job: saved instances of an item are not lost when it is added to the library or its LOD changes while blocks are loaded. Such an item was generated in all these blocks without looking into the stream, or not shown without a generator, and the next save of a block replaced its saved instances. Now they load in the background like those of new blocks, so they appear some frames later and not at once. Blocks that are still loading when the generator or the up mode changes start loading again, with the surface they had, so this also works where the terrain has no mesh to show and only collisions. Saving a block also keeps what the stream has for every item that is not loaded there: items that are at another LOD now or not in the library were dropped before. Only items of the library that are not persistent (anymore) at this LOD are still dropped. For that, each save of an instance block first reads it from the stream. If that fails, the save fails, and nothing is overwritten. When the LOD of an item changes, its unsaved edits are saved first; they were lost. An item that replaces another one in the library no longer uses its generator in blocks that load later, and neither does one that is added after `VoxelInstanceLibrary.clear`. Rotation and scale of saved instances are rounded in a way that loading and saving again does not change them; before, instances turned by about a degree each time. Files have the same format. Known limits: edits of the terrain do not change saved instances of items that are not there, so these can be over removed ground. What happens when saved instances are damaged or can not be read is in the next entry. Adding an item or changing its LOD starts one loading task per mesh block. Bug fix: send upstream.
  - `terrain/instancing/voxel_instancer.*`, `terrain/instancing/load_instance_block_task.cpp`, `terrain/instancing/instancer_task_output_queue.h`, `streams/voxel_stream.h`, `streams/instance_data.*`, `streams/compressed_data.cpp`, `streams/save_block_data_task.cpp`, `streams/sqlite/*`, `doc/classes/VoxelNode.xml`, `doc/classes/VoxelSaveCompletionTracker.xml`, `tests/voxel/test_voxel_instancer.*`, `tests/voxel/test_stream_sqlite.*`, `.github/scripts/run_voxel_tests.sh`, `project/tests/instance_read_errors.gd`, CI test job: saved instances are not lost when the stream can not read them for some time, for example because another program locks the database. Such a block counted as never saved, so its instances were generated, and the next save replaced the saved ones. Now its items stay in the loading state, which is never saved, and an error is printed for each block (again if it unloads and loads again; the stream prints its own errors at each attempt). While there are such blocks, one of them is tried again after 0.5 s, then less and less often, up to every 30 s; when it works, all others load. Edits of the terrain and `remove_instances_in_sphere` take effect when the instances are there, also if the block unloads first. For `remove_instances_in_sphere`, this is now the case in every block that is loading: the sphere was forgotten there, and the instances appeared later. Up to 1024 spheres are remembered per block; more are ignored there, with a warning (printed once). If only some items of a block are not known, the others are loaded and can be edited. Instances that could not be saved are saved again by the next `save_modified_blocks`, also if their block unloaded; before, only another edit did that. If the data of a block is certainly damaged (`InstancesQueryData::is_damaged`), waiting does not help: an error is printed, and the block is like one that was never saved, so it can be saved again. Before, each save of it failed. Decoding instances checks the size of the data before it reads it, so that damaged data can not cause reads outside of it. Decompressing (also voxels) checks that the size can be read, and refuses sizes that the data can't produce: more than 255 times its size with LZ4, 32768 times with ZSTD. Other damage is only found if it makes decoding fail: there is no checksum, so wrong positions or IDs are not noticed. A block with more than 255 items, or more than 65535 instances of an item, fails to save with an error, and the saved one stays. The counts wrapped around, and the block could not be read anymore. After an error, `VoxelStreamSQLite` also failed to read the next block with the same connection. When the database is locked, it no longer waits for each instance block of a query, only for the first one. Known limits: edits around instances that can not be read are only in memory. They are lost if the game quits or the stream changes before reading works (the saved instances stay), and `VoxelSaveCompletionTracker.has_failed` does not tell about them. Generated instances and items that are not persistent are not shown either in such a block. So if the database can not be opened at all, for example because its folder is missing, no instances appear, while generated ones did before. Data with an unknown version, compression or format can come from a newer version of the module, so it is not replaced: these instances are never shown, and edits there are not saved. Only `VoxelStreamSQLite` tells if data is damaged. Bug fix: send upstream.
  - `terrain/instancing/instance_ground_finder.*`, `terrain/instancing/voxel_instancer.*`, `meshers/blocky/blocky_model_bounds.*`, `meshers/blocky/blocky_baked_library.h`, `meshers/blocky/voxel_blocky_library_base.cpp`, `doc/classes/VoxelInstancer.xml`, `tests/voxel/test_voxel_instancer.*`, `project/tests/instance_area_removal.gd`: in terrains without SDF, an edit removes only the instances that lost their ground. It looked like air everywhere, so every multimesh instance in the box of the edit was removed, and scenes never were. With `VoxelMesherBlocky` and `VoxelMesherCubes`, an instance now has ground if a voxel that is not empty touches the position on the surface where it was placed (the class reference of `VoxelInstancer` has the details). Voxels are read in chunks, once per edit, and what is not loaded counts as ground. Instances up to one voxel away from the edit are checked too, because those on top of a removed voxel are not in its box. If the library has models larger than their voxel, this distance is that of the largest one within the limit below, blocks that far from the edit are checked too, and the bounds of these models are ground. The bounds of all models together are computed when the library is baked; before that, all instances stay. They are limited to 128 voxels, counting one more along each axis. Models that do not fit in are too large to look for them around each instance, so instances near a voxel with such a model are kept, with a warning. They are also kept if voxels within the reach of such a model are not loaded, or if that reach covers more than 512 chunks of 16x16x16 voxels (inside the bounds of the terrain). Known limit: on terrains that do not store generated voxels (the default of `VoxelLodTerrain`), looking for models that are too large runs the generator on the main thread for each chunk in range, once per edit. With large models, instances can also be removed in mesh blocks next to the edit. All data blocks of these are then saved (8 with mesh blocks of 32 voxels), and their instances are not generated again. Other meshers without SDF keep all instances. Nothing changes with SDF. Bug fix: send upstream.
- `engine/voxel_engine_gd.cpp`: the `voxel/threads/*` project settings are read with `get_setting_with_override`, so feature-tag overrides such as `.mobile` apply. Bug fix: send upstream.
- `engine/voxel_engine_gd.cpp`, `doc/classes/VoxelEngine.xml`: `VoxelEngine.get_main_thread_time_budget_usec` / `set_main_thread_time_budget_usec` are bound and documented, so scripts can change the main-thread time budget at runtime. Send upstream.
- Mesh block connectivity (cave culling data): the blocky mesher flood fills each block's open voxels (anything but a full opaque cube) and stores which of its six faces see each other as a 15-bit mask, `VoxelMesher::Output::connectivity_mask`, kept on `VoxelMeshBlockVT` by `VoxelTerrain` at each remesh (`meshers/blocky/blocky_connectivity.*`, `voxel_mesher_blocky.cpp`, `voxel_mesher.h`, per-model opacity baked in `blocky_baked_library.h` / `voxel_blocky_library_base.cpp`, `voxel_terrain.cpp`, `voxel_mesh_block_vt.h`, `tests/voxel/test_blocky_connectivity.*`). Buffers taller than 32 voxels without padding (`build_mesh` accepts them) get the "all faces connected" mask, without an error. Why: hiding blocks the camera cannot see through open space. Upstream: maybe, together with the hiding step (it is only useful with it).
- Block light and sky light (`storage/voxel_light.*`, `terrain/fixed_lod/voxel_terrain.*`, `meshers/blocky/voxel_blocky_model*`, `meshers/blocky/blocky_baked_library.h`, `doc/classes/VoxelTerrain.xml`, `doc/classes/VoxelBlockyModel.xml`, `tests/voxel/test_voxel_light.*`): `VoxelBlockyModel.light_emission` / `light_opacity` (0-15; `VoxelBlockyModelEmpty` defaults to opacity 0) and `VoxelTerrain.light_enabled` (off by default; nothing runs when off). Light lives in `CHANNEL_DATA5` (sky light high 4 bits, block light low 4 bits) and is computed with breadth-first removal/addition queues on voxel threads, after a block loads (its meshing waits for it) and after edits (`post_edit_area`, so `VoxelTool` edits), relighting only what can change and remeshing the blocks whose light changed. Unloaded space above loaded blocks counts as open sky, unless the generator gives surface heights (`VoxelGenerator::get_surface_heights`) and the voxel is below them: scripts with `_get_surface_heights`, and `VoxelGeneratorFlat` and the generators based on `VoxelGeneratorHeightmap` when they generate `CHANNEL_TYPE` (`generators/voxel_generator*`, `generators/simple/*`, `tests/voxel/test_surface_heights.*`). Its `step` gives heights at lower levels of detail, one per voxel column, never lower than the voxels generated there; scripts are then asked for one column at a time, so they need no change. `VoxelTerrain.light_surface_heights_enabled` (on by default, scene test `project/tests/light_surface_heights.gd`) turns the use of surface heights in lighting off, for terrains lower than what the generator makes; a lighting task asks for the heights of each block column once. Lighting runs in parallel tasks (up to half the voxel threads) over regions of 8x8 block columns whose footprints (2 blocks of padding) never overlap, so two tasks never write the same light; nearest blocks and edits first, at most 64 blocks a task, top down (a block waits for the block above while that one is loading or unlit; blocks not lit yet count as missing, not as dark). A task works on copies of the blocks it touches, taking each block's lock only to copy it and to write back a changed block, so voxel reads, meshing and viewer box changes never wait for light to spread. `block_light_changed` is emitted time-sliced (only if connected); `get_statistics()` has `light_*` keys and `meshed_blocks`. Why: with one task holding a write lock over its whole area, view 320 meshed 69 blocks in 2 s instead of 6000 and viewer box changes stalled up to 226 ms (see Terrain benchmark). **Light is recomputed, not saved:** `VoxelTerrain` saves blocks without the light channel and lights loaded blocks like generated ones, so saves stay small and light rules can change without migrating worlds. **Colored light** (`VoxelTerrain.colored_light_enabled`, off by default; `VoxelBlockyModel.light_color`): the channel then has 16 bits per voxel (4 each for sky, red, green, blue); the depth of the channel tells the format, and blocks of both formats can be side by side after switching, so read light with `light::get_levels` or `light::unpack`, and copy the channel with `light::copy_light_from`. The three colors spread in one pass (measured on 448 generated blocks of 16x16x16 with colored lamps: 0.66 ms a block, three passes 1.02 ms, light without color 0.39 ms); uncolored light keeps its own 8-bit code path. Saved and sent blocks always get the default 8-bit light channel, because region files refuse blocks of another format. Blocks reloaded before their save is written are copied without light (`may_light_be_written`), as a lighting task may still change its values and depth. Pasting skips the light channel on a terrain that computes light, and between buffers of different light formats (`has_different_light_formats`). Meshes get the colors if `VoxelMesherBlocky.colored_light_enabled` is on too, otherwise the strongest one; the terrain warns once if only one of the two is on. Why: caves lit by the world itself instead of a box around the player (`docs/voxel_engine_audit.md`). Upstream: maybe, as an optional feature; `VoxelLodTerrain` is not covered.
- Light fixes (2026-12-21; `terrain/fixed_lod/voxel_terrain*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `storage/voxel_light.*`, `meshers/blocky/blocky_baked_library.h`, `meshers/blocky/voxel_blocky_library_base.cpp`, `doc/classes/VoxelTerrain.xml`, `project/tests/light_updates.gd`): baking the library or replacing the mesher lights everything again if emission or opacity changed (`BakedLibrary::bake_id`); with `light_enabled`, an edit is meshed when its light is done, or after 100 ms (it used to be meshed at once too, showing dark faces for a moment); `VoxelTerrainMultiplayerSynchronizer` neither sends nor overwrites light, and copies blocks under a lock (lighting tasks may be writing them); cancelled lighting tasks keep their area reserved until they end; the oldest edits are lit first, and those that wait for running tasks keep their area free, so less important regions around them do not start before them; blocks next in line that edits passed 4 times go before edits once, so blocks beside an area edited all the time are lit too; each region without edits belongs to the viewer closest to its center, and for each viewer, the nearest of its regions that has blocks ready to be lit also keeps its area free while it waits for running tasks without edits, so it does not wait until the regions around it are all lit; distances to viewers are horizontal, as regions are whole columns of blocks; blocks whose light was removed and came back the same are neither written, reported nor meshed again (`LightGrid::write_back` compares), voxel metadata edits (`post_edit_area` with `update_mesh` false) start no lighting, and if the mesher does not read the light channel only meshes that were waiting for light are updated after it; `VoxelTerrain.occlusion_culling_keep_shadows` (on by default) keeps hidden blocks as shadow casters, so sunlight does not leak (benchmark at view 192, culling on, without -> with: surface 516 -> 664 draw calls, cave 585 -> 841). Upstream: with the light channel and occlusion culling.
- Order of transparent faces (`meshers/blocky/blocky_face_sorter.*`, `tests/voxel/test_blocky_face_sorter.*`): `FaceSorter` orders the faces of a transparent surface from far to near for a camera position, and reports the axis-aligned planes at which the order can change (nothing to sort if all faces are in one plane). It orders by the Manhattan distance between voxels, then compares the bounds of faces inside the same voxel, which is right where distances to the centers of faces are not; its header explains why, and the limits. Nothing uses it yet: `VoxelTerrain` does not sort faces. Upstream: could be sent once terrains use it.
- `terrain/fixed_lod/voxel_terrain_multiplayer_synchronizer.*`, `terrain/fixed_lod/voxel_terrain.cpp`, `project/tests/multiplayer_blocks.gd`, CI test job: `VoxelTerrainMultiplayerSynchronizer` queues the positions of the blocks to send and serializes them when it sends them, skipping blocks the peer no longer needs. They were serialized when queued, while edits are sent at once: an edit in between reached the client before the block, was ignored, and the client kept the old voxels. `VoxelTerrain::get_viewers_in_area` skips viewers removed since the terrain last processed: `send_area` and `get_viewer_network_peer_ids_in_area` looked them up and crashed. The latter also returns an empty array without an error when no viewer is in the area. Bug fixes: send upstream.
- `engine/voxel_engine.*`: the GPU task runner (and its local `RenderingDevice`) starts when the first GPU task is pushed, no longer when the first terrain is processed. Why: creating that device on its thread while the main thread rendered deadlocked both (Windows, Vulkan: the terrain benchmark froze in its second frame at view 96-192, every run); projects without GPU features never create it now. GPU users can still hit it on their first GPU task (not seen in the windowed `test_normalmap_render_gpu`). Upstream: yes, as a bug report (root cause may be in Godot's local device creation).
- Smooth light in the blocky mesher (`meshers/blocky/voxel_mesher_blocky.*`, `doc/classes/VoxelMesherBlocky.xml`, `tests/voxel/test_voxel_light.*`): `VoxelMesherBlocky.light_enabled` (off by default; nothing changes when off) reads the light channel and writes it per vertex to `CUSTOM0` (RG float: R = sky light, G = block light, 0-1), smoothed like ambient occlusion (each face corner averages the 4 voxels in front of it, skipping voxels of light opacity 15); `COLOR` stays model colour times AO. Needs `VoxelTerrain.light_enabled` for the light to be computed. With `colored_light_enabled` (off by default; `meshers/blocky/blocky_light.h`, `tests/voxel/test_blocky_light.*`, "colored" in `project/tests/light_updates.gd`), `CUSTOM0` is RGBA8_UNORM instead (R = sky light, GBA = red, green and blue block light), 4 bytes per vertex instead of 8, with each color smoothed separately. The option decides the layout, not the depth of the light channel, because shaders must know it and buffers of both depths occur while a terrain switches. Before Godot 4.8 the Compatibility renderer passes on only the first component of 8-bit custom attributes, so only sky light arrives there. Why: block shaders can read light from the mesh, without a separate light texture. Upstream: maybe, with the light channel.
- Block data for shaders in the blocky mesher (`meshers/blocky/blocky_shader_data.h`, `voxel_mesher_blocky.*`, `blocky_lod_skirts.h`, `blocky_connected_textures.cpp`, `voxel_blocky_model*`, `blocky_baked_library.h`, `doc/classes/VoxelMesherBlocky.xml`, `doc/classes/VoxelBlockyModel.xml`, `tests/voxel/test_blocky_shader_data.*`): `VoxelMesherBlocky.shader_data_enabled` (off by default; nothing changes when off) writes `VoxelBlockyModel.shader_data` (0-65535, chosen by the project), ambient occlusion and light emission to `CUSTOM1` (RGBA8 unorm), and the offset to the center of the voxel to `CUSTOM2` (RGBA8 snorm, steps of 1/64 voxel). `VoxelMesherBlocky.occlusion_in_color` (on by default) can keep occlusion out of the vertex colors. Any code adding vertices for a voxel must call `append_shader_data` after it. Why: block shaders can tell blocks apart without a material per block, and animate them around their center. Upstream: maybe.
- Example shaders for blocks (`project/demos/block_shaders/`, `doc/source/blocky_shaders.md`, `doc/mkdocs.yml`, `project/tests/block_shaders_demo.gd`): a demo with one material for all blocks (voxel light as ambient light, wind, glowing and shiny blocks) and water, and a manual page with its code. The page must have the same code as the demo: change both. Why: projects can start from shaders that work. Upstream: maybe, with the block data for shaders.
- Connected textures (`meshers/blocky/blocky_side_connections.*`, `blocky_connected_textures.*`, `voxel_mesher_blocky.cpp`, `voxel_blocky_model.*`, `blocky_baked_library.h`, `doc/classes/VoxelBlockyModel.xml`, `tests/voxel/test_blocky_side_connections.*`, `tests/voxel/test_blocky_connected_textures.*`, scene test `project/tests/connected_textures_edits.gd`): `VoxelBlockyModel.connect_group` (0 = none, the default) and `connect_uv_offsets` (4 UV offsets to the joined tiles). Baking stores them in `BakedModel` with a mask of the sides that can connect (a single quad covering the whole face, UVs aligned to its axes) and the directions their U and V follow, after rotation. If several surfaces have geometry on a side, such as a base and an overlay, each one must be such a quad, with the same UV directions; they all get the same offsets and the same split. The blocky mesher picks a tile for each quarter of these sides from the neighbors of the same group in the plane of the face: it moves the UVs of the quad if all quarters agree, otherwise it replaces the quad by four with the same shading (collision, cutout sides and LOD skirts do not change). Why: blocks such as glass can be drawn without borders between them, with the analysis of models done once when baking. Models without a group are meshed as before, at the same speed when measured; `tests/voxel/test_blocky_meshing_bench.*` measures both (see "Blocky meshing benchmark"). Upstream: maybe.
- Mesh block occlusion culling (`terrain/fixed_lod/mesh_block_visibility.*`, `voxel_terrain.*`, `voxel_mesh_block_vt.h`, `doc/classes/VoxelTerrain.xml`, `tests/voxel/test_mesh_block_visibility.*`, scene test `project/tests/occlusion_culling.gd`): `VoxelTerrain.occlusion_culling_enabled` (off by default; nothing runs when off) and `occlusion_culling_camera_path` (default: the viewport's camera). A breadth-first search from the blocks around the camera through the connectivity masks (only moving away from the camera on each axis, each block entered once per face, going through cells without a mesh block, or with one that no viewer draws (only its collision is used, or it waits to be freed), as if they were open, on a dense grid of the blocks within `max_view_distance`, or `mesh_visibility_range` if smaller, clipped to the box around the `mesh_box` of all viewers) decides which blocks are shown; the others are hidden without freeing their meshes. The grid is kept between frames: built from the mesh blocks once, moved (keeping its cells) when the camera or a viewer enters another block and this changes the covered box, and updated block by block as blocks are added, removed, remeshed, or start or stop being drawn. The flood runs again in full only when the camera enters another block or the grid moves, and not while every block is shown; a removed block or new connections continue the last flood from there right away (exact), and new blocks or lost connections (which can only hide more) mark it stale and are flooded again after 20 times the last flood's duration, at most 0.25 s later; only blocks whose visibility changed are touched. Runs on the main thread at the end of `process`; `get_statistics` reports `time_occlusion_culling`, `occlusion_culling_cells` (size of the grid) and `occlusion_culled_blocks` (counted when asked). The search starts at the camera's real viewpoint (with its offsets). Every block is shown without a camera, with an orthogonal one (its rays do not start at one point), and when the camera is not in a mesh block. Only one camera is followed. Why: caves and buried blocks were drawn from the surface. Upstream: maybe, together with the connectivity data.
- Undefined behavior fixes: conversions from floating point to integer vectors saturate instead of being undefined for numbers that don't fit, and NaN becomes 0 (`util/math/conv.h`, `to_int32_saturated` in `util/math/funcs.h`, `terrain/voxel_viewer.cpp`), and code that looped or computed boxes from them handles the limits (`terrain/viewer_position.h`, `terrain/fixed_lod/*`, `terrain/variable_lod/voxel_lod_terrain_update_*_streaming.cpp`, `util/noise/spot_noise.h`); `Vector2iUtil::get_area` multiplies in 64 bits (`util/math/vector2i.h`); `Color8` clamps components outside 0-1 (`util/math/color8.h`); `Vector3i << int` accepts negative coordinates (`util/math/vector3i.h`); `VoxelMesherBlocky.set/get_shadow_occluder_side` reject invalid sides; no `memcpy` of empty arrays (`storage/voxel_data.cpp`, `util/godot/core/packed_arrays.cpp`). Tests: `tests/util/test_math_funcs.cpp`, `tests/util/test_noise.cpp` (also fixed noise values, which must not change), `tests/voxel/test_mesh_block_visibility.cpp`. Huge, infinite and NaN areas and positions from scripts neither overflow nor loop over every block they contain: boxes are clamped (`Box3i::from_min_max_clamped`, `Box3i::clip_range`, `util/math/box3i_areas.h`), clipped to the bounds of the volume, and when they still have more cells than there are blocks, the existing blocks are visited instead (`storage/voxel_data*`, `edition/*`, `modifiers/godot/voxel_modifier_gd.cpp`, `terrain/variable_lod/voxel_lod_terrain*.cpp`, `terrain/instancing/voxel_instancer.cpp`); `SdfAxisAlignedBox::set_corners` (`edition/funcs.h`), `get_sdf_interpolated` and `voxel_raycast` stay within the integer range, and rays stop after about 10 million units, or when they leave the bounds of the volume (`util/voxel_raycast_box.h`, `edition/raycast.cpp`). Tests: `tests/voxel/test_huge_areas.*`, `project/tests/huge_raycasts.gd`. Send upstream.
- Light for scripts (`edition/voxel_tool*.*`, `terrain/fixed_lod/voxel_terrain.cpp`, `constants/voxel_string_names.*`, `doc/classes/VoxelTool.xml`, `doc/classes/VoxelTerrain.xml`, `project/tests/light_api.gd`, CI test job): `VoxelTool.get_voxel_light(pos) -> Vector2i` (sky, block; implemented by `VoxelToolTerrain` and `VoxelToolBuffer`), `VoxelTool.get_voxel_light_color(pos) -> Color` (block light color) and the `VoxelTerrain.block_light_changed(position)` signal, emitted once per data block when a lighting pass finishes, for newly lit blocks and blocks whose light changed. Why: gameplay (spawning, growth, visibility) reads the same light the mesher shows. Upstream: maybe, with the light channel.
- `terrain/fixed_lod/voxel_terrain.*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `util/godot/direct_mesh_instance.*`, `doc/classes/VoxelTerrain.xml`, `tests/voxel/test_voxel_terrain_visibility_range.*`: `VoxelTerrain.mesh_visibility_range` (mesh blocks, 0 = off): mesh blocks further from the camera than this are not drawn but stay loaded, with collisions, and reappear when the camera comes closer. Applied as the visibility range end of each block's mesh and shadow-occluder instances, so the renderer culls them with no per-frame work. Why: phones can stream and keep collisions wider than they draw (audit, cave culling and streaming). Upstream: maybe (small, optional).
- `terrain/fixed_lod/voxel_terrain.*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `doc/classes/VoxelTerrain.xml`, `project/tests/viewer_box_change.gd`, `project/tests/mesh_block_unload.gd`, `.github/workflows/extension_builds.yml`: viewer box changes are time-sliced. Mesh blocks that lose their last mesh/collision viewer are hidden (collision disabled) right away, and with no viewer left they also stop counting as loaded in that frame (`mesh_block_exited`, `is_area_meshed`, instances), so a block viewed again must be meshed again first. They are freed later, unless viewed again first: a sixteenth of `VoxelEngine`'s main-thread time budget per frame (0.5 ms by default), and always at least 1/64 of the backlog so the queue drains whatever the budget and signal handlers take; `block_unloaded` signals are emitted the same way (a block loaded again, or set again with `try_set_block_data`, gets its pending `block_unloaded` before `block_loaded`, which `try_set_block_data` emits for blocks that were not loaded; scene test `project/tests/block_signals.gd`); cancelled loads and unloaded mesh blocks are no longer searched out of `_blocks_pending_load` / `_blocks_pending_update` (stale entries are skipped). Which blocks end up loaded does not change. Why: crossing a block line froze the main thread for several ms on phones (audit, cave culling and streaming). Upstream: yes.
- Mesh results that are out of date (`terrain/fixed_lod/voxel_terrain.*`, `terrain/fixed_lod/voxel_mesh_block_vt.h`, `meshers/mesh_block_task.*`, `engine/voxel_engine.h`, `terrain/variable_lod/voxel_lod_terrain*`, `tests/voxel/test_voxel_terrain_mesh_requests.*`, `tests/voxel/test_voxel_lod_terrain_mesh_requests.*`): mesh requests of `VoxelTerrain` are numbered, and a result older than the one a block already has is ignored (it could replace a newer mesh, collider and occlusion culling data, because tasks finish in any order). When collision viewers come back to a block, only the result of a request made since then makes it count as meshed (`is_area_meshed`). A block whose mesh task has not started yet does not get a second one: the task will read the latest voxels. It still gets one if a data block was replaced, if the mesher or generator changed, or if a mesh or collider is now needed that the task does not make. `VoxelLodTerrain` numbers its requests and ignores older results too, with both streaming systems: an edit done while an older mesh task was running could disappear when that task finished last. There, a block only counts as up to date (`is_area_meshed`) after the result of its last request, but octrees can already show a hidden block with an older one, so that edits that go on do not keep LODs from changing. With octree streaming, two other cases that left edits invisible are fixed. A shown block at the edge of the area where voxels are loaded, whose update is cancelled, is now updated or replaced by its parent LOD, instead of keeping its old mesh. A shown block is not meshed while voxels inside it are unloaded, which can happen with mesh blocks bigger than data blocks: they are loaded first, otherwise saved voxels would disappear until then. A shown block beside voxels that were unloaded is meshed at once, so its edits are visible even if those voxels never load, then again when they are loaded: its border kept showing generated voxels instead of saved ones. With mesh blocks bigger than data blocks, a parent LOD waits for its own voxels before it is meshed, not only for those around it. Upstream: yes.
- `register_types.cpp`, `.github/workflows/extension_strip_checks.yml`: `ZN_ControlSizer` is registered only with the instancer, whose sources define it, so the Windows editor build links with `voxel_instancer=no`; the strip check fails on undefined symbols. Upstream: yes.
- `generators/multipass/voxel_generator_multipass_cb.cpp`, `tests/voxel/test_voxel_generator_multipass_cb.*`: `VoxelGeneratorMultipassCB.debug_generate_test_column` no longer looks up the pass after the last one, which crashed with the maximum number of passes. Bug fix: send upstream.
- Tangents of blocky models (`meshers/blocky/blocky_tangents.*`, `voxel_blocky_model_mesh.cpp`, `voxel_mesher_blocky.cpp`, `blocky_lod_skirts.h`, `doc/classes/VoxelBlockyLibraryBase.xml`, `tests/voxel/test_blocky_tangents.*`): meshes without tangents get normalized ones per vertex, with the sign Godot uses, in the editor and in exported projects. Godot adds placeholder tangents that don't follow UVs to such meshes, and these were used as they are; for meshes without any, tangents were all zero in the editor, and export templates read past the end of an empty array. The mesher gives default tangents to vertices without any (fluids) when others in the same surface have some, because Godot refuses surfaces with only some of them. Bug fix: send upstream.
- `terrain/instancing/voxel_instance_generator.cpp`, `doc/classes/VoxelInstanceGenerator.xml`, `tests/voxel/test_voxel_instancer.*`: the texture filter of `VoxelInstanceGenerator` ignores `CUSTOM1` if it is not 2 floats per vertex, as `VoxelMesherTransvoxel` writes it. Why: blocky meshes with `shader_data_enabled` have bytes there, which were read as texture indices and weights. Upstream: maybe.
- `meshers/blocky/voxel_blocky_model_cube.*`, `storage/voxel_format_gd.cpp`, `storage/voxel_buffer_gd.cpp`: `VoxelBlockyModelCube.set_tile`/`get_tile` and `VoxelFormat.set_channel_depth` print an error on invalid enum values instead of crashing, and `VoxelBuffer.create_3d_texture_from_sdf_zxy` returns null (`update_3d_texture_from_sdf_zxy` leaves the texture alone) when the format or channel depth is not supported. Bug fix: send upstream.
- `edition/voxel_tool.*`, `edition/voxel_tool_buffer.cpp`, `edition/voxel_tool_terrain.cpp`, `edition/voxel_tool_lod_terrain.cpp`, `doc/classes/VoxelTool.xml`, `project/tests/erase_shapes.gd`: in `MODE_REMOVE`, all shapes write `eraser_value` into channels of blocky voxels. Before, spheres, hemispheres, paths and meshes placed `value`, and so did boxes in `VoxelLodTerrain`. Upstream: yes.
- `storage/voxel_buffer.cpp` (`paste_src_masked_dst_predicate`), `tests/voxel/test_voxel_buffer.*`: `VoxelTool.paste_masked_writable_list` decides by what was at the destination before the paste. Before, it looked at voxels it had just written if the deciding channel was pasted too, so metadata and other channels were not replaced. The function writes metadata first and the deciding channel last. Upstream: yes.
- `edition/raycast.cpp`, `tests/voxel/test_raycast.*`: blocky raycasts return the nearest collision box of a model instead of the first one in its list, and raycasts on scaled terrains return the distance in world units and a normal of length 1, perpendicular to the surface. With `VoxelMesherCubes`, the normal points away from the surface instead of into the voxel. Bug fix: send upstream.
- `terrain/voxel_a_star_grid_3d.*`, `doc/classes/VoxelAStarGrid3D.xml`, `tests/voxel/test_voxel_a_star_grid_3d.*`: `VoxelAStarGrid3D` reads each chunk of voxels at most once per search. Chunks with only one kind of voxel, such as air, were read again at each query. Paths are the same. The class reference says what counts where nothing is loaded. Bug fix: send upstream.
- `.github/workflows/extension_release.yml`, `.github/workflows/extension_builds.yml` (inputs `use_cache`, `concurrency_group`), `.github/scripts/*addon*`, `.github/licenses/`, `voxel.gdextension-release`, `doc/source/getting_the_module.md`: the addon is packaged from a list of files, with licenses and version, checked and tested in an empty project (see "Addon package"). `voxel.gdextension-release` has no entries for macOS and iOS, and asks for Godot 4.6, below which godot-cpp refuses to load. Fork only.
- `.github/workflows/extension_release.yml` (`plan`, `publish`, `notes`), `.github/workflows/extension_ci.yml` (`release_scripts`), `.github/scripts/release_*.sh`, `.github/scripts/test_release.sh`, `RELEASE_NOTES.md`: publishing a release attaches the finished addon and adds what projects must change to its text (see "Releases"). Upstream: no (fork-specific).
- `storage/voxel_data.*` (`get_voxels_in_box`), `terrain/fixed_lod/voxel_box_mover.*`, `doc/classes/VoxelBoxMover.xml`, `tests/voxel/test_box_mover.*`, `tests/voxel/old_box_mover.*`, `project/tests/box_mover_bench.gd`: `VoxelBoxMover` reads the voxels of a move with `VoxelData::get_voxels_in_box`, at once and under one lock for up to 4 x 4 x 4 blocks, instead of taking two or three locks for each voxel. It clips the search to the bounds, reads the library under its lock, and reuses its buffers instead of allocating. Reading this way does not change results; climbing steps, below, does. Generators are never called under a lock. The class reference says that cubes meshers work too, and that voxels that are not loaded count as air. Upstream: maybe.
- `terrain/fixed_lod/voxel_box_mover.*`, `doc/classes/VoxelBoxMover.xml`, `doc/source/blocky_terrain.md`, `tests/voxel/test_box_mover.*`, `project/tests/box_mover_example.gd`: whether a box of `VoxelBoxMover` climbs a step no longer depends on its speed or the number of calls per second, low steps under overhangs are climbed if the box fits, and a motion always ends at least 0.001 voxels away from what is in its way, so rounding can't put the box into it. `set_falling_step_climbing_enabled` (off by default) lets falling boxes step onto an edge they would just miss. Far from the origin (from 16384), the margin grows with the distance between two positions. The example of the manual works in Godot 4, and a test runs it (see "Box mover example test"). What changes for existing projects:
  - With step climbing, slow boxes climb too, also steps under overhangs.
  - Boxes no longer climb in the air when they move up or down a little, nor when they move at under 3 degrees to a wall.
  - A climb can go up to 0.0015 voxels farther than asked, and other motions can end up to 0.001 earlier (more than 16384 units from the origin, both grow with the margin).
  - Upstream: maybe.
- `terrain/fixed_lod/voxel_box_move_result.*`, `terrain/fixed_lod/voxel_box_mover.*`, `register_types.cpp`, `config.py`, `doc/classes/VoxelBoxMoveResult.xml`, `doc/classes/VoxelBoxMover.xml`, `doc/source/blocky_terrain.md`, `tests/voxel/test_box_mover.*`, `project/tests/box_move_result.gd`: `VoxelBoxMover.move_box` returns the same motion as `get_motion` and fills a `VoxelBoxMoveResult`, which scripts create once: whether the box is on ground, on which voxel and where, which sides were blocked, how far it climbed, and whether all voxels searched were loaded. `get_motion` gives the same results as before. The example of the manual uses it. Upstream: maybe.
- `terrain/fixed_lod/voxel_box_move_batch.*`, `doc/tools/bbcode.py`, `terrain/fixed_lod/voxel_box_mover.*`, `register_types.cpp`, `config.py`, `doc/classes/VoxelBoxMoveBatch.xml`, `doc/classes/VoxelBoxMover.xml`, `doc/source/blocky_terrain.md`, `tests/voxel/test_box_mover.*`, `project/tests/box_move_batch.gd`, `project/tests/box_mover_bench.gd`: `VoxelBoxMover.move_boxes` moves many boxes in one call, in the thread that calls it, with the same results as `move_box`. It fills packed arrays of a `VoxelBoxMoveBatch`, which scripts create once. They are not allocated again as long as the number of boxes stays the same and no script holds them. Terrain, mesher and transforms are looked up once for all boxes, but each box takes its own lock. `doc/tools/bbcode.py` no longer takes brackets in code blocks for tags. Upstream: maybe.
- `terrain/fixed_lod/turned_box_geometry.*`, `terrain/fixed_lod/turned_box_move.*`, `terrain/fixed_lod/voxel_box_mover.*`, `terrain/fixed_lod/voxel_box_move_result.*`, `common.py`, `doc/classes/VoxelBoxMover.xml`, `doc/classes/VoxelBoxMoveResult.xml`, `doc/source/blocky_terrain.md`, `tests/voxel/test_turned_box_mover.*`, `.github/scripts/run_voxel_tests.sh`, `project/tests/box_move_volumes.gd`, `project/tests/box_move_volumes_bench.gd`: `VoxelBoxMover.move_box_against` moves an upright box against any number of terrains and volumes at any angle, with the exact shapes of their collision boxes. `turned_box_geometry` has the separating axes of two boxes, and `turned_box_move` the rules of walking, sliding, climbing, standing on tilted ground (`set_max_ground_angle`) and letting out boxes that start inside of something. Both know nothing about nodes, and calculate with 64 bits relative to the box. With one node that is not turned, `move_box` is used, so results are the same. Voxels that are not loaded are a wall. `VoxelBoxMoveResult` also tells the node and the normal of the ground, and if the box is stuck. `move_box`, `move_boxes` and `get_motion` did not change: with a turned terrain they still use a larger box. Upstream: maybe.
- `terrain/pathfinding/`, `common.py`, `register_types.cpp`, `config.py`, `misc/fuzzer_config.txt`, `doc/classes/VoxelPathTable.xml`, `tests/voxel/test_path_table.*`, `project/tests/path_table.gd`: `VoxelPathTable` is a resource that tells for each voxel ID what it means for agents that search a path: kind, cost, group and cost nearby. What is not set follows from the collision boxes and fluids of the models. `PathVoxelsCache` turns it and the baked library into a `PathVoxels`, which never changes, is shared between threads, and only has whole numbers. It is built again after the library was baked or the table changed. `VoxelPathfinder` uses it. Upstream: maybe.
- `terrain/pathfinding/path_voxel_reader.*`, `terrain/pathfinding/path_steps.*`, `storage/voxel_data.*` (`get_voxels_in_box`), `common.py`, `tests/voxel/test_path_steps.*`: C++ code that tells where an agent of any size can stand, and which steps lead from there. `PathVoxelReader` copies the blocks of a terrain when they are first needed, with one short lock for each. For blocks that come from the generator, `get_voxels_in_box` has an optional buffer to generate them as a whole. `PathSteps` has the rules for standing, walking, climbing, swimming and costs, described at the top of `path_steps.cpp`. Agents only swim at the surface: they never touch a liquid voxel with more liquid right above, even if they are too low to touch that too. Closed voxels stop nobody, so a step is refused if the agent would fall into one before it climbs. A diagonal step is refused if a liquid at one of its corners is above the voxel of the lower feet, and if the agent falls beside a box that would carry it only for a single moment. A step down is refused if the agent would still touch the edge of what it has left by about 0.01 voxels at its end, because a moved box could lie on that forever. This only happens at some widths, for example 1.02. It only calculates with whole numbers, so results are the same everywhere. The tests compare it with a slow reference in random worlds, and move a box along each step with `VoxelBoxMover`. If the box mover changes, these tests tell if the steps can still be walked. `PathSearch` uses it. It is not exposed to scripts. Upstream: maybe.
- `terrain/pathfinding/path_search.*`, `terrain/pathfinding/voxel_pathfinder.*`, `terrain/pathfinding/voxel_path_agent.*`, `terrain/pathfinding/voxel_path_result.*`, `terrain/pathfinding/path_cost_conversion.h`, `terrain/pathfinding/path_steps.*`, `common.py`, `register_types.cpp`, `config.py`, `misc/fuzzer_config.txt`, `doc/classes/`, `tests/voxel/test_path_search.*`, `project/tests/pathfinder.gd`: `VoxelPathfinder.find_path` gives the cheapest path between two points of a `VoxelTerrain` for a `VoxelPathAgent` of any size, or the path to the nearest place it can reach, as a `VoxelPathResult`. `PathSearch` is an A* search without nodes, described at the top of `path_search.cpp`. It only calculates with whole numbers, can run in parts, has limits for visited cells, distances and blocks, and keeps its buffers for the next search unless they are larger than 8 MB. Results tell which voxels they depend on. The tests compare it with a search that visits everything, in random worlds. Refusing group 0 also refuses voxels without settings, air included. Models with a mesh are open until they get collision boxes or a kind. Upstream: maybe.
- `terrain/pathfinding/path_search_queue.*`, `terrain/pathfinding/voxel_pathfinder.*`, `constants/voxel_string_names.*`, `common.py`, `doc/classes/VoxelPathfinder.xml`, `tests/voxel/test_path_search_queue.*`, `project/tests/path_search.gd`, `project/tests/path_search_bench.gd`: `VoxelPathfinder.request_path` searches in the threads of `VoxelEngine`, with priorities, and the signal `path_completed` gives the results on the main thread, a few per frame. Each pathfinder has its own `PathSearchQueue`, which it shares with its tasks. They take the most important request, or the oldest one every eighth time, and let other tasks run after each 1000 cells. Requests of a terrain that is freed or gets another stream or generator end with `STATUS_CANCELLED`, and freeing it does not wait for them. The runner of the threads is not changed. Upstream: maybe.
- Path search demo (`project/examples/path_search/`, `doc/source/navigation.md`, `project/README.md`, `project/tests/path_search_demo.gd`, CI test job): a scene with 50 agents of three sizes that find their ways through a small world while it is edited, and a section of the manual about `VoxelPathfinder`: an example, kinds of voxels, limits, paths after edits and servers. Upstream: maybe, with the path search.
- `storage/voxel_area_reader.*`, `edition/voxel_tool_terrain.*`, `common.py`, `doc/classes/VoxelToolTerrain.xml`, `tests/voxel/test_voxel_area_reader.*`, `project/tests/top_voxels.gd`, `project/tests/area_reads_bench.gd`: `VoxelToolTerrain.get_top_voxels` gives the highest voxel of each column of an area that has one of the given values, with its height, for maps, weather and finding places on the ground. It says which columns are not loaded instead of calling the generator. `read_loaded_block` in `voxel_area_reader.h` locks one block at a time for reading and gives its voxels without copying them, or its only value if it is uniform. It does not depend on terrain nodes, so other searches can use it. See "Area reads benchmark" for how much faster it is than scripts. Upstream: maybe.
- `storage/connected_voxels.*`, `edition/voxel_connection_rules.*`, `edition/voxel_connection_result.*`, `edition/voxel_tool_terrain.*`, `common.py`, `register_types.cpp`, `config.py`, `misc/fuzzer_config.txt`, `doc/classes/`, `doc/source/blocky_terrain.md`, `tests/voxel/test_connected_voxels.*`, `project/tests/connected_voxels.gd`, `project/tests/connected_voxels_bench.gd`, CI test job: `VoxelToolTerrain.find_connected_voxels` finds all voxels that hang together with a start voxel over their six sides, such as a structure or a tree, in the order of distance, and changes nothing. `VoxelConnectionRules` is a resource that tells which IDs belong, through which sides they connect, and which groups connect with each other; an optional callback can refuse pairs of voxels. The number of voxels, the size of the box around them and the distance can be limited. `VoxelConnectionResult` says if everything was found, or which limit or area that is not loaded stopped the search, and has the position, distance and ID of each voxel. The search in `connected_voxels.h` only depends on `VoxelData`, and copies each block once, when it is first needed, under a short lock. See "Connected voxels benchmark". Upstream: maybe.
- `storage/voxel_transfer.*`, `edition/voxel_transfer_result.*`, `edition/voxel_tool_terrain.*`, `storage/voxel_data.*` (`try_get_writable_block_voxels`, `mark_blocks_modified`), `terrain/fixed_lod/voxel_terrain.*` (`post_edit_blocks`), `meshers/blocky/types/voxel_blocky_type.*` (`try_get_turned_key`), `meshers/blocky/types/voxel_blocky_type_library.*`, `register_types.cpp`, `config.py`, `doc/classes/`, `doc/source/blocky_terrain.md`, `tests/voxel/test_voxel_transfer.*`, `tests/voxel/test_blocky_type_rotation.*`, `project/tests/lift_voxels.gd`, `project/tests/lift_voxels_bench.gd`, CI test job: `VoxelToolTerrain.lift_connected_voxels` moves voxels that were found with `find_connected_voxels` into a `VoxelBuffer`, with all channels and metadata. `place_voxels` puts the voxels of a buffer that are not air into the terrain, and `check_place_voxels` tells before if that works. Each is one edit that is done completely or not at all: the blocks around the voxels are locked once, all checks are made under that lock, and light and meshes update once. Only blocks with changed voxels are marked as modified, and only meshes that show these voxels or the ones beside them are built again, also if the box around the voxels has many more blocks. Light updates in the whole box. See "Lift voxels benchmark". `VoxelTransferResult` says why nothing was done, and which voxels have changed or are in the way. `VoxelBlockyTypeLibrary.rotate_buffer_90` turns a buffer around the vertical axis with its metadata, replaces IDs with those of the turned variants of their types, and returns the IDs for which there is none. Upstream: maybe, with the search for connected voxels.
- `meshers/blocky/blocky_baked_library.h`, `tests/voxel/test_blocky_baked_library.*`: baking a `VoxelBlockyLibrary` again gives the same models as baking a new one. Before, a model could keep what the one with the same ID had: a removed model still got random ticks and stopped `VoxelBoxMover`, a model that replaced a fluid was still a fluid, one that replaced a cube still had full sides, which hid what is behind it with occlusion culling, and cut sides could have the shape of older neighbors. Lists of vertices and boxes keep their memory. Bug fix: send upstream.
- `meshers/blocky/voxel_blocky_model_cube.cpp`, `doc/classes/VoxelBlockyModelCube.xml`, `tests/voxel/test_voxel_blocky_model_cube.*`: setting the height of a `VoxelBlockyModelCube` keeps custom collision boxes. Before, copies of such a model could lose them, for example the turned variants of a `VoxelBlockyType` in the engine module.
- `meshers/blocky/types/voxel_blocky_type.cpp`, `tests/voxel/test_blocky_type_rotation.*`: models that `VoxelBlockyType` makes for the other values of a rotation attribute are turned like these values say, whatever the default value is. Before, the two rotations were combined in the wrong order, which was only right if they are turns around the same axis. For example, with an axis attribute whose default is X, the models for Y and Z both lay along Z. Bug fix: send upstream.
  - **These variants look different after the update:** those of types with `automatic_rotations` whose default value is turned, and to which the other order applied. Examples are up and down with a default direction of +X, -X or +Z, and +X, -X and +Z with up or down as the default. Types with the usual defaults (direction -Z, axis Z, no rotation) and models that were set for a variant look the same. IDs don't change. If a project compensated for the wrong models, for example with other attribute values, it has to undo that.
- Fluids of blocky libraries (`meshers/blocky/voxel_blocky_model_fluid.cpp`, `meshers/blocky/blocky_baked_library.h`, `meshers/blocky/voxel_blocky_model.h`, `doc/classes/VoxelBlockyLibraryBase.xml`, `tests/voxel/test_blocky_baked_library.*`, `project/tests/blocky_fluid_limit.gd`, CI test job): two fixes, for `VoxelBlockyLibrary` and `VoxelBlockyTypeLibrary`. Baking a library again forgets the highest level each fluid had before. It could only grow, so fluids were drawn too low once the model with the highest level was removed, changed, or belonged to another fluid. And a library can have 255 fluids, not 256: the index of the last one means "no fluid", so its models were not drawn and there was no error. Now they get the error, which says what happens to them, and are empty. Bug fix: send upstream.
- `terrain/fixed_lod/voxel_terrain.cpp`, `terrain/variable_lod/voxel_lod_terrain.cpp`, `terrain/instancing/voxel_instancer.cpp`, `util/godot/direct_mesh_instance.*`, `util/godot/direct_multimesh_instance.*`, `project/tests/hide_terrains.gd`, CI test job: `VoxelTerrain` and `VoxelLodTerrain` are hidden with their parents, like other `Node3D`. Only their own `visible` counted. Blocks that get their mesh while a parent is hidden stay hidden too, and so do new instances of `VoxelInstancer`. The visibility is also updated when a terrain enters the tree, because Godot does not notify nodes of changes outside of it. Collisions stay. Builds with `voxel_tests=yes` have functions that count what is shown, for the test. Bug fix: send upstream.
- `terrain/volume/`, `edition/voxel_tool_volume.*`, `edition/voxel_tool.h`, `constants/voxel_string_names.*`, `common.py`, `register_types.cpp`, `config.py`, `misc/fuzzer_config.txt`, `doc/classes/VoxelVolume.xml`, `doc/classes/VoxelToolVolume.xml`, `doc/classes/VoxelTool.xml`, `doc/source/overview.md`, `tests/voxel/test_voxel_volume.*`, `project/tests/voxel_volume.gd`, `project/tests/voxel_volume_bench.gd`, CI test job: `VoxelVolume` is a node with a finite set of blocky voxels for objects that are not part of a terrain. It needs no viewer, stream or generator, and grows and shrinks with edits up to a maximum size. Its voxels are in a `VoxelData` that is fully loaded. An edit searches the blocks it touched, so the used box, the number of voxels and the signals `changed` and `emptied` need no search of everything. The maximum size is checked before anything is written. Three functions of `VoxelTool` for smooth voxels are virtual now, so that `VoxelToolVolume` can refuse them. Upstream: maybe.
- `terrain/volume/`, `meshers/blocky/voxel_blocky_library_base.*`, `meshers/blocky/voxel_blocky_library.cpp`, `meshers/blocky/types/voxel_blocky_type_library.cpp`, `meshers/blocky/voxel_mesher_blocky.cpp`, `engine/voxel_engine.h`, `constants/voxel_string_names.*`, `common.py`, `doc/classes/VoxelVolume.xml`, `doc/classes/VoxelBlockyLibraryBase.xml`, `doc/source/overview.md`, `tests/voxel/test_volume_meshes.*`, `project/tests/volume_meshes.gd`, `project/tests/volume_meshes_bench.gd`, `project/tests/volume_render.gd`, CI test job: `VoxelVolume` shows its voxels with the blocky and cubes meshers, in chunks of 8 or 16. `MeshBlockTask` needs whole blocks of 16 and viewers, so volumes have a small task of their own. Meshes are built in one batch at a time and appear together. Results that an edit made outdated are dropped, and the next batch copies its voxels before it starts, so edits in each frame can't delay it forever. The signal `meshed` and `is_meshed` tell when everything is visible. Volumes interpolate their transform in physics interpolation themselves, because the engine only does it for its own nodes. Blocky libraries have a new signal `baked`, so that volumes can mesh again. Upstream: maybe.
- `terrain/volume/volume_meshes.*`, `terrain/volume/voxel_volume.*`, `doc/classes/VoxelVolume.xml`, `doc/source/overview.md`, `tests/voxel/test_volume_meshes.*`, `project/tests/volume_meshes.gd`, `project/tests/volume_safety.gd`, `.github/scripts/run_scene_test.sh`, CI test job: without a screen, `VoxelVolume` builds no meshes unless its new property `build_meshes_when_headless` is enabled. Its signals are the same as with meshes, so scripts that wait for `meshed` also work on servers. New tests create, change, move and free volumes at any time while tasks run, and quit meanwhile. Upstream: with `VoxelVolume`.
- `terrain/volume/volume_serializer.*`, `terrain/volume/voxel_volume.*`, `streams/voxel_block_serializer.*`, `common.py`, `doc/classes/VoxelVolume.xml`, `doc/source/specs/volume_format_v1.md`, `doc/mkdocs.yml`, `doc/source/streams.md`, `doc/source/overview.md`, `tests/voxel/test_volume_serializer.*`, `project/tests/volume_bytes.gd`, `project/tests/volume_bytes_bench.gd`, CI test job: `VoxelVolume.save_to_bytes` and `load_from_bytes` turn all voxels of a volume, their metadata and the new property `origin` into bytes and back. The same voxels always give the same bytes. The data can have anything in it: sizes and counts are checked before memory is reserved, objects are refused, and a volume stays as it was if loading fails. `CHANNEL_DATA5` (light) is not saved. `BlockSerializer::deserialize` has an optional argument that tells if all metadata was read, and stops if a block has more metadata than voxels, so damaged blocks of terrains take less memory too. Upstream: only the limit of metadata, the rest with `VoxelVolume`.
- `meshers/collision_box_merger.*`, `terrain/volume/volume_body.*`, `terrain/volume/volume_body_waker.*`, `terrain/volume/volume_meshes.*`, `terrain/volume/voxel_volume.*`, `doc/classes/VoxelVolume.xml`, `tests/voxel/test_collision_box_merger.*`, `tests/voxel/test_volume_meshes.*`, `project/tests/volume_body.gd`, `.github/scripts/run_scene_test.sh`, CI test job: `VoxelVolume.body_enabled` (off by default) gives a volume a kinematic body for the physics server, with the collision boxes of its models merged into few shapes per chunk. They are built in threads in the same batches as meshes, so both appear together, and also without a screen. Rigid bodies rest on it and are carried along when it moves in physics frames; `teleport` moves it without velocity. Neither physics engine wakes a sleeping body when the shape below it changes, so the volume wakes bodies near it. Why: loose items can touch volumes that move. Upstream: maybe, with the volume.
- `streams/voxel_block_serializer.cpp`, `util/godot/core/variant.*`, `doc/source/specs/block_format_v4.md`, `doc/classes/VoxelVolume.xml`, `tests/voxel/test_block_serializer.*`, `project/tests/metadata_bench.gd`: metadata that Godot can't encode, for example arrays nested more than 1024 deep, is saved as empty, with an error that tells its position. Before, all metadata after it in the block was lost when it was loaded, and saving printed no position. The metadata is encoded first and its size is taken from the result, so both always agree; custom metadata may write less than `get_serialized_size` announced. In the GDExtension, loading a block copies its metadata once (`VariantDecoder`) instead of copying everything that is left for each value. The format and all other bytes do not change. Blocks that were saved wrong before can't be repaired. Bug fix: send upstream.
- `meshers/cubes/voxel_mesher_cubes.cpp`, `doc/classes/VoxelMesherCubes.xml`, `tests/voxel/test_cubes_chunk_borders.*`: each face of colored cubes is in the mesh of one chunk only, the one that has its voxel. Before, both chunks beside a border had the faces between them, in all modes, so they were drawn twice, and transparent ones were blended twice. Chunks with `VoxelInstancer` no longer get instances twice on such faces. In `VoxelTerrain`, a face at the edge of the view is missing if the chunk of its voxel is too far away to be meshed, like with `VoxelMesherBlocky`. Chunks of `VoxelLodTerrain` (`Input::lod_hint`) keep the faces of voxels next to them, because the next chunk can have another level of detail, where these faces can be missing. Bug fix: send upstream.
- `meshers/cubes/voxel_mesher_cubes.cpp`, `editor/vox/vox_import_funcs.cpp`, `tests/voxel/test_cubes_chunk_borders.*`: transparent colored cubes get the transparent material if faces are merged and colors are stored in a texture. Before, they were drawn with the opaque one. Imported `.vox` models with only transparent voxels get the transparent material too, in all modes. Bug fix: send upstream.
- `util/testing/test_macros.h`: `ZN_TEST_ASSERT_MSG` prints its message with the values in it. Before, it printed the source text of the message. Upstream: yes.
- `edition/voxel_raycaster.*`, `edition/raycast.*`, `edition/voxel_raycast_result.*`, `edition/voxel_tool_volume.cpp`, `register_types.cpp`, `config.py`, `common.py`, `doc/classes/VoxelRaycaster.xml`, `doc/classes/VoxelRaycastResult.xml`, `doc/classes/VoxelToolVolume.xml`, `doc/mkdocs.yml`, `doc/source/blocky_terrain.md`, `doc/source/overview.md`, `tests/voxel/test_voxel_raycaster.*`, `project/tests/voxel_raycaster.gd`, `project/tests/voxel_raycaster_bench.gd`, CI test job: `VoxelRaycaster.cast_ray` finds the nearest blocky voxel or cube that a ray hits in a list of terrains and volumes, which can be turned and scaled, and tells which node it is in (`VoxelRaycastResult.node`, an object ID, so it does not keep the node alive). Volumes are only searched if the ray touches their used box, from near to far. It computes with 64 bits and relative to the origin of each node, so voxels are also right far from the world origin. `VoxelToolVolume.raycast` uses the same code. Raycasts of terrains with `VoxelTool` are unchanged.
