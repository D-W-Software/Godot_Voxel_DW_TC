# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Voxel Tools for Godot 4: a C++ library that builds **either as a Godot engine module or as a GDExtension** from the
same sources. This repository (`D-W-Software/Godot_Voxel_DW_TC`) is a fork of `Zylann/godot_voxel`; upstream changes
are merged in from there. Keep diffs to upstream files small so those merges stay easy. The full developer guide is
`doc/source/development.md`.

`FORK.md` holds the fork's own notes: the upstream base commit, the list of patches on top of it, how to run the unit
tests, scene tests and benchmarks, and how to merge an upstream release. Read it before merging upstream.

Branches: `master` is the release branch and only humans merge into it. `dev` is the integration branch; work happens
on feature branches and reaches `dev` through pull requests. The TobyCraft separation below applies to every change,
however it is made.

## Purpose of this fork: a standalone tool used by TobyCraft

This fork exists so the TobyCraft game can use Voxel Tools' fast voxel generation, meshing and streaming as smoothly
as possible. It is still a **separate, general-purpose tool** and must work on its own.

**This repository is PUBLIC; TobyCraft is PRIVATE.** Never leak TobyCraft data into this repo:

- No TobyCraft-specific code, settings, assets, block/item lists, IDs, world-gen parameters, scenes, scripts, docs,
  file paths, screenshots or logs. This applies to code, comments, tests, docs, commit messages, issues and pull
  requests.
- Do not read or copy from a TobyCraft checkout while working here. Treat any TobyCraft request as a request for a
  *generic* feature.
- Put integration points behind generic, reusable APIs: generators, streams, meshers, callbacks and parameters that any
  game could use. The game-specific configuration stays in TobyCraft.
- Test data and examples must be generic, for example a plain heightmap or simple block types, never TobyCraft's.
- Write issues as generic tool features. Before opening a pull request, check the diff, commit messages and pull
  request text for anything that names or reveals TobyCraft internals. Reviewers request changes on any pull request
  that leaks them.

## Code navigation: query the graph first

There is a shared knowledge graph of the C++ code (graphify; structure only, built without an LLM) for `origin/dev`.
It lives in a detached, read-only worktree beside the main checkout, `<main checkout>.graph/`. `misc/graph.sh` works
from the main checkout and from any worktree. To save tokens, **query the graph before grepping or reading whole
files**, then read only the lines it points to:

- `bash misc/graph.sh query "<question>" --budget 1500`: finds the related symbols and their `src=` file and line.
- `bash misc/graph.sh explain "<symbol>"`: shows one symbol and its neighbors.
- `bash misc/graph.sh path "<A>" "<B>" --undirected`: shows how two symbols connect.
- When a name is ambiguous (forward declarations), graphify lists the matching node ids. Pass the one from the
  defining header, e.g. `terrain_variable_lod_voxel_lod_terrain_voxellodterrain`.
- `bash misc/graph.sh report` prints the path of `GRAPH_REPORT.md` (the most-connected symbols and the communities).
  It is large, so read only the sections you need.
- Grep is still right for an exact string, and for code that macros hide from the parser.

Maintaining the graph:

- **After every merge of a pull request into `dev`, whoever merged runs `bash misc/graph.sh refresh`.** It
  re-extracts only the changed files and needs no LLM.
- If `bash misc/graph.sh status` reports the graph is STALE, refresh it before relying on it.
- The graph reflects `dev`, not your branch. On a feature branch, trust your own files over the graph for code you
  changed, and never point the shared graph at a feature branch.
- Never edit or commit in `<main checkout>.graph/`. `.graphifyignore` keeps `thirdparty/`, `doc/` and non-code files
  out of the graph.

## Building

There is no standalone build: both paths need an external Godot or godot-cpp checkout.

