<!-- SPDX-FileCopyrightText: 2026 Phosphor Works Team -->
<!-- SPDX-License-Identifier: LGPL-2.1-or-later -->

<!-- BEGIN shared: tools/sync writes this block from workspace/sync/claude-header.md. Change it there. -->
# phosphor-libs

This file has two parts. The rules that every phosphor-works repository follows come first, from the conventions of
the workspace repository, imported below. The sections after them belong to this repository only: what it is, its
layout, how to build and test it, and its own rules, code, skills and agents, and links to the other repositories.
A section here does not repeat a convention. When a section and the conventions disagree, change one of them so
that they agree.

The Claude Code tooling comes from the plugins that `.claude/settings.json` enables and `workspace/tools/setup`
installs. The `phosphor-works` plugin has the command guard, the shared skills (`phosphor-works:build`, `debug`,
`code-audit`, `record-lesson`, `new-repo`), the shared reviewers, and the lesson index, which adds the lessons that
fit each prompt.

@../workspace/claude/conventions.md
<!-- END shared -->

## Overview

phosphor-libs is the core layer of the Phosphor libraries: LGPL Qt 6 and Wayland libraries for rendering, layer-shell
surfaces, shader packs, configuration, IPC, scripting and the foundations that window placement builds on.
PlasmaZones, Lambent and Afterglow build it from a pinned commit, and phosphor-engine-libs and phosphor-shell-libs
build on it. The placement engines are not here. They are in phosphor-engine-libs.

## Layout

- Each library is `libs/phosphor-<name>/` with its own `CMakeLists.txt`, `project()`, `include/`, `src/`, `tests/`
  and find_package config, so it also configures alone. The root `CMakeLists.txt` adds them in dependency order: a
  library that `find_package()`s a sibling comes after it, or the lookup finds a stale installed copy.
- Headers are `<PhosphorX/...>`, the target `PhosphorX::PhosphorX`, the export macro `PHOSPHORX_EXPORT` (from
  `generate_export_header`) and the namespace usually `PhosphorX`. `phosphor-identity` is header-only (INTERFACE) with
  no export macro. `phosphor-screens` has three targets (`PhosphorScreens::Core`, `::Runtime`, `::PhosphorScreens`)
  with their own macros. The namespaces of `phosphor-layout-api`, `phosphor-surface` and `phosphor-pointer` are
  `PhosphorLayout`, `PhosphorSurfaceShaders` and `PhosphorPointerShaders`.
- QML modules: `org.phosphor.animation`, `org.phosphor.surface`, `org.phosphor.control`, `Phosphor.Ipc`. Each is a
  STATIC module that a program links with its plugin (`<Target>Qmlplugin`). `phosphor_install_static_qml_module()`
  installs and exports both for a program that links an installed tree (the Nix packages of the apps), and
  `tests/static-qml-install/` builds such a program against an install of the build.
- `data/schemas/` holds the JSON schemas of the shared pack contracts. PlasmaZones'
  `tools/validate-json-schemas.py` reads them from the pinned commit.

## Build and test

- `cmake --workflow --preset dev` configures into `build/`, builds and tests. The other presets are `release`,
  `relwithdebinfo` and `asan`. Follow `phosphor-works:build` for the memory cap, jobs, the warning count and the
  non-unity gate.
- CI is the shared C++ CI of the workspace repository (`cpp-ci.yml`): the `dev` preset on Arch and on Fedora 44 (older
  Qt), and `nix flake check`. Tests run with `QT_QPA_PLATFORM=offscreen`.

## Rules

### Layering

- This is the bottom layer. No library here links a phosphor-engine-libs, phosphor-shell-libs or app target, or
  names an app's data directories. The app passes each one in: the shader-preset subdir, the pointer-pack subdir to
  `PointerShaderRegistry::includePathsFor`, and the surface-pack subdir to
  `PhosphorSurfaceShaders::setSurfacePackDataSubdir` once at startup, before QML loads.
- phosphor-engine-libs fails to configure if an engine reaches `Qt6::Qml` or `Qt6::Quick` anywhere in its link
  closure. A new PUBLIC Qml link on a library the engines reach (`phosphor-registry`, `phosphor-layout-api`) breaks it.
- The suite folder name, `phosphor-works`, is defined once in `cmake/PhosphorSuite.cmake`.

### License

- Everything here is `LGPL-2.1-or-later`, the tests and CMake modules included.

### Third-party pins and ABI

- `cmake/PhosphorDependencies.cmake` is the only place the pins live: Luau, jsoncons, CPM.cmake and, for the tests,
  phosphor-shader-packs. `nix/package.nix` repeats Luau and jsoncons. Offline builds use
  `-DPHOSPHOR_DEPS_ARCHIVES=<dir>`, filled by `cmake -DPHOSPHOR_DEPS_FETCH=<dir> -P cmake/PhosphorDependencies.cmake`.
- After a bump, run `PHOSPHOR_LIBS_DIR=<this checkout> tools/check-conventions.py` in PlasmaZones. Its dep-pins
  rule names every recipe there that misses the new pin.
- Each shared library has `SOVERSION 0`, except `phosphor-channel`, whose soname carries `major.minor` below 1.0.
  There is no ABI check yet.

## Other repositories

### How apps consume it

- PlasmaZones, Lambent, Afterglow, phosphor-engine-libs and phosphor-shell-libs pin one commit of this repository
  (archive URL and SHA-256) in their `cmake/<Project>Dependencies.cmake` and add it with CPM. When an app adds a
  library tree after phosphor-libs, the app's phosphor-libs pin is the one in use.
