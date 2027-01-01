# Rune Engine — Developer Hub

Central entry point for building, understanding and extending Rune Engine. Every guide linked here is intended to match the checked-in implementation; update the relevant guide when behavior changes.

## Quick Start

### Windows (Visual Studio / MSVC)

```powershell
# From the repository root. The workspace uses the MSVC v145 toolset.
git submodule update --init --recursive

Vendor\Binaries\Premake\Windows\premake5.exe vs2022 --file=Build-Basic-Application.lua
msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64

# Launcher / editor / player entry point
.\Binaries\windows-x86_64\Debug\rune\rune.exe

# Optional: start directly in the standalone player for a project
.\Binaries\windows-x86_64\Debug\rune\rune.exe --project C:\path\to\MyProject
```

Visual Studio generation requires the **Vulkan SDK** (`VULKAN_SDK` set) and a Visual Studio installation providing the C++ desktop workload and the toolset configured in `Build-Basic-Application.lua`.

### Linux (GNU Make, clang or gcc)

```bash
# Debian/Ubuntu dependencies
sudo apt-get install -y clang g++ make libx11-dev libxrandr-dev libxinerama-dev \
  libxcursor-dev libxi-dev libxext-dev libvulkan-dev vulkan-tools zenity

git submodule update --init --recursive
chmod +x Vendor/Binaries/Premake/Linux/premake5   # if the checkout dropped its execute bit
Vendor/Binaries/Premake/Linux/premake5 --cc=clang --file=Build-Basic-Application.lua gmake2

# Build engine, editor and player into Binaries/linux-x86_64/Debug
make -C build/gmake2 config=debug

# Run
./Binaries/linux-x86_64/Debug/rune/rune
```

The Linux folder picker tries GTK 3 (`GtkFileChooserNative`) first via runtime `dlopen`, then falls back to `zenity`, `kdialog` or `yad`. Install `libgtk-3-0` or at least one helper to ensure a picker backend is available. A Vulkan driver/ICD is required at runtime.

### First Editor Session

1. Start `rune.exe`. The **Rune Engine Launcher** opens.
2. Create a project under a name and location (default location: `~/RuneProjects`), or open an existing folder containing `project.rune`.
3. The editor opens with the starter scene. Add models from the **Asset Drawer**, select entities in the **Scene Graph**, and edit them in the **Inspector**.
4. To add C++ gameplay, open **Script Editor**, switch to **C++ Gameplay**, edit `Source/Gameplay.cpp`, and press **Build Gameplay**. The module is written to `<project>/Build/` and hot-reloaded by the editor.
5. Press **Play** in the viewport to run physics, animations, Lua/graph scripts and native behaviors; **Stop** restores the pre-play scene snapshot.

## Project Overview

Rune Engine is a Vulkan game engine and editor designed for games, animation tools and simulations. It compiles the engine into a shared library and keeps user projects as self-contained folders outside the engine repository.

```text
Rune-Engine/
  Core/                shared engine library: Core.dll / Core.lib (Windows), libCore.so (Linux)
    Source/            cross-platform core: Application, Window, Layer, events, logging, platform helpers
    Platform/Client/   client systems: renderer, ECS/scene, assets, physics, animation, GUI, scripting
    Platform/Server/   reserved headless-server code
  Client/              rune executable sources: launcher, editor and player (links Core)
  Server/              headless server target (currently a stub)
  Shaders/             GLSL sources and precompiled .spv modules
  Vendor/              bundled third-party libraries
  docs/                design docs, subsystem guides and Doxygen config
```

| Component | Location | Purpose |
|-----------|----------|---------|
| Core | `Core/` | Shared engine library: application/window/layer, Vulkan renderer, ECS/scene, assets, physics, scripting, GUI |
| rune | `Client/` | Single launcher/editor/player executable linking Core |
| Server | `Server/` + `Core/Platform/Server/` | Headless target placeholder; not yet implemented |
| Shaders | `Shaders/` | GLSL shader sources plus checked-in compiled `.spv` binaries copied beside `rune` |
| BuildScripts | `BuildScripts/` | Premake setup scripts, Linux setup, MSVC export generation |

The engine is compiled once into a shared library under `Binaries/<platform>/<Config>/Core/`. `rune` links the engine import library and receives `Core.dll` next to the executable; on Linux it links `libCore.so`. Windows export tables are generated pre-link by `BuildScripts/Generate-MsvcExports.ps1` and include engine `Rune` APIs plus bundled ImGui, ImGuizmo, TextEditor, GLFW, Jolt and Lua symbols.