- **As a module** (primary workflow, entry point `SCsub` + `config.py`): place this repo at `<godot>/modules/voxel`
  (the folder name must be `voxel`) and build Godot with SCons from the Godot root, e.g.
  `scons platform=windows target=editor dev_build=yes`. CI builds the module against the newest stable Godot release
  (resolved by `.github/actions/godot-version`); pin another one with the `godot_version` input of a manual
  (`workflow_dispatch`) run.
- **As a GDExtension** (entry point `SConstruct`): set `GODOT_CPP_PATH` to a godot-cpp checkout (the default in
  `SConstruct` is the upstream author's local path), then run
  `scons platform=windows target=editor dev_build=yes voxel_tests=yes -j8` from this repo's root (`dev_build=yes`
  produces the `.dev` library that `voxel.gdextension` loads). Output goes to `project/addons/zylann.voxel/bin/`; `project/` is a Godot test project that loads it via
  `voxel.gdextension` (debug libs; `voxel.gdextension-release` is used for release packaging).

Module-specific SCons options are declared in `common.py` (`register_scons_options`). Feature flags default to on and
map to `VOXEL_ENABLE_*` macros: `voxel_smooth_meshing`, `voxel_modifiers`, `voxel_sqlite`, `voxel_instancer`,
`voxel_gpu`, `voxel_basic_generators`, `voxel_mesh_sdf`, `voxel_vox`, `voxel_fast_noise_2` (module only, x86 only).
Also `voxel_tests`, `voxel_werror` (module only) and `tracy`. Code touching an optional feature must be guarded by its
macro; `extension_strip_checks.yml` builds with all features off.

`ZN_GODOT` (module) or `ZN_GODOT_EXTENSION` (extension) is defined by the build to select the Godot backend.

## Tests

No test framework: tests in `tests/` are plain functions that print errors on failure, listed in
`tests/tests.cpp` via `VOXEL_TEST(fn)`. A new test must be declared in a header and added to that list.

- Compile with `voxel_tests=yes`.
- Run all: launch the built Godot with `--run_voxel_tests` (module), or call `VoxelEngine.run_tests({})` from
  GDScript (`project/tests/runner.tscn` does this for the extension).
- Run a subset: `VoxelEngine.run_tests({"includes": ["test_box3i_intersects"]})`; `"excludes"` also works. Names are
  the exact function names from `tests/tests.cpp`.
- CI jobs: `GDExtension / test` runs them on the extension, `Linux Editor` on the module.

## Formatting

`clang-format` with the root `.clang-format` (tabs, 120 columns), applied to the lines you change only.
Never reformat untouched code: it bloats upstream merges. A formatting-only change gets its own pull request.

Check your changes with the same file types as the CI job `Format` (`.github/workflows/format.yml`, which also pins
the clang-format version):

```sh
git clang-format --diff --extensions c,h,cc,hh,cpp,hpp,cxx,hxx,inc origin/dev -- . ':(exclude)thirdparty/**'
```

## Architecture

