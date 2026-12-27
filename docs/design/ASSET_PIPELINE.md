# Asset Pipeline

Rune Engine loads assets into an `AssetRegistry` that owns CPU/GPU resources and stable per-session `AssetId` handles. Assets are rooted in the active project's `<project>/Assets` folder; the engine repository does not contain an implicit fallback asset root.

## Asset Handles and Storage

- `AssetId` is a `uint32_t`; `INVALID_ASSET_ID = UINT32_MAX`. Entities store IDs for models, materials, animations, textures and scripts.
- `AssetRegistry` is owned by `Application` and shared by every layer/window. It is constructed after the Vulkan renderer and keeps the device/VMA allocator needed for GPU resources.
- IDs are session-local indices into registry arrays/maps. They are **not stable across runs**; project save/load remaps scene IDs through the manifest ownership tables. See [PROJECTS.md](../PROJECTS.md#asset-id-remapping).
- A 1×1 white fallback texture is created at registry construction and used when a material texture slot has no valid texture.
- Asset kinds:
  - Models (`ModelAsset`), meshes (`MeshAsset`), materials (`MaterialAsset`), textures (`TextureAsset`), skeletons (`SkeletonAsset`) and animations (`AnimationAsset`) — loaded from model files or standalone texture files.
  - Scripts (`ScriptAsset`) — Lua and node-graph `.lua` files. Scripts do not hold GPU resources and do not bump GPU `ContentRevision`.
- There is currently **no reference counting, eviction or unload** of models/textures/materials/skeletons/animations. Slots remain allocated for the lifetime of the registry; `ScriptsClear()` is called on project switch to replace the script list.

## Source Root and Path Resolution

`AssetRegistry::SourceFolderSet(<project>/Assets)`:

- Canonicalizes and validates the folder; sets `m_SourceFolder` and `m_ScriptsFolder = <Assets>/Scripts`.
- `ResolvePath(file)` resolves relative paths against `m_SourceFolder` and canonicalizes them; absolute paths are used as-is.
- Model and texture caches key on a normalized absolute path (case-folded on Windows) so repeated requests for the same file resolve to one `AssetId`.
- `ScriptsFolderSet` can override the scripts folder independently.
- `SourceFolderGet` is used by the editor's Asset Drawer and by `ProjectSave` to compute project-relative asset paths.

`ProjectLoad` sets the source folder before loading models/textures/scripts. Constructing an `AssetRegistry` alone leaves both roots empty; no engine-repository fallback is used.

## Model Import and Loading

### Supported Input

- **glTF 2.0 binary `.glb`** and text **`.gltf`** files via [fastgltf](../../Vendor/fastgltf) (compiled with `FASTGLTF_HEADER_ONLY`).
- Embedded textures and external image URIs are decoded with `stb_image` (`ImageDecode.*`) into RGBA8 (`STBI_rgb_alpha`). External `.gltf` buffers/images are expected beside the file; `ProjectSave` copies `.bin` and texture sidecars (`.png`, `.jpg`, `.jpeg`, `.tga`, `.bmp`) into the project.
- glTF node hierarchy: mesh nodes become `ModelMesh` entries with local transforms; non-joint ancestors of skeleton roots contribute `SkeletonJoint::rootBind`.
- Materials: PBR metallic-roughness core, alpha modes, normal/occlusion/emissive maps and `KHR_materials_*` extensions listed in [RENDERING.md](RENDERING.md#materials). Legacy specular-glossiness scalar factors are converted; a specular-glossiness texture logs a warning and is not fully converted.
- Skins/skeletons: joints, hierarchy, bind/inverse-bind matrices, precomputed parent-before-child `evaluationOrder`.
- Animations: translation/rotation/scale channels, step/linear/cubic-spline keyframes, durations.

### Load Paths

| API | Behavior |
|-----|----------|
| `ModelLoad(file)` | Synchronous path-cached load. Returns existing ID if cached (retrying a failed cached slot asynchronously); otherwise reserves a slot, parses with `GLBLoadModel` and uploads GPU resources via `UploadGLB`. Returns `INVALID_ASSET_ID` if parsing fails. |
| `ModelLoadAsync(file)` | Returns/creates the cached model ID immediately and reserves an `Loading` slot; parses on a `std::async` worker. GPU upload happens on the main thread in `AssetRegistry::Pump()`. |
| `ModelReload(id)` | Starts an async reparse/reupload for an existing non-loading model, reusing the same model slot and owned resource slots where possible. |
| `Pump()` | Called once per frame by `Application` before window updates. Consumes completed async parses, uploads them, labels failures, and calls `CheckHotReload()`. |
| `ModelIsReady(id)` / `ModelLoadFailed(id)` | Slot state queries (`Loading`/`Ready`/`Failed`). |
| `ModelFindByPath(file)` | Returns the reserved slot for the path, or `INVALID_ASSET_ID`. |
| `ModelCountGet()` | Number of reserved model slots (including loading/failed). |
| `ModelTextureIdsGet(id)` | Embedded texture IDs owned by a model, in upload order. |
| `ModelSourcePathGet(id)` | Source file path for a reserved model (used when packing projects). |

Reserved model slots are numbered `0..ModelCountGet()-1` in creation order. Worker threads only parse files into CPU-side `LoadedModel` data (`vertices`, `indices`, textures, materials, skeletons, animations, mesh nodes); Vulkan uploads occur only in `UploadGLB` on the main thread.

### Model Data Structures (`Assets/AssetTypes.h`)

| Type | Contents |
|------|----------|
| `ModelAsset` | Shared grouping for one file: `ModelMesh` instances, `materialIds`, `skeletonIds`, `animationIds`, primary skeleton/animation IDs, aggregate bounds. Entities instance this asset through `MeshComponent::Model`. |
| `MeshAsset` | GPU vertex/index buffers + counts, `primarySkeletonId`/`primaryAnimationId`, bounds, `MeshPrimitive` list, `skeletonIds`, `animationIds`. |
| `MeshPrimitive` | Index range (`firstIndex`, `indexCount`), `materialId`, primitive bounds. One draw call per primitive. |
| `ModelMesh` | Mesh instance in a model: `Mesh` asset ID, `Skeleton` asset ID, name and local node transform. The same mesh can be instanced multiple times with different transforms. |
| `Vertex` | Position, normal, tangent (w = bitangent sign), texture coordinate 0, joints (`uvec4`), weights (`vec4`), texture coordinate 1. |
| `MaterialAsset` | Factors, texture slot IDs (19 slots), UV transforms, alpha/double-sided/unlit flags (see [RENDERING.md](RENDERING.md#materials)). |
| `TextureAsset` | Vulkan image, image view, sampler, dimensions and format fields. |
| `SkeletonAsset` | Name, joint array, precomputed `evaluationOrder`. |
| `SkeletonJoint` | Name, parent index, glTF node index, local bind, root bind, `localOffset`, `reparented` flag, inverse bind. |
| `AnimationAsset` | Name, duration, channels. |
| `AnimationChannel` / `AnimationKeyframe` | Node index, path (`Translation`, `Rotation`, `Scale`), interpolation (`Step`, `Linear`, `CubicSpline`), keyframe time/value/tangents. |
| `BoneTransformOverride` | Per-entity runtime local joint override (`jointIndex`, `localTransform`, `enabled`) applied after animation sampling; owned by `AnimationComponent::BoneOverrides`. |

### GPU Upload and Reload Semantics

`UploadGLB` on the main thread:

1. On reload, calls `vkDeviceWaitIdle`, captures old owned IDs for meshes/textures/materials/skeletons/animations, and waits before destroying replaced resources.
2. Uploads each embedded texture (`TextureUpload`); reuses the old texture slot at the same index on reload, or appends new slots.
3. Rewrites material texture references from local indices to new texture IDs; reuses material slots by index on reload or appends.
4. Replaces/creates mesh buffers (old mesh buffers are destroyed before re-upload; mesh slots reused by index when possible).
5. Replaces/creates skeleton and animation slots by index when reloading.
6. Builds `ModelAsset`/`ModelMesh` entries and updates the model record state to `Ready`.
7. Removes stale trailing owned resources on reload (slots are cleared/destroyed, not reused).
8. Increments `ContentRevision`.

After upload, the model's ID remains stable and `ModelIsReady(id)` becomes true. `ModelReload` is asynchronous: the old data remains until the new worker parse finishes and `Pump` uploads it. Model hot reload reconstructs owned assets from the file, so unsaved/in-memory skeleton reparent edits are overwritten; manifest `skeletonbone` edits are restored only by `ProjectLoad`.

There is no partial/delta asset upload or background GPU upload; a large model parse blocks the worker, and its upload runs on the main thread during `Pump`.

## Standalone Textures

- `TextureLoad(file)` resolves the path, returns a cached ID if present, otherwise decodes synchronously via `stb_image` and uploads immediately; caches by normalized path and records source path + file stamp/size for hot reload.
- `TextureFindByPath(file)`, `TextureSourcePathGet(id)`, `TextureTryGet/Get`, `TextureEntriesGet` support the Asset Drawer, material editing and project packing.
- Supported standalone formats are whatever `stb_image` decodes (commonly PNG, JPG/TGA/BMP); `ProjectFile` sidecar shipping recognizes `.png`, `.jpg`, `.jpeg`, `.tga`, `.bmp`.
- Standalone textures are encoded RGBA8 and uploaded without compressed formats or mip generation in this path.
- Embedded model textures are owned by the model record and referenced by `ModelTextureIdsGet`; they are not in the standalone texture cache.

## Script Assets

`ScriptAsset` (`Core/Platform/Client/Scripting/ScriptAsset.*`) stores:

- `Id`, `Alive`, `Name`, `Kind` (`Lua` or `NodeGraph`)
- `Source` (Lua text; generated Lua for node graphs)
- `Nodes`, `Links` (for node graphs)
- `SourcePath` (backing `.lua` file), `Dirty`

`AssetRegistry` APIs:

| API | Behavior |
|-----|----------|
| `ScriptCreate(name, kind)` | Creates an in-memory script with unique name/stem, default Lua source (or empty graph), appends to `m_Scripts`, returns ID. |
| `ScriptLoadFromFile(file)` | Reads a `.lua` file via `ScriptFileRead`; node-graph headers are parsed into nodes/links and regenerated, legacy JSON `RuneScript` files are accepted. |
| `ScriptSave(id, error)` | Writes `ScriptAsset` to its `SourcePath` (graph header + generated Lua for graphs). |
| `ScriptSaveToFile(id, file, error)` | Writes to a specified path (used by `ProjectSave` to ship scripts under `Assets/Scripts/`). |
| `ScriptDelete(id)` | Removes a script from the in-memory list. |
| `ScriptTryGetMutable` / `ScriptTryGet` | Access script assets. |
| `ScriptsGet()` | All loaded scripts. |
| `ScriptsClear()` | Drops all scripts when switching projects. |
| `ScriptUniqueNameGet(base)` | Chooses a unique display name (`base`, `base 2`, …). |
| `ScriptsFolderSet/Get` | Controls folder for script files (default `<Assets>/Scripts`). |

Scripts are loaded by `ProjectLoad` from the manifest `script` entries; all loaded scripts (attached or not) are written on `ProjectSave`. Scripts are executed/hot-reloaded by `LuaScriptRuntime`, which reads the backing file when present and otherwise uses in-memory `Source`. Script edits do not invalidate GPU assets. See [SCRIPTING.md](../SCRIPTING.md).

## Hot Reload

`AssetRegistry::Pump()` ends with `CheckHotReload()` when `HotReloadEnabledGet()` is true (default true; the editor exposes a **Hot Reload** checkbox in the Asset Drawer, and the standalone player disables it at startup).

- **Models**: for every non-loading model record, compare source file last-write time and size against the stamp stored at load. On change, log `Hot reload detected: <file>` and start an async reload (`StartModelLoad(..., reload=true)`). When the worker finishes, the next `Pump` calls `UploadGLB` with reload semantics (stable model/owned IDs, waits for device idle, frees replaced GPU resources, increments `ContentRevision`).
- **Standalone textures**: for each tracked standalone texture, compare file stamp/size. On change, decode synchronously; on success upload a new texture, `vkDeviceWaitIdle`, replace the `TextureAsset`, destroy the old image/sampler, update the stamp and increment `ContentRevision`. On decode/upload failure, keep the existing texture and log a warning.
- **Embedded textures** reload with their owning model (the model file is the source).
- **Scripts** use their own per-script file-stamp/content-hash hot reload in `LuaScriptRuntime` (see [SCRIPTING.md](../SCRIPTING.md)).
- **Node graphs** auto-save their `.lua` from Node Editor, which triggers the Lua script reload path.
- **C++ gameplay modules** use `GameplayModule`'s binary-watch/DL swap (see [SCRIPTING.md](../SCRIPTING.md)).
- **Shaders are not hot-reloaded.**

## Project Packaging and Asset Remapping

`ProjectSave` walks scene entities to determine referenced models (from `MeshComponent::Model`, material override owners, animation owners) and standalone texture overrides:

- Copies referenced model files and `.gltf` sidecars into `<project>/Assets/...`; copies standalone textures; writes all loaded scripts under `Assets/Scripts/`; copies nothing else.
- Records manifest entries (`model`, `texture`, `script`, `material`, `animation`, `modeltexture`) mapping saved/session IDs to project paths or model-local indices.
- Writes skeleton reparent edits as `skeletonbone` entries using saved model IDs.
- Fails if a referenced model is not ready; warns and drops material overrides not owned by a loaded model.

`ProjectLoad` reverses this in `AssetRegistry`: loads models/textures/scripts, remaps saved IDs to new session IDs, restores skeleton edits (parent-before-child, cycle checked), loads and remaps the scene. Asset IDs written into scenes are therefore only meaningful with the matching manifest. Full records are in [PROJECTS.md](../PROJECTS.md).

## Performance and Threading Notes

- Model parsing is parallelized with one `std::async` per load; repeated requests for the same path share one reserved slot, not duplicate parses. `Pump` uploads all ready jobs on the main thread.
- Reload waits for device idle and destroys/recreates resources; expect a hitch on large models/textures.
- Draw-time material descriptor lookup and per-frame draw collection allocate and scan scene entities; the pipeline is designed for editor-sized scenes rather than thousands of unique materials.
- Asset caches are not thread-safe; call registry APIs from the main thread (worker code touches only its own `LoadedModel`).

## Limitations

- Formats: only glTF 2.0 (`.glb`/`.gltf`) models with `stb_image`-decodable textures. No FBX, OBJ, audio, video, prefabs or serialized standalone material assets (materials come from models plus scene overrides).
- No GPU texture compression, mipmap streaming controls, async standalone texture decode, or asset unloading/refcounting.
- Model hot reload overwrites in-memory skeleton edits; shader hot reload is unsupported.
- `ProjectSave` only ships scene-referenced models/textures (plus all scripts); unused loaded assets are not packaged automatically.
- External `.gltf` files rely on sidecar files beside them; sidecars beyond `.bin` and common image extensions are not copied.
- Legacy glTF specular-glossiness texture data is not fully converted (warning logged).

---

*Last updated: 2026-12-27*
