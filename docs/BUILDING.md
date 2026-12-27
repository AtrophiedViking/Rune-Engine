# Building Rune Engine

Rune Engine uses Premake 5 to generate native build files. The main workspace builds the shared engine library (`Core`) and `Client` (launcher, editor and player).

## Prerequisites

### All Platforms

- Git with submodules initialized:
  ```bash
  git submodule update --init --recursive
  ```
- A **Vulkan-capable GPU and driver**. The renderer loads the Vulkan loader (`vulkan-1` on Windows, `libvulkan` on Linux).

### Windows

- **Visual Studio** with the *Desktop development with C++* workload and Windows SDK. `Build-Basic-Application.lua` pins `toolset "v145"`; install a Visual Studio/compiler toolset that provides it, or adjust the workspace toolset for your installed MSVC.
- **Vulkan SDK** installed with the `VULKAN_SDK` environment variable set. The build uses `$(VULKAN_SDK)/Include`, `$(VULKAN_SDK)/Lib` and links `vulkan-1`.
- **Premake 5**. A Windows binary is bundled at `Vendor/Binaries/Premake/Windows/premake5.exe`; any `premake5` on `PATH` works.

### Linux (Debian/Ubuntu)

```bash
sudo apt-get install -y \
  clang g++ make \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev \
  libvulkan-dev vulkan-tools
```

- GLFW is built from source as part of `Core`; the X11 development headers above are required.
- A Vulkan ICD/driver is required at runtime (for example Mesa Lavapipe or your GPU driver).
- **Folder picker**: GTK 3 is loaded at runtime through `dlopen` for `GtkFileChooserNative`. If GTK is unavailable, the editor falls back to `zenity`, `kdialog` or `yad`. Installing `zenity` is the smallest reliable option.
- Premake 5: a Linux binary is bundled at `Vendor/Binaries/Premake/Linux/premake5`; `premake5` from `PATH` also works. If the checkout does not preserve its execute bit, run `chmod +x Vendor/Binaries/Premake/Linux/premake5` once.

## Application Workspace

Workspace file: `Build-Basic-Application.lua`. It includes:

- `Core/Build-Core.lua` — `Core` shared library
- `Client/Build-Client.lua` — `Client` executable

Configurations: `Debug`, `Release`, `Dist` (x64).

### Windows

```powershell
Vendor\Binaries\Premake\Windows\premake5.exe vs2022 --file=Build-Basic-Application.lua
msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64
```

Or open `Basic-Application.sln` in Visual Studio and build. Build configuration rules:

- **Debug** — `/MDd`, no optimization, debug symbols (Edit and Continue), `DEBUG`; `Basic-Application.sln` produces a console `Client` for logs.
- **Release** — `/MD`, `/O2`, `RELEASE`; `Client` is built as a Windows GUI app (`WindowedApp`).
- **Dist** — `/MD`, `/O2`, `DIST`; `Client` is built as a Windows GUI app (`WindowedApp`).

Build outputs:

| Artifact | Location |
|----------|----------|
| Engine library | `Binaries/windows-x86_64/<Config>/Core/Core.dll` + `Core.lib` |
| Client executable | `Binaries/windows-x86_64/<Config>/Client/Client.exe` |
| Runtime DLL | `Core.dll` copied beside `Client.exe` by a post-build step |
| Shaders | `Shaders/*.spv` copied to `Binaries/windows-x86_64/<Config>/Client/Shaders/` |

`Core` uses `/DEF` with `Binaries/Intermediates/.../Core/Core.exports.def`, generated before linking by `BuildScripts/Generate-MsvcExports.ps1`. The script collects `Cl.items.tlog`, runs `dumpbin /exports` over the compiled objects, filters internal/runtime symbols and emits a `.def` covering engine `Rune` APIs and bundled ImGui, ImGuizmo, TextEditor, GLFW, Jolt and Lua symbols. This lets `Client` and project gameplay modules link/use bundled libraries through `Core`.

### Linux

```bash
Vendor/Binaries/Premake/Linux/premake5 --cc=clang --file=Build-Basic-Application.lua gmake2
make -C build/gmake2 config=debug
```

`--cc=clang` selects clang; set `CC`/`CXX` or change the toolset for gcc. `config=debug`, `config=release`, or `config=dist` match the configurations above.

Build outputs:

| Artifact | Location |
|----------|----------|
| Engine library | `Binaries/linux-x86_64/<Config>/Core/libCore.so` |
| Client executable | `Binaries/linux-x86_64/<Config>/Client/Client` |
| Shaders | `Binaries/linux-x86_64/<Config>/Client/Shaders/*.spv` |

If the loader cannot find `libCore.so` when running from a custom location, add `Binaries/linux-x86_64/<Config>/Core` to `LD_LIBRARY_PATH`. The project gameplay build embeds an rpath to the engine library directory.

Generated Makefiles live under `build/gmake2/`, which is gitignored. Clean with `make -C build/gmake2 clean` or remove `build/`.

## Shared Library Model

- `Core` is a `SharedLib` containing both shared core code (`Core/Source/**`) and client engine systems (`Core/Platform/Client/**`).
- `Client` is an executable that links `Core`; it does not compile engine sources directly.
- Project gameplay modules compile only project sources in `<project>/Source/` and link `Core`; engine headers are supplied as include directories.
- Engine binaries and libraries stay in the engine repository. No engine files are copied into project folders.

