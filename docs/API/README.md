# Rune Engine API Documentation

This directory contains generated API documentation for the Rune Engine codebase.

## Generating Documentation

### Prerequisites

Install Doxygen with Graphviz support:

**Windows (Chocolatey):**
```powershell
choco install doxygen graphviz
```

**Linux (Debian/Ubuntu):**
```bash
sudo apt-get install doxygen graphviz
```

### Generate Docs

From the project root:

```bash
# Using Doxygen directly
doxygen docs/API/Doxyfile

# Output will be in docs/API/html/ and docs/API/latex/
```

## Documentation Structure

- `html/` - HTML API reference (open `html/index.html` in browser)
- `latex/` - LaTeX source for PDF generation
- `Doxyfile` - Doxygen configuration

## Writing Documented Code

Use Doxygen comment blocks above classes, functions, and modules:

```cpp
/**
 * @brief Loads a GLB model file into the asset system.
 * 
 * @param file Path to the .glb file (UTF-8, forward slashes)
 * @return AssetId Handle to the loaded mesh, or INVALID_ASSET_ID on error
 * 
 * @throws std::runtime_error if file cannot be read
 * 
 * @note This function is NOT thread-safe. Use a dedicated asset loading thread.
 */
AssetId GLBLoad(const std::filesystem::path& file);
```

## Quick Reference

### Core Namespaces

| Namespace | Description | Location |
|-----------|-------------|----------|
| `Rune` | Main engine namespace | `Core/Source/*`, `Core/Platform/*/` |
| `ECS` | Entity Component System | `Core/Platform/Client/ECS/` |

### Key Classes

| Class | Purpose |
|-------|---------|
| `Application` | Entry point, manages windows and event loop |
| `Window` | Vulkan surface and window layer stack |
| `Layer` | Base class for UI/game logic layers |
| `AssetRegistry` | Async path-cached model and texture registry with hot reload |
| `Renderer` | Vulkan rendering backend (client-only) |

## Maintaining API Docs

- Run Doxygen before PRs to catch missing documentation
- Use `@brief`, `@param`, `@return`, `@throws` liberally
- Cross-link related classes with `@see ClassName`
