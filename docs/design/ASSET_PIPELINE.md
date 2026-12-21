# Asset Pipeline Design

## Purpose

Design document for Rune Engine's asset loading, management, and hot-reloading system.

---

## Current State

- **Location:** `Core/Platform/Client/Assets/`
- **Supported formats:** GLB (via fastgltf)
- **Asset types defined:** `MeshAsset`, `TextureAsset`, `MaterialAsset` (in `AssetTypes.h`)
- **Handle system:** `AssetId = uint32_t` with pool-based lookup

---

## Goals (TODO - Fill in your plans)

### Priority 1: Core Functionality

- [ ] Reliable GLB loading with materials/textures
- [ ] Asset handle validation (invalid IDs, unload detection)
- [ ] Error handling for corrupted/missing files

### Priority 2: Hot Reloading

- [ ] File system watcher (platform-specific or library?)
- [ ] Asset invalidation strategy (unload before reload?)
- [ ] Threaded loading to avoid stutter?

### Future: Extended Formats

- [ ] Texture formats: PNG, JPG, TGA?
- [ ] Audio assets?
- [ ] Shader hot-reload?

---

## Hot Reload Architecture (TODO)

```
┌──────────────┐    ┌─────────────┐    ┌─────────────┐
│ File Watcher │───▶│ AssetMgr    │───▶│ GPU Update  │
└──────────────┘    └─────────────┘    └─────────────┘
                       │
                       ▼
                ┌─────────────┐
                │ Validation  │ (hash/checksum?)
                └─────────────┘
```

---

*Last updated: YYYY-MM-DD*