Layers: `zylann::` (generic utils in `util/`, no voxel dependency), `zylann::voxel::` (voxel engine), and
`thirdparty/` (statically compiled libs; MeshOptimizer is namespace-wrapped to avoid clashing with Godot's copy).

Dependency direction between top-level folders (lower layers must not include higher ones):

- `storage/` (`VoxelBuffer`, data maps, metadata) and `constants/` are the base.
- `generators/`, `meshers/` (blocky, cubes, Transvoxel), `streams/` (region files, SQLite, `.vox`) depend only on
  storage/math, so they are usable standalone without terrain nodes.
- `engine/` holds the `VoxelEngine` singleton: a single prioritized thread pool running generate/mesh/load/save
  tasks (I/O tasks run in a serial group), plus GPU compute (`engine/gpu`, `engine/detail_rendering`). It does not
  depend on nodes.
- `terrain/` contains the nodes (`VoxelTerrain` for fixed-LOD/blocky, `VoxelLodTerrain` for octree LOD/smooth,
  instancer, viewers). `edition/` (`VoxelTool*`, raycast, mesh SDF) and `modifiers/` sit on top.
- `editor/` is editor-only (compiled when `target=editor`), including the generator graph editor.

Algorithms are kept Godot-agnostic where possible; Godot-facing resources/classes are thin wrappers. When a scripting
class needs the same name as an internal type, the wrapper lives in `zylann::voxel::godot`. Exposed classes are
prefixed `Voxel` (or `ZN_` for generic ones); script-API-only wrapper methods are prefixed `_b_`, and `_zn_` virtuals
paper over module/extension signature differences.

### Module/extension portability rules

- Never include Godot headers directly; include the wrappers in `util/godot/` and use only APIs available to
  GDExtension (wrappers there handle differences).
- Use `ZN_NEW`/`ZN_DELETE` and `ZN_ALLOC`/`ZN_FREE` for non-`Object` types, `memnew`/`memdelete` for `Object`s, and
  container aliases from `util/containers/` (e.g. `StdVector`) so allocations are tracked by Godot.
- No exceptions. Use `ZN_ASSERT*` / `ERR_FAIL_*` macros; `ZN_PRINT_VERBOSE` instead of leftover prints.
- `mutable` only for synchronization primitives (much of the code runs on worker threads).
- Profiling scopes: `ZN_PROFILE_SCOPE()` from `util/profiling.h` (Tracy).

### Adding files and classes

- Sources are collected by folder globs in `common.py` (`get_sources`), gated by feature flags. A file in an existing
  folder is picked up automatically; a new folder must be added there.
- Classes are registered in `register_types.cpp`. A new exposed class also needs an entry in `config.py`
  (`get_doc_classes`) and an XML reference in `doc/classes/`.

## Documentation

- Manual pages: Markdown in `doc/source/` (MkDocs, `doc/mkdocs.yml`, published on ReadTheDocs).
  `doc/source/changelog.md` is upstream's changelog. Describe fork changes in their pull request instead of editing it,
  so upstream merges stay clean.
- API reference: edit `doc/classes/*.xml`, then regenerate Markdown with `python build.py -a` run from `doc/tools/`.
- Generator graph node docs: `doc/graph_nodes.xml` is the source of truth; refresh it by running Godot with
  `--voxel_doc_tool <src> <dst>`, then run `doc/tools/graph_nodes_doc.py` to generate Markdown and C++ docs.
- Shaders: GLSL sources in `shaders/` (test project in `shaders/dev/`) are embedded as C++; after editing, run
  `python text2cpp.py` from inside `shaders/`. Template shaders use `<PLACEHOLDER>` sections filled by C++ code
  generation, and snippets use `<SNIPPET>` sections.

## Workflow: agent-flow

Precedence: agent-flow's rules (`AGENT-FLOW.md`, `agent-flow rules`) decide **how** work happens: workflow, branches,
GitHub writes. This file and the project rules in `.agent-flow.json` decide **what** the code must look like. The
TobyCraft separation applies in every mode, including `/flow-direct`.

- **Merges into `dev` (and release branches):** right after `agent-flow supervisor merge` succeeds, the supervisor runs
  `bash misc/graph.sh refresh`. In `/flow-direct` the agent that merged does it; under `/flow-manage`, every
  supervisor subagent refreshes after its own merge.
- **Squash merges** keep one commit per pull request, which is why a formatting-only change needs its own sub-issue
  and pull request.
- **TobyCraft separation by role:** planners (`/flow-plan`) write versions, features and sub-issues as generic tool
  features. Workers check the diff, commits and pull request text before `agent-flow worker pr`. Supervisors request
  changes on any leak.
- **Graph first:** workers and supervisors navigate with `bash misc/graph.sh query|explain|path` before reading
  files. It keeps context small, so handoffs (`handoff_tokens`) come later.

<!-- agent-flow -->
This repository uses agent-flow: read and follow @AGENT-FLOW.md
