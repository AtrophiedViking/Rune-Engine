# Architecture Overview

This document describes how Rune Engine is structured: module boundaries, startup modes, the frame loop, update ordering, and subsystem ownership. Subsystem details are linked from the relevant sections and from [HUB.md](../../HUB.md).

## Guiding Principles

- **One engine library (`Core`)** contains both generic core code and client engine systems. `Client` is a thin launcher/editor/player executable that links `Core`.
- **Projects are external data.** User scenes, assets, scripts, layouts and gameplay sources live in project folders outside the engine repository. No engine files are copied into projects.
- **Authoring data vs runtime.** Node graphs are an authoring front-end that generates Lua; there is no separate graph VM. Lua and C++ gameplay share the scene but have separate runtimes.
- **Main-thread ownership of GPU/ECS/UI state.** Asset uploads, ECS mutation, Vulkan command recording, ImGui and script callbacks happen on the main thread. Background workers only parse files or compile gameplay; uploads are pumped on the main thread.
- **Platform specifics are isolated** in `Core/Source/Platform/RunePlatform.*` and `Core/Platform/Client/Platform/FileDialog.cpp`.

## System Diagram

```text
                       ┌──────────────────────────────────────────────┐
                       │                  Client.exe                  │
                       │  LauncherLayer / ClientLayer / GameLayer     │
                       └───────────────┬──────────────────────────────┘
                                       │ links Core.lib / libCore.so
┌──────────────────────────────────────┴──────────────────────────────────────┐
│                                 Core shared library                         │
│                                                                             │
│  Application ── owns ── Renderer (Vulkan)                                   │
│      │                ├─ AssetRegistry (models/textures/scripts, Pump)      │
│      │                └─ Window list                                        │
│      └─ Window ── GLFW/Vulkan surface + Swapchain + ImGui + Layer stack     │
│                                                                             │
│  Client subsystems:                                                         │
│    ECS / Scene / serialization ── TransformUtils ── AnimationSampler        │
│    ViewportRenderer + LightingPipeline + ColliderRenderer + Shaders         │
│    PhysicsWorld (Jolt)                                                      │
│    LuaScriptRuntime (Lua 5.4 + sol2)   GameplayModule (C ABI DL loader)     │
│    Gui / GuiInput / Panels support    ProjectFile / GameplayBuild           │
└─────────────────────────────────────────────────────────────────────────────┘
                                       │
        ┌──────────────────────────────┼──────────────────────────────┐
        ▼                              ▼                              ▼
 <project>/Assets/...          <project>/Build/Gameplay.dll    <project>/Layouts/...
 scenes + scripts + models     or libGameplay.so (optional)     imgui.ini/layouts/theme
```

## Module Boundaries

| Module | Kind | Sources | Responsibility |
|--------|------|---------|----------------|
| `Core` | Shared library (`Core.dll`/`Core.lib`, `libCore.so`) | `Core/Source/**`, `Core/Platform/Client/**`, bundled vendor code | Application/window/layer/events/logger, platform helpers, Vulkan renderer, ECS/scene, assets, animation, physics, GUI, scripting, project manifest/build helpers |
| `Client` | Executable | `Client/Source/**` | Launcher, editor panels, player layer, editor integration and UI logic |
| `Core-Headless` | Static library | `Core/Source/**`, `Core/Platform/Server/**` | Reserved headless core for the server workspace |
| `Server` | Executable (stub) | `Server/Source/**` | Placeholder; no entry point or networking yet |
| Project gameplay | Runtime-loaded shared library | `<project>/Source/**.cpp` | Project-specific native behaviors, compiled by `GameplayBuild` and loaded by `GameplayModule` |

Dependencies between engine modules are compiled into `Core` rather than separate DLLs: fastgltf/simdjson, Jolt Physics, GLFW, ImGui + backends, ImGuizmo, TextEditor, Lua 5.4 and sol2. `Core` on Windows uses a generated `.def` file (`BuildScripts/Generate-MsvcExports.ps1`) to export Rune APIs and bundled symbols; `Client` and project gameplay modules link/import them through `Core`.

## Startup Modes

`Client/Source/Main.cpp` decides the mode before creating `Application`:

```text
Client.exe [--project <folder>]
  │
  ├─ --project <folder> given, or project.rune next to executable?
  │     └─ read manifest; configure window from project.rune (docking off,
  │        no layout file); create Window; PushLayer<GameLayer>(folder)
  │        └─ standalone player
  │
  └─ otherwise
        └─ create launcher window (820×540, title "Rune Engine Launcher");
           PushLayer<LauncherLayer>()
           └─ launcher creates an editor window and PushLayer<ClientLayer>(folder),
              then closes the launcher window itself
```

- **Launcher mode** (`LauncherLayer`): open/create project, then open a new `1600×900` editor window titled `Rune Engine - <name>`. The launcher requests its own window close after pushing the editor layer.
- **Editor mode** (`ClientLayer`): owns editor state, panels, gizmo, undo/redo, layouts, Script Editor and Node Editor. It loads the project lazily/at construction and sets up an independent `ViewportRenderer`, `PhysicsWorld`, `LuaScriptRuntime` and `GameplayModule`.
- **Player mode** (`GameLayer`): loads the project synchronously (`ProjectLoad`), disables asset hot reload, initializes physics/Lua/gameplay, immediately begins the Play session, and renders full-window. Escape or closing the window exits.
- **Menu layer**: `ClientLayer` can open an additional `MenuLayer` window on Escape (800×500) for in-editor menu actions; windows are tracked by `Application`.

Shipped projects launch directly into player mode when `project.rune` sits next to `Client.exe`.

## Application and Frame Loop

`Rune::Application` is a process-wide singleton created in `main`. It initializes the Vulkan `Renderer` and `AssetRegistry` and owns all `Window`s (shared pointers). `Application::Run` executes:

1. **Poll events** (`glfwPollEvents`) and process deferred window closes (destroy GLFW/Vulkan window resources, remove it; stop when no windows remain).
2. **Compute frame delta** from `Application::TimeGet()`, clamped to `[0.001, 0.1]` seconds.
3. **Pump assets** — `AssetRegistry::Pump()` completes ready async model parses and uploads GPU resources on the main thread, then checks asset hot reload.
4. **Per window**:
   - `Window::OnUpdate(dt)`:
     - `Gui::BeginFrame` (GLFW/Vulkan ImGui backends)
     - every layer's `OnUpdate(dt)`
     - every layer's `OnImGuiRender()` (editor UI, or player overlay/view)
   - `Window::OnRender()` → every layer's `OnRender()` (reserved)
   - `Window::Update()`:
     - ImGui `EndFrame` and platform window rendering
     - swapchain `Prepare()` / `Present()`: the swapchain records the frame and invokes each layer's `OnRenderCommandBuffer(commandBuffer)` so layers can record scene rendering before the swapchain image is presented
5. If all windows are minimized, wait for events with a short timeout; repeat until stopped; `vkDeviceWaitIdle` before exit.

Events from GLFW (keys, mouse, window events) are translated to `Rune::Event` objects and dispatched through `Window::RaiseEvent`. If ImGui wants keyboard/mouse capture for that event type, the event is suppressed for layers. Otherwise, events reach an optional callback and then the layer stack in **reverse order** (topmost layer first) until a layer marks the event handled.

Each `Window` owns its own ImGui context, GLFW handle, Vulkan surface, swapchain and `Gui`; a process can have multiple windows (for example launcher + editor window during the handoff, or MenuLayer). All windows share the application's `Renderer` and `AssetRegistry`.

## Layer Stacks

| Layer | Used By | Key Responsibilities |
|-------|---------|----------------------|
| `LauncherLayer` | Launcher window | Project path/name inputs, folder picker, create/open project, error display, open editor window |
| `ClientLayer` | Editor window | Editor state/panels, scene/asset/layout load/save, workspace layouts, selection, undo/redo, Play/Stop, viewport rendering, scripts, physics authoring |
| `GameLayer` | Player window | Project load, viewport render to scene camera, Lua/gameplay/physics update, load-error overlay, Escape-to-exit |
| `MenuLayer` | Editor auxiliary window | In-editor menu overlay opened from `ClientLayer` (Escape) |

`Layer` has `OnAttach`, `OnDetach`, `OnUpdate(float)`, `OnEvent(Event&)`, `OnRender()`, `OnRenderCommandBuffer(VkCommandBuffer)`, and `OnImGuiRender()`.

## Update Ordering

### Editor (`ClientLayer::OnUpdate`)