## Build Commands

### Application Workspace

```powershell
# Windows (from repo root)
Vendor\Binaries\Premake\Windows\premake5.exe vs2022 --file=Build-Basic-Application.lua
msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64
```

```bash
# Linux (from repo root)
Vendor/Binaries/Premake/Linux/premake5 --cc=clang --file=Build-Basic-Application.lua gmake2
make -C build/gmake2 config=debug
```

Configurations are `Debug`, `Release` and `Dist`. Outputs go to `Binaries/<system>-x86_64/<Config>/` (`Core/` for the engine library, `rune/` for the executable); shader `.spv` files are copied into `<Config>/rune/Shaders/`. Generated solutions, Makefiles, object files and binaries are gitignored.

### Server Workspace

```powershell
Vendor\Binaries\Premake\Windows\premake5.exe vs2022 --file=Build-Basic-Server.lua
```

```bash
Vendor/Binaries/Premake/Linux/premake5 --cc=clang --file=Build-Basic-Server.lua gmake2
# Makefiles are generated under build/gmake2-server
```

The server workspace builds `Core-Headless` (static library) plus `Server`, but the server source is a placeholder; see [NETWORKING.md](docs/design/NETWORKING.md).

### Project Gameplay Module

Native C++ gameplay is project-scoped. Project source lives under `<project>/Source/`; `Script Editor > C++ Gameplay > Build Gameplay` compiles all `.cpp`/`.cc`/`.cxx` files there into:

- Windows: `<project>/Build/Gameplay.dll` (plus `Gameplay.lib` import library)
- Linux: `<project>/Build/libGameplay.so`

The module is compiled against engine include directories and linked against `Core.lib`/`Core.dll` or `libCore.so`, plus Vulkan. The engine and its binaries stay in the engine repository; no engine files are copied into projects. `GameplayModule` loads the module and hot-reloads it when the binary changes. See [docs/SCRIPTING.md](docs/SCRIPTING.md) for the C ABI and build details.

## Architecture at a Glance

- **Core library** — `Application` owns the `Renderer`, asset registry and window list; each `Window` owns a GLFW/Vulkan surface, swapchain, ImGui context and ordered `Layer` stack.
- **Client modes** — one `rune` executable selects its mode from arguments/presence of `project.rune`: launcher (`LauncherLayer`), editor (`ClientLayer`), or standalone player (`GameLayer`).
- **Editor** — ImGui docking layout with Scene Graph, Viewport, Inspector, Physics, Console, Asset Drawer, Script Editor and Node Editor, organized into `Scene` and `Animation` workspaces.
- **Data** — sparse-set ECS registry and `Scene` hierarchy; readable text serialization (`RuneScene 1`); JSON/comment node-graph headers; `RuneProject 1` project manifest with asset remapping.
- **Rendering** — client-only Vulkan renderer: offscreen viewport target, directional shadow map, depth prepass, SSAO, sky/IBL, opaque lit pass (`Unlit`, `Lambert`, `Blinn-Phong`, `PBR`, `Full BSDF`), optional screen-space GI/reflections, transparent/transmissive pass with refraction snapshots, and physics debug wireframes.
- **Physics** — Jolt Physics wrapper (`PhysicsWorld`) mapping ECS rigid bodies, compound entity colliders, per-bone colliders, constraints and ragdolls into a fixed-step simulation.
- **Scripting** — Lua 5.4 via sol2 for hand-written scripts and generated node graphs; native C++ gameplay modules loaded through a pure C ABI; both are hot-reloadable and share the same entities/transforms during Play.

Detailed subsystem docs:

| Document | Purpose | Status |
|----------|---------|--------|
| [docs/design/ARCHITECTURE.md](docs/design/ARCHITECTURE.md) | Module boundaries, startup paths, frame/update order, Play/Stop | Current |
| [docs/design/RENDERING.md](docs/design/RENDERING.md) | Render passes, lighting methods, materials, effects, debug overlays | Current |
| [docs/design/PHYSICS.md](docs/design/PHYSICS.md) | Bodies, colliders, constraints, ragdolls, stepping and editor tools | Current |
| [docs/design/ASSET_PIPELINE.md](docs/design/ASSET_PIPELINE.md) | Import, caching, GPU upload, hot reload, skeletons/animation, remapping | Current |
| [docs/design/ECS.md](docs/design/ECS.md) | Registry, all components, hierarchy, scene serialization | Current |
| [docs/design/NETWORKING.md](docs/design/NETWORKING.md) | Current stub status and planned P2P architecture | Planned / stub |

