# Rune Engine - Developer Hub

This is your central command center for the Rune Engine project. Everything you need to build, test, document, and understand the codebase lives here or is linked from here.

---

## Quick Start

### Windows (Visual Studio 2022)

```powershell
# Generate solution file
premake5 vs2022 --file=Build-Basic-Application.lua

# Open Basic-Application.sln in Visual Studio and build
# Or use MSBuild from command line:
msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64

# Run the launcher
.\Binaries\windows-x86_64\Debug\Client\Client.exe
```

### Linux (GNU Make)

```bash
# Generate makefiles
premake5 gmake2 --file=Build-Basic-Application.lua

# Build
cd build/gmake2
make CONFIG=Debug

# Run
./Binaries/linux-x64/Debug/Client
```

---

## Project Overview

**Rune Engine** is a Vulkan-based game engine with P2P networking, designed for:
- Game development
- Animation tools
- Simulation systems

### Architecture at a Glance

| Component | Location | Purpose |
|-----------|----------|---------|
| `Core/` | Shared foundation | Application, Layer, Event, Logger |
| `Core/Platform/Client/` | Client-only | Vulkan renderer, ECS, Assets, GUI, Window |
| `Core/Platform/Server/` | Server-only | Headless server stub (P2P) |
| `Client/` | Launcher app | Entry point, UI layers |
| `Shaders/` | GPU code | GLSL sources + compiled .spv |

---

## Build Commands

### Windows (Visual Studio 2022)

```powershell
# Generate solution
premake5 vs2022 --file=Build-Basic-Application.lua

# Build in VS or use MSBuild:
msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64
```

### Linux (GNU Make)

```bash
# Generate makefiles
premake5 gmake2 --file=Build-Basic-Application.lua

# Build
make -C build/gmake2 CONFIG=Debug
```

---

## Design Documents

| Document | Purpose | Status |
|----------|---------|--------|
| [ARCHITECTURE.md](docs/design/ARCHITECTURE.md) | System overview, subsystem relationships | TODO |
| [NETWORKING.md](docs/design/NETWORKING.md) | P2P architecture, GameNetworkingSockets usage | TODO |
| [ECS.md](docs/design/ECS.md) | Entity-Component design | Current |
| [ASSET_PIPELINE.md](docs/design/ASSET_PIPELINE.md) | Asset loading, hot-reload strategy | TODO |

---

## Tooling Reference

| Tool | Config File | Purpose |
|------|-------------|---------|
| Editor config | `.editorconfig` | Cross-editor consistency (indent, line endings) |
| clang-format | `.clang-format` | C++ code formatting (run: `clang-format -i file.cpp`) |
| Doxygen | `docs/API/Doxyfile` | API documentation generator |
| GitHub Actions | `.github/workflows/build.yml` | CI builds for Windows/Linux |

---

## Vulkan and docking

The launcher draws the blue debug triangle behind the UI. Use **Open Client** to open the editor workspace; **Escape** in the launcher does the same and closes the launcher. Each Rune window has its own dockspace; closing one leaves the others running.

The Client workspace has a top **File** menu (New Scene, Open Project, Save Project, Save Project As, Exit), **View** menu (panel toggles, gizmo visibility, camera actions and reset layout) and **Renderer** menu (lighting method, Full BSDF pipeline and **Physics Debug** visualization settings). A layout ribbon below the menu bar switches between the default **Scene** workspace and the **Animation** workspace (Scene Graph, Viewport, Inspector and Physics), each with its own dock-space ID and panel visibility defaults plus **Reset Layout**. The Inspector's Physics section edits a selected entity's body properties, multiple entity or bone colliders and constraints. The Physics panel edits world gravity, fixed timestep/substeps, pause/step playback and toggles physics debug visualization. The Viewport renders the ECS scene through the lighting pipeline into an offscreen target; GLB loading extracts meshes, materials, textures, skeletons and animation clips. Scene edits are undoable with Ctrl+Z/Ctrl+Y. Projects save and open with Ctrl+S / Ctrl+O (Ctrl+Shift+S for Save As) as a folder holding `project.rune`, `scene.rune` and `Assets/`. The Client saves its editor layout in `imgui.ini`.

Use the Vulkan SDK loader (`vulkan-1` on Windows), not GLAD. The compiled Dear ImGui sources and GLFW/Vulkan backends are based on `v1.92.9b-docking`; the non-docking branch lacks the required APIs.

The Viewport has Play and Stop controls. Play switches to the active scene camera, runs Jolt physics, and hides the transform gizmo; Stop restores the pre-play scene snapshot and returns to the editor camera. Skeletal animations advance automatically in edit mode as well; Play resets animation time and Stop restores the captured pose. **Renderer > Physics Debug** draws rigid-body colliders and constraints as wireframes in the viewport (green static, blue kinematic, orange dynamic, purple bone colliders), rebuilt from live ECS collider settings every frame. Its submenu enables the overlay and toggles colliders, bone colliders, constraints and constraint axes. The viewport camera is independent of scene cameras: MMB orbits, Shift+MMB pans, the wheel zooms, Numpad 1/3/7 select Front/Right/Top views, Numpad 5 toggles orthographic projection, and F/Home/Numpad . frames the selected entity. The View menu also exposes Frame Selected, Orthographic View, and Reset Viewport Camera.

## Quick Commands Reference

### Format Code
```bash
# Format all C++ files
find . -name "*.cpp" -o -name "*.h" | xargs clang-format -i
```

### Generate API Docs
```bash
cd docs/API && doxygen Doxyfile
# Output: docs/API/output/html/index.html
```

---

*Last updated: 2024-12-20*

---

## Files Created by This Harness

| File | Purpose |
|------|---------|
| `.editorconfig` | Cross-editor consistency (indent, line endings) |
| `.clang-format` | C++ code formatting rules |
| `.gitignore` | Comprehensive ignore list for builds/IDEs |
| `docs/API/Doxyfile` | Doxygen config for API docs |
| `docs/API/README.md` | API doc generation guide |

---

*Last updated: 2024-12-20*