- After a change here merges, move each consumer's pin: VERSION, URL, FILE and SHA256 together, and the same archive
  in its nix or packaging recipe. Build a consumer against a local checkout with
  `-DCPM_phosphor-libs_SOURCE=<absolute path>`.

### As a subproject

- Only when `PHOSPHOR_LIBS_TOP_LEVEL` is on does the tree set C++20, unity builds, `ENABLE_PCH`, ccache, ECM, the KDE
  settings, `BUILD_TESTING` (default `OFF`), `QT_NO_CAST_FROM_ASCII` and clang-format. As a subproject the app's
  settings are in force. The Qt lookups and `cmake/PhosphorDependencies.cmake` run in both cases.
- `PHOSPHOR_LIBS_CMAKE_DIR` names this tree's `cmake/`, so consumers reach the helpers by name: `PhosphorTestIsolation`
  (private D-Bus and XDG per test) and `PhosphorTestPch` (one PCH for all test targets, `phosphor_share_test_pch()`). Tests here include the isolation module by the relative
  path `../../../cmake/`, with a no-op stand-in when it is missing.
- An app sets `PHOSPHOR_EMBED_APP` to its name before it adds the tree, and names its programs and plugins with
  `phosphor_install_embedded(FOR ...)`. The install then holds only the libraries those link, with the plugins,
  notices and data of their directories, in the app's own directories (README, "Use from an app"). Every install rule
  goes through the functions of `cmake/PhosphorSuite.cmake` (`phosphor_install_targets`, `_devel`, `_qt_plugin`,
  `_notice`, `_app_data`), never a bare `install()`, or the embedded install misses or leaks a file. A plugin, notice
  or data file goes with the libraries of the directory that registers it.
- `PHOSPHOR_LIBS_QT=OFF` builds only the libraries without Qt (`phosphor-channel`), for a program with no Qt.
- `PHOSPHOR_ANIMATION_QUICK` is forced `ON`, because the `org.phosphor.animation` plugin needs `QtQuickClock`.
- The tests build only in this repository's own build (`PHOSPHOR_LIBS_TESTS`), never in an app or the workspace
  superbuild. Each library gates its `tests/` on that switch or on being configured on its own. A new library uses the
  same gate, not `BUILD_TESTING`.
- With the tests on, the tree fetches the pinned phosphor-shader-packs, whose `packs/surface/` the surface tests read as
  `PHOSPHOR_SURFACE_PACKS_DIR`.

## Where things are

| Library | What it holds |
| --- | --- |
| `phosphor-animation` | Motion runtime, curves, the `org.phosphor.animation` QML module, animation shaders |
| `phosphor-audio` | Audio spectrum provider (CAVA backend) |
| `phosphor-channel` | Ordered byte frames between two processes with backpressure (shared-memory ring, stream), no Qt |
| `phosphor-compositor` | Compositor-plugin SDK (`ICompositorBridge`, shared types) |
| `phosphor-config` | Schema-driven config store, pluggable backends (JSON), migration runner |
| `phosphor-control` | Qt/QML/Kirigami settings-app framework (`org.phosphor.control`) |
| `phosphor-dbus` | Service-agnostic D-Bus client helpers |
| `phosphor-fsloader` | Watched-directory loader scaffolding with live reload |
| `phosphor-geometry` | Pure geometry math, Qt Core only |
| `phosphor-identity` | Composite window id (`appId\|uuid`) and app-id matching, header-only |
| `phosphor-ipc` | JSON-over-Unix-socket `IpcRouter` and `IpcClient`, `Phosphor.Ipc` QML type |
| `phosphor-layer` | wlr-layer-shell surface lifecycle |
| `phosphor-layout-api` | Shared layout contract (`LayoutPreview`, `ILayoutSource`, layout-file keys) |
| `phosphor-mcp` | Model Context Protocol server over stdio |
| `phosphor-mcp-ipc` | MCP server for the phosphor-ipc calls that a manifest lists, and its program |
| `phosphor-overlay` | Per-screen layer-shell host and slot mechanism for overlays |
| `phosphor-paths` | Where every Phosphor app's files live (the `phosphor-works` folder, app dirs) |
| `phosphor-pointer` | Pointer-shader packs (contract, effect, registry, `PointerHistory`) |
| `phosphor-protocol` | D-Bus wire types and service constants |
| `phosphor-registry` | Generic `Registry<T>`, factory interfaces, plugin and metadata loaders |
| `phosphor-rendering` | Shader rendering through Qt RHI |
| `phosphor-rules` | Window and context rule engine (`MatchExpression`, `RuleEvaluator`) |
| `phosphor-screens` | Screen topology and virtual-screen subdivision |
| `phosphor-scripting` | Embedded Luau host (VM, sandbox, watchdog, marshalling) |
| `phosphor-service-idle` | ext-idle-notify-v1 idle monitoring and inhibition |
| `phosphor-shaders` | Shader-domain primitives (`BaseUniforms`, `IUniformExtension`, `ShaderRegistry`) |
| `phosphor-shell-patterns` | UI-pattern recipes on `PhosphorLayer::Role` |
| `phosphor-shortcuts` | Global shortcut backends (KGlobalAccel, portal, D-Bus trigger) and registry |
| `phosphor-surface` | Surface-shader packs (contract, effect, registry, pack location) |
| `phosphor-surface-quick` | Qt Quick consumer of surface packs (`SurfaceShaderItem`, `org.phosphor.surface`) |
| `phosphor-surfaces` | Managed layer-shell surface lifecycle (keep-alive, scopes) |
| `phosphor-wayland` | Layer-shell QPA plugin and `LayerSurface` |
