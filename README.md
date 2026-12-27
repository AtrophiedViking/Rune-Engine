# Rune Engine

Rune Engine is a Vulkan-based game engine, editor and runtime written in modern C++. It targets Windows and Linux and is organized around a shared engine library (`Core`) with a single `Client` executable that serves as launcher, editor and standalone player.

## Highlights

- **Rendering** — Vulkan renderer with PBR and Full BSDF material pipelines, directional shadows, sky/IBL environment lighting, SSAO, screen-space GI/reflections, alpha blending, transmissive refraction and a physics debug overlay. See [Rendering](docs/design/RENDERING.md).
- **ECS and scenes** — sparse-set entity component registry, hierarchical transforms, scene snapshots and a readable text scene format. See [ECS](docs/design/ECS.md).
- **Assets** — GLB/glTF model import with materials, textures, skeletons and animations; asynchronous loading, GPU upload on the main thread and hot reload for models, textures and scripts. See [Asset Pipeline](docs/design/ASSET_PIPELINE.md).
- **Physics** — Jolt Physics integration with static/kinematic/dynamic bodies, compound entity colliders, bone colliders, five constraint types, ragdolls and fixed-step simulation. See [Physics](docs/design/PHYSICS.md).
- **Scripting** — Lua 5.4 scripts and a visual node editor that compiles graphs to Lua, plus hot-reloadable native C++ gameplay modules with a pure C ABI. See [Scripting](docs/SCRIPTING.md).
- **Editor and projects** — self-contained project folders, launcher and standalone player, docked workspaces, layouts/themes, scene graph drag-and-drop, inspector, material editing, physics authoring and undo/redo. See [Editor](docs/EDITOR.md) and [Projects](docs/PROJECTS.md).
- **Cross-platform build** — Premake workspaces for MSVC/Visual Studio on Windows and clang/gcc GNU Make on Linux; GitHub Actions builds both platforms. See [Building](docs/BUILDING.md).

> **Status:** Editor, renderer, physics, assets, project packaging and scripting are implemented. Networking is planned; the server target is currently a stub. See [Networking](docs/design/NETWORKING.md).

## Quick Start

### Windows

```powershell
# Requires Visual Studio with the MSVC C++ toolset configured by the workspace
# (v145), and the Vulkan SDK (VULKAN_SDK set).
git submodule update --init --recursive

Vendor\Binaries\Premake\Windows\premake5.exe vs2022 --file=Build-Basic-Application.lua
msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64
.\Binaries\windows-x86_64\Debug\Client\Client.exe
```

### Linux

```bash
sudo apt-get install -y clang g++ make libx11-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libxext-dev \
  libvulkan-dev vulkan-tools zenity

git submodule update --init --recursive
chmod +x Vendor/Binaries/Premake/Linux/premake5   # if the checkout dropped its execute bit
Vendor/Binaries/Premake/Linux/premake5 --cc=clang --file=Build-Basic-Application.lua gmake2
make -C build/gmake2 config=debug
./Binaries/linux-x86_64/Debug/Client/Client
```

The launcher creates or opens a project folder. After creating a project, use **Script Editor > C++ Gameplay > Build Gameplay** to compile its native gameplay module; the editor hot-reloads it. To launch a project directly as a standalone player:

```bash
Client --project <path-to-project-folder>
```

See [Building](docs/BUILDING.md) for prerequisites, configurations, CI and gameplay-module compilation details.

## Repository Layout

| Path | Purpose |
|------|---------|
| `Core/Source/` | Shared engine core — `Application`, `Window`, `Layer`, events, logging, filesystem/platform helpers |
| `Core/Platform/Client/` | Client-only engine systems — Vulkan renderer, ECS/scene, assets, animation, physics, GUI, scripting |
| `Core/Platform/Server/` | Headless server-side code (stub) |
| `Client/` | Launcher, editor and player layers, panels and editor tools |
| `Server/` | Headless server application target (stub) |
| `Shaders/` | GLSL sources and compiled `.spv` shader modules |
| `Vendor/` | Third-party dependencies (GLFW, Jolt, fastgltf, ImGui, ImGuizmo, Lua, sol2, etc.) |
| `BuildScripts/` | Premake helpers, MSVC export generation and platform setup scripts |
| `docs/` | Design documents, subsystem guides and API documentation |
| `HUB.md` | Developer hub and documentation index |

## Documentation

| Document | Contents |
|----------|----------|
| [HUB.md](HUB.md) | Central index, quick start and developer reference |
| [docs/BUILDING.md](docs/BUILDING.md) | Windows/Linux build setup, outputs, CI and gameplay builds |
| [docs/PROJECTS.md](docs/PROJECTS.md) | Project folder layout, manifest/scene formats, saving and loading |
| [docs/EDITOR.md](docs/EDITOR.md) | Launcher, workspaces, panels, shortcuts, Play/Stop and editing workflows |
| [docs/SCRIPTING.md](docs/SCRIPTING.md) | Lua API, hot reload, node graphs, C++ gameplay ABI and build flow |
| [docs/design/ARCHITECTURE.md](docs/design/ARCHITECTURE.md) | Engine structure, module boundaries and frame flow |
| [docs/design/RENDERING.md](docs/design/RENDERING.md) | Vulkan pass structure, lighting methods, materials and debug overlays |
| [docs/design/PHYSICS.md](docs/design/PHYSICS.md) | Jolt bodies, colliders, constraints, ragdolls and editor integration |
| [docs/design/ASSET_PIPELINE.md](docs/design/ASSET_PIPELINE.md) | Import, GPU upload, hot reload, materials, skeletons and project remapping |
| [docs/design/ECS.md](docs/design/ECS.md) | Components, registry, scene hierarchy and serialization |
| [docs/design/NETWORKING.md](docs/design/NETWORKING.md) | Networking status and planned P2P design |
| [docs/API/README.md](docs/API/README.md) | Doxygen setup and API documentation guide |

## License

Third-party components under `Vendor/` retain their respective licenses. No project-level license file is currently included in the repository.