Bundled dependencies compiled into `Core` include fastgltf/simdjson, Jolt Physics, GLFW, Dear ImGui + backends, ImGuizmo, TextEditor, Lua 5.4, and sol2 headers. VMA, glm, spdlog, nlohmann, stb_image and GameNetworkingSockets headers are vendored.

## Shaders

`Shaders/*.glsl` are the sources and `Shaders/*.spv` are checked-in compiled modules. Premake does not compile GLSL. If you edit a shader, recompile it with `glslc` (Vulkan SDK) using the matching target profile and commit both `.glsl` and `.spv`. Examples:

```bash
glslc Shaders/MeshVertex.glsl -o Shaders/MeshVertex.spv
glslc Shaders/MeshPBRFragment.glsl -o Shaders/MeshPBRFragment.spv
# Transparent variants have their own .spv names (e.g. MeshPBRFragmentTransparent.spv).
```

The build copies all `*.spv` files into the Client output `Shaders/` folder.

## Project Gameplay Module

Native C++ gameplay is built **per project** rather than by the engine workspace:

- Source root: `<project>/Source/`. The build collects `*.cpp`, `*.cc`, `*.cxx` recursively.
- Trigger in the editor: **Script Editor > C++ Gameplay > Build Gameplay** (or **Edit > Gameplay Source (C++)** to jump to the editor). The editor saves modified source first, then runs the build asynchronously and shows build output.
- Output: `<project>/Build/Gameplay.dll` (Windows) or `<project>/Build/libGameplay.so` (Linux).

The compiler setup mirrors the active engine build configuration:

| Platform | Toolchain | Key flags |
|----------|-----------|-----------|
| Windows | `cl.exe` from Visual Studio (located via `vswhere.exe` or common install paths) | `/LD /std:c++latest /EHsc /utf-8 /Zc:preprocessor /Zc:__cplusplus /DPLATFORM_WINDOWS`, config define and matching CRT (`/MDd` Debug, `/MD` Release/Dist), include paths, `Core.lib` and `vulkan-1.lib` |
| Linux | `clang++`, falling back to `g++` | `-std=c++20 -shared -fPIC -DPLATFORM_LINUX` + config define, include paths, `-L<Core dir> -Wl,-rpath,<Core dir> -lCore -lvulkan -lpthread -ldl -lm` |

Temporary build scripts and logs are written under the system temp directory (`rune_gameplay_build_<pid>.bat` / `.sh` / `.log`), while object files go to `<project>/Build/obj/` on Windows. Building requires the engine library to exist (`Core.dll`/`Core.lib` or `libCore.so`) and the engine checkout to be discoverable from the running executable (`Rune::Platform::RepositoryRootGet()`).

A gameplay module loaded before a build is **not** replaced if a rebuild fails; successful builds are detected by `GameplayModule` and swapped in without restarting the editor or player.

## Server Workspace

`Build-Basic-Server.lua` is a separate workspace containing `Core-Headless` (static library) and `Server`. Generate it with:

```powershell
Vendor\Binaries\Premake\Windows\premake5.exe vs2022 --file=Build-Basic-Server.lua
```

```bash
Vendor/Binaries/Premake/Linux/premake5 --cc=clang --file=Build-Basic-Server.lua gmake2
# Makefiles under build/gmake2-server
```

`Server/Source/Main.cpp` currently has no entry point and networking is not implemented. See [design/NETWORKING.md](design/NETWORKING.md).

## CI

`.github/workflows/build.yml` defines two jobs triggered on pushes and pull requests to `main`/`develop`:

- **build-windows** (`windows-2022`): installs Premake via Chocolatey, sets up Vulkan SDK `1.3.275.0`, generates `Build-Basic-Application.lua` with `vs2022`, and runs `msbuild Basic-Application.sln /p:Configuration=Debug /p:Platform=x64`.
- **build-linux** (`ubuntu-latest`): installs clang, g++, make, X11/GLFW dev headers, `libvulkan-dev`, `vulkan-tools` and Premake 5.0.0-beta2; runs `premake5 --cc=clang --file=Build-Basic-Application.lua gmake2`, then `make config=debug` in `build/gmake2`.

## API Documentation and Formatting

```bash
# Doxygen HTML/XML output in docs/API/output/{html,xml}
cd docs/API && doxygen Doxyfile

# Format C++ sources
clang-format -i Core/Source/Application.cpp
```

See [API/README.md](API/README.md) for Doxygen details.

## Verification and Troubleshooting

- There is no checked-in automated test suite or test target. Verification is by successful builds, Premake generation for both platforms, and manual editor/player checks (including Play/Stop, scripts, hot reload, physics and project save/load). See [SCRIPTING.md](SCRIPTING.md) for manual scripting checks.
- **`VULKAN_SDK` missing** — Vulkan include/lib paths for Windows come from `$(VULKAN_SDK)`; install the SDK and open a new shell.
- **`Core.dll` missing beside `Client.exe`** — rebuild `Core` and `Client`; the Client post-build copies it from the sibling `Core/` directory.
- **`libCore.so` not found** — run from the normal output tree or set `LD_LIBRARY_PATH` to the `<Config>/Core` folder.
- **Gameplay build says engine library missing** — build the engine (`Core`) in the same configuration first.
- **Gameplay build says no C++ compiler** — Windows needs Visual Studio C++ tools; Linux needs `clang++` or `g++`.
- **No folder picker on Linux** — install GTK 3 or `zenity`/`kdialog`/`yad`; the warning appears in the console if no backend is available.
- **Black viewport / renderer failure** — confirm a working Vulkan driver and that `Shaders/` was copied next to the executable. Check the Console/log for shader or Vulkan errors.
