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
.\Binaries\windows-x64\Debug\Client.exe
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
| [ECS.md](docs/design/ECS.md) | Entity-Component design, VECS module | TODO |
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

## GUI Integration Status

**ImGui with Docking** - Partially implemented

| Component | Status | Notes |
|-----------|--------|-------|
| Build config | ✅ | `IMGUI_ENABLE_DOCKING` defined, sources included |
| Gui class | ✅ | Init(), BeginFrame(), EndFrame() ready |
| Window integration | ✅ | ImGui calls in update loop, docking enabled |
| Layer hooks | ✅ | `OnImGuiRender()` virtual method available |
| Vulkan rendering | ⚠️ | Stub - needs PipelineManager integration |

**Next steps:**
1. Implement `Gui::EndFrame()` Vulkan submission (requires command buffer access)
2. Add sample ImGui widgets to `LauncherLayer::OnImGuiRender()`
3. Create font assets folder with `.ttf` files

---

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