## Projects and Launcher

Editor data lives outside the engine repository. Creating a project generates a self-contained tree:

```text
MyProject/
  project.rune          # manifest: name, scene, window settings, asset table, skeleton edits
  Scenes/
    scene.rune          # main scene (RuneScene 1 text format)
  Source/
    Gameplay.cpp        # starter project-scoped C++ gameplay module
  Assets/
    Models/             # .glb/.gltf and sidecar files
    Textures/           # standalone .png/.jpg/.jpeg/.tga/.bmp files
    Scripts/            # Lua and node-graph .lua files
  Layouts/
    imgui.ini           # ImGui window/docking state
    imgui.layouts       # named editor workspaces (docking IDs + panel visibility)
    imgui.theme         # editor palette and style
  Build/                # generated gameplay module (Gameplay.dll / libGameplay.so)
```

- `rune.exe --project <folder>` opens the standalone player for any project folder. A shipped project with `project.rune` next to `rune.exe` starts directly as a player.
- Launcher **Open Project** validates `project.rune` and the manifest's scene path; **Create Project** writes the starter scene, gameplay source and folder layout.
- The editor **File** menu keeps New Scene, Open Project, Save Project, Save Project As and Exit scoped to the active project. Switching projects swaps the asset root, loaded scripts and layout files.
- `ProjectSave` writes only scene-referenced models and textures (plus all loaded scripts), copies required source files/sidecars into `Assets/`, records ownership so scene asset IDs can be remapped on load, and persists skeleton bone reparent edits.
- Legacy projects with `scene.rune` at the project root and assets directly under `Assets/` still load because the scene path and asset paths come from `project.rune`.

Full format and save/load details are in [docs/PROJECTS.md](docs/PROJECTS.md).

## Editor

- **Menus** — **File** (New Scene, Open, Save, Save As, Exit), **Edit** (Undo/Redo, Theme palette/style/custom colors, Gameplay Source), **View** (panel toggles, gizmo, camera actions, reset layout), **Renderer** (lighting method, Full BSDF toggle, Global Illumination/SSR+SSGI, Physics Debug settings, pipeline status).
- **Workspaces** — A ribbon switches between the default **Scene** workspace and the **Animation** workspace. Each stores its own dock ID and panel visibility mask and can be reset independently. Layout and theme persist under `<project>/Layouts/`.
- **Panels** — Scene Graph, Viewport, Inspector, Physics, Console, Asset Drawer, Script Editor, Node Editor.
- **Scene Graph** — entity creation/deletion (rename in the Inspector); add Mesh, Light, Camera, Collider, Constraint, Script or Native Behavior; drag-and-drop reparenting; entity/collider/bone drags onto other endpoints to create constraints; bone reparenting (persisted in `project.rune`).
- **Viewport** — offscreen scene render displayed in ImGui; MMB orbit, Shift+MMB pan, wheel zoom, Numpad views, F/Home/Numpad `.` frame; W/E/R gizmo tools; Play/Stop.
- **Play/Stop** — Play snapshots the scene (also used by undo/redo), switches to the active scene camera, resets animation time, runs Lua, C++ gameplay and Jolt physics, and hides the gizmo. Stop tears down scripts/behaviors, restores the snapshot and selection, rebuilds physics and returns to the editor camera.

Detailed controls and workflows are in [docs/EDITOR.md](docs/EDITOR.md).

## Scripting Summary

- **Lua** — scripts under `<project>/Assets/Scripts` attached through `ScriptComponent::Scripts`. `LuaScriptRuntime` exposes the `rune` library (`log`, `warn`, `error`, `get/setPosition`, `get/setRotation`, `get/setScale`, `findEntity`, `getTime`, `getDeltaTime`) and calls `onStart(self)`, `onUpdate(self, dt)`, `onDestroy(self)`. File changes detected by stamp/size/source hash recompile and restart the script; a compile error logs and keeps the last good version running.
- **Node graphs** — authoring format stored inside a `.lua` file as a JSON comment header (`-- RUNE_NODE_GRAPH_BEGIN` … `-- RUNE_NODE_GRAPH_END`) followed by generated Lua. Nodes: `On Start`, `On Update`, `On Destroy`, `Log`, `Translate`, `Rotate`, `Set Position`, `Set Rotation`, `Set Scale`, `Branch`, `Number`, `Vector`. Graph edits auto-generate and save the Lua. Graphs execute through the same Lua runtime/hot reload; there is no separate graph VM.
- **C++ gameplay** — `<project>/Source/` compiles to `Gameplay.dll`/`libGameplay.so`. The module exports `RuneGameplayEntry` and returns `RuneGameplayModule`; entities attach named behaviors via `ScriptComponent::Behaviors`. The host ABI (`GameplayApi.h`) currently exposes logging, transform get/set, entity lookup by name and Play time. The loader hot-reloads changed modules by copying to a temp file and swapping after validation.
- **Relationship** — Lua/graph scripts and native behaviors run on the same entities and share transforms. During Play, Lua updates first, then the gameplay module, then physics. There is no Lua/graph bridge to C++ behaviors (and no Lua-callable graph/script invoke API); see [docs/SCRIPTING.md](docs/SCRIPTING.md) for details and limitations.