1. Advance editor UI time and pump `AssetDrawer` work (rescan/load model requests, pending model adds).
2. Advance skeletal animation time for entities whose `AnimationComponent` is playing:
   - Look up model and clip (component clip or model's primary clip).
   - Add `dt * Speed`; loop/wrap with `fmod` or clamp to clip duration.
   - This happens before scripts/physics so bone colliders and constraints see the current pose.
3. If playing:
   - `LuaScriptRuntime::Update(scene, dt)` — Lua/graph scripts.
   - `GameplayModule::Update(dt)` — module hot reload check, module `Update`, behavior reconciliation, behavior `OnUpdate`.
   - If physics is paused, reset the accumulator; otherwise `PhysicsWorld::Step(scene, dt)`.
4. If stopped:
   - Accumulate time and poll `GameplayModule::PollHotReload()` every 0.5 s.
5. ImGui (`OnImGuiRender`) handles shortcuts, menu bar, workspace ribbon, docking, panels, history tracking and selection validation. Command buffer rendering (`OnRenderCommandBuffer`) draws the offscreen viewport with the editor camera (or scene camera during Play).

### Player (`GameLayer::OnUpdate`)

1. Advance skeletal animation time (same logic as editor).
2. `LuaScriptRuntime::Update`.
3. `GameplayModule::Update`.
4. `PhysicsWorld::Step`.
5. Render to the full-window viewport using `ViewportRenderer::SceneCameraGet`.

In both modes, `PhysicsWorld::Step` runs after script/behavior updates; dynamic bodies' Jolt poses are written back into ECS `TransformComponent` at the end of the step.

### Play/Stop Lifecycle

- **Play** captures `SceneSnapshot` (scene text + selected entity), resets playing animations to time 0, starts Lua/gameplay sessions, rebuilds Jolt bodies from ECS, and switches viewport camera/gizmo behavior.
- **Stop** calls `EndPlay` on Lua/gameplay (emitting `onDestroy`), loads the snapshot back with entity ID remapping, clears physics selection, exits Play, rebuilds physics, and restores the editor camera.
- **Undo/redo** uses the same snapshot mechanism (captured scene text) outside Play, followed by a physics rebuild.

## Subsystem Ownership

| Subsystem | Owner | Key Types / Files |
|-----------|-------|-------------------|
| Application lifecycle | `Application` (singleton) | `Core/Platform/Client/Application-Client.*`, `Core/Source/Application.h` |
| Windowing / input / ImGui host | `Window`, `Gui`, `GuiInput` | `Core/Platform/Client/Window.*`, `Window`, `GUI/*` |
| Vulkan core | `Renderer` (singleton via Application) | `Core/Platform/Client/Renderer/*` |
| Offscreen scene rendering | Per-layer `ViewportRenderer` | `Renderer/Core/ViewportRenderer.*`, `LightingPipeline.*`, `ColliderRenderer.*`, `Shaders/*.glsl` |
| ECS / Scene | `ClientLayer` / `GameLayer` own a `Scene` | `Core/Platform/Client/ECS/*` |
| Assets | `Application` owns one `AssetRegistry`; `ViewportRenderer` reads it | `Core/Platform/Client/Assets/*` |
| Animation | `AnimationSampler`; time advanced by editor/player layer | `Core/Platform/Client/Animation/*` |
| Physics | Per-layer `PhysicsWorld` | `Core/Platform/Client/Physics/*` |
| Lua + node graphs | Per-layer `LuaScriptRuntime`; graph storage/codegen in `ScriptAsset` | `Core/Platform/Client/Scripting/LuaScriptRuntime.*`, `ScriptAsset.*` |
| Native gameplay | Per-layer `GameplayModule`; project builds via `GameplayBuild` | `Core/Platform/Client/Scripting/Gameplay*` |
| Project packaging | `ProjectFile` | `Core/Platform/Client/Assets/ProjectFile.*` |
| Editor panels | `ClientLayer` + `Client/Source/Editor/*`, `Client/Source/Panels/*` | Scene Graph, Inspector, Viewport, Workspace, Physics editor, scripts, node editor, asset drawer, console |

## Threading Model

| Work | Thread | Notes |
|------|--------|-------|
| ECS, scene, physics step, Lua, gameplay callbacks, ImGui, Vulkan command recording | Main thread | No locking required inside these systems; callbacks are not thread-safe. |
| Model parse (`GLBLoadModel`) | Worker via `std::async` inside `AssetRegistry` | Produces CPU-side `LoadedModel`; GPU upload happens later in `AssetRegistry::Pump` on the main thread. |
| GPU upload / texture reload | Main thread | Reload paths call `vkDeviceWaitIdle` before destroying/replacing resources. |
| Gameplay C++ compilation | Background subprocess (`std::async` running cmd/sh) | Polled by the Script Editor; module binary changes are then picked up by `GameplayModule` on the main thread. |
| Jolt simulation | Jolt job system threads | Configured inside `PhysicsWorld` (`hardware_concurrency()-1` workers); `PhysicsSystem.Update` is invoked on the main thread. |

## Platform Abstraction and Cross-Platform Builds

- `Rune::Platform` (`Core/Source/Platform/RunePlatform.*`) provides platform name, executable path/directory, user home, shared-library naming (`.dll`/`lib*.so`), extension checks and repository-root discovery. `FileSystem` delegates executable-path helpers to it.
- `Core/Platform/Client/Platform/FileDialog.cpp` implements a native folder picker:
  - Windows: standard Windows folder dialog.
  - Linux: GTK 3 `GtkFileChooserNative` loaded at runtime with `dlopen`, then fallbacks to `zenity`, `kdialog` and `yad`; warns if none is available.
- Gameplay modules use `LoadLibraryW`/`GetProcAddress` on Windows and `dlopen`/`dlsym` on Linux, with platform-specific shared-library filenames from `Rune::Platform`.
- Premake filters define `PLATFORM_WINDOWS` or `PLATFORM_LINUX`, select GLFW backends (Win32/WGL or X11/GLX), Vulkan link names (`vulkan-1`/`vulkan`), DLL copy/rpath conventions and Linux `-fPIC -pthread`. See [BUILDING.md](../BUILDING.md).
- CI builds Windows (MSBuild) and Linux (clang + GNU Make) for every push/PR to `main`/`develop`.

## Extension Points

- **New component:** add a struct to `ECS/Components.h`; implement any runtime behavior in renderer/physics/scripts; update `Scene::SaveToString`/`LoadFromString`; update Inspector/Scene Graph editors; consider undo snapshot capture (automatic because it serializes the scene), Play snapshot restore, and project remapping if it stores `AssetId`s.
- **New scene record:** extend `Scene::SaveToString`/`LoadFromString` (and `LoadedEntity`); keep parsing tolerant of older files where possible (see optional material tail).
- **New script API:** add bindings in `LuaScriptRuntime::Impl::BindRuneLibrary`; update docs and examples. Script hot reload needs no changes if `ScriptAsset::Source` is used.
- **New native host callback:** extend `RuneGameplayHost`/`RuneGameplayModule` in `GameplayApi.h`, increment `RUNE_GAMEPLAY_ABI_VERSION`, update host callbacks in `GameplayModule.cpp` and the template; old modules will be rejected as incompatible.
- **New render pass / lighting feature:** add resources/pipelines in `ViewportRenderer`/`LightingPipeline` and shader files under `Shaders/`; compile and commit `.spv` files. Avoid per-frame heap allocation in draw collection where possible.
- **New asset type:** add data to `AssetTypes.h`, loading/upload to `AssetRegistry`, remapping/packaging in `ProjectFile` and UI in `AssetDrawerPanel`.

## Architectural Constraints and Known Gaps

- **Networking** is not implemented; the `Server` target is a stub. See [NETWORKING.md](NETWORKING.md).
- **No Lua ⇄ C++ bridge.** Lua/graph scripts and native behaviors share the scene but cannot invoke each other; see [SCRIPTING.md](../SCRIPTING.md).
- **No automated test target** is checked in. Verification is build-based plus manual editor/player checks.
- **Asset IDs are session-local** and remapped through the project manifest; they are not global/stable persistent IDs.
- **Play/Stop restores by serializing the scene**, so runtime-only data not present in the scene format (for example `BoneOverrides`) is discarded on Stop.
- **One process-global Application/AssetRegistry**; a single Client process runs the launcher/editor/player modes, not multiple independent editor projects simultaneously.
- **Physics world settings** (gravity, fixed timestep, substeps) and debug visualization settings are runtime/editor-session state, not stored in `project.rune` or `scene.rune`. See [PHYSICS.md](PHYSICS.md).

---

*Last updated: 2026-12-27*