## Physics and Rendering Summary

- **Physics** — Jolt Physics, fixed timestep (default 1/60 s, max 4 substeps, clamp 1/240–0.1 s, 1–16 substeps). Rigid bodies can be Static, Kinematic or Dynamic with compound box/sphere/capsule entity colliders and per-bone colliders. Constraints: Fixed, Point, Hinge, Slider, Swing Twist. Bone colliders follow animation kinematically, or simulate dynamically as a ragdoll (volume-distributed mass, skeleton pose write-back). Physics panel controls gravity, timestep, substeps, pause and single-frame stepping.
- **Rendering** — five lighting methods bound as pipelines over shared render passes: `Unlit`, `Lambert`, `Blinn-Phong`, `PBR`, `Full BSDF`. Full BSDF supports glTF `KHR_materials_*` factors and 19 texture slots (base color, metallic-roughness, normal, emissive, occlusion, specular, specular color, clearcoat + roughness + normal, sheen color + roughness, anisotropy, transmission, thickness, diffuse transmission + color, iridescence, iridescence thickness), texture transforms and second UV set. Shadows, SSAO, sky/IBL, SSGI/SSR and refraction are described in [docs/design/RENDERING.md](docs/design/RENDERING.md).

## Tooling Reference

| Tool | Config/File | Purpose |
|------|-------------|---------|
| Editor config | `.editorconfig` | Cross-editor indentation and line endings |
| clang-format | `.clang-format` | C++ formatting rules |
| Premake | `Build-Basic-Application.lua`, `Build-Basic-Server.lua` | Windows/Linux project generation |
| Doxygen | `docs/API/Doxyfile` | C++ API reference generator |
| GitHub Actions | `.github/workflows/build.yml` | Windows MSBuild and Linux Make builds |
| Setup scripts | `BuildScripts/Setup-Windows.bat`, `BuildScripts/Setup-Linux.sh` | Run from `BuildScripts/` to generate both workspaces with bundled Premake |

## Quick Commands

```bash
# Format C++ sources
find Core Client Server -name "*.cpp" -o -name "*.h" | xargs clang-format -i

# Generate API docs (output: docs/API/output/html/index.html)
cd docs/API && doxygen Doxyfile
```

## Documentation

| Document | Purpose |
|----------|---------|
| [docs/BUILDING.md](docs/BUILDING.md) | Build prerequisites, workspace commands, outputs, CI and gameplay builds |
| [docs/PROJECTS.md](docs/PROJECTS.md) | Project tree, manifest and scene formats, save/load and remapping |
| [docs/EDITOR.md](docs/EDITOR.md) | Launcher, menus, panels, workspaces, shortcuts, Play/Stop and authoring flows |
| [docs/SCRIPTING.md](docs/SCRIPTING.md) | Lua API/lifecycle, node graph format/codegen, C++ gameplay ABI and builds |
| [docs/design/ARCHITECTURE.md](docs/design/ARCHITECTURE.md) | System architecture and frame flow |
| [docs/design/RENDERING.md](docs/design/RENDERING.md) | Renderer passes, lighting, materials and debug drawing |
| [docs/design/PHYSICS.md](docs/design/PHYSICS.md) | Jolt integration, colliders, constraints and ragdolls |
| [docs/design/ASSET_PIPELINE.md](docs/design/ASSET_PIPELINE.md) | Asset import, caching, hot reload and project remapping |
| [docs/design/ECS.md](docs/design/ECS.md) | ECS registry, components, scene and serialization |
| [docs/design/NETWORKING.md](docs/design/NETWORKING.md) | Networking status and planned P2P design |
| [docs/API/README.md](docs/API/README.md) | Doxygen usage and API docs overview |

---

*Last updated: 2026-12-27*
