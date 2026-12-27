# Projects and File Formats

Rune Engine stores editor/player data in **self-contained project folders** outside the engine repository. The engine discovers a project through its `project.rune` manifest; assets, scripts, source, layouts and generated gameplay binaries stay in the project folder.

## Launcher and Player Modes

`Client` selects its mode at startup:

| Invocation | Mode | Behavior |
|------------|------|----------|
| `Client` with no project | Launcher | Opens `LauncherLayer`; create a project or open an existing folder. |
| `Client --project <folder>` | Standalone player | Reads `<folder>/project.rune` and starts `GameLayer` directly. |
| `Client` with `project.rune` next to the executable | Standalone player | Ships a project beside the binary and starts directly into it. |

The launcher:

- **Open Existing Project** — accepts a path or native folder-picker result; checks `project.rune`, validates the scene file and ensures standard directories exist, then opens an editor window for the project and closes the launcher.
- **Create New Project** — takes a project name and location (default `~/RuneProjects`, or `Projects/` beside the executable when no home directory is known), creates `<location>/<name>/` with the starter tree, and opens it in the editor.
- Project names must be valid folder names; existing non-empty target folders are rejected. The project folder is created as `<location>/<name>`.

Switching projects inside the editor stops Play, clears the asset registry's scripts and swaps the asset root to `<project>/Assets`, reloads the project's models/scene/scripts, switches layout files to `<project>/Layouts`, and reloads the gameplay module for the new project.

## Standard Project Tree

```text
MyProject/
  project.rune          # manifest (RuneProject 1)
  Scenes/
    scene.rune          # main scene (RuneScene 1)
  Source/
    Gameplay.cpp        # project-scoped C++ gameplay source
  Assets/
    Models/             # .glb/.gltf files + optional sidecars
    Textures/           # standalone textures
    Scripts/            # .lua scripts and node-graph scripts
  Layouts/
    imgui.ini           # ImGui docking/window state
    imgui.layouts       # named workspace dock layouts and visibility masks
    imgui.theme         # palette/style choices and custom colors
  Build/                # generated gameplay module (Gameplay.dll / libGameplay.so)
```

- `ProjectDirectoriesEnsure` creates `Assets/{Models,Textures,Scripts}`, `Scenes`, `Source` and `Layouts`. `Build/` is created when gameplay is built.
- Creating a project also writes `Scenes/scene.rune` with starter entities (root `Scene`, `Camera`, `Directional Light`), `Source/Gameplay.cpp` from the starter template (with `Spin` and `Bob` behaviors), and `project.rune`.
- The editor's **Save Project** keeps assets referenced by the scene and all loaded scripts inside the project. Engine files are never copied into a project.
- The first save can adopt an arbitrary folder as a project (for example a legacy folder) by creating the standard directories and manifest around it.

## `project.rune` Manifest (`RuneProject 1`)

`project.rune` is a line-oriented UTF-8 text file. The first line must be `RuneProject 1`. Subsequent lines are whitespace-separated key/value records; strings are C++ `std::quoted` format.

### Example

```text
RuneProject 1
name "MyProject"
scene "Scenes/scene.rune"
window 1600 900 0
model 0 "Models/Kobold.glb"
texture 3 "Textures/Noise.png"
script 4 "Scripts/Orbit.lua"
material 10 0 0
animation 11 0 0
modeltexture 12 0 0
skeletonbone 0 0 5 2 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1
```

### Record Reference

| Record | Meaning |
|--------|---------|
| `name "..."` | Project display name; also used for the player window title. |
| `scene "..."` | Scene path relative to the project folder. Defaults to `Scenes/scene.rune`. Legacy projects may point at `scene.rune` at the root. |
| `window <width> <height> <fullscreen>` | Player window settings (`fullscreen` is `0`/`1`). Defaults: 1280×720 windowed. |
| `model <savedId> "<path>"` | Model shipped in the project. Paths are relative to `<project>/Assets/` (for example `Models/Kobold.glb`). |
| `texture <savedId> "<path>"` | Standalone texture shipped in the project, relative to `Assets/`. Embedded model textures are not listed here. |
| `script <savedId> "<path>"` | Script file relative to `Assets/`; scripts always live under `Assets/Scripts/`. Both Lua and node-graph scripts are `.lua` files. |
| `material <savedId> <modelSavedId> <index>` | Records the session `AssetId` assigned to a model-owned material and the material's index in that model's `materialIds`. Used to remap material overrides in the scene. |
| `animation <savedId> <modelSavedId> <index>` | Same ownership mapping for an animation clip in the model's `animationIds`. |
| `modeltexture <savedId> <modelSavedId> <index>` | Same ownership mapping for an embedded texture in the model's texture list. |
| `skeletonbone <modelSavedId> <skeletonIndex> <boneIndex> <parentIndex> <16 matrix floats>` | Editor bone reparent edit. Only modified joints are written. The 16 floats are the `localOffset` 4×4 matrix in column-major order. |

### Asset ID Remapping

Asset IDs are process-local pool indices and are **not stable across sessions**. The manifest stores the IDs that the saved scene refers to and enough ownership information to rebuild them on load:

1. `ProjectLoad` loads each `model` entry through `AssetRegistry::ModelLoad` and builds `saved model ID → new model ID`.
2. Skeleton bone edits are applied to the newly loaded skeletons, parent-before-child, after checking for duplicate/out-of-range edits and parent cycles. Rows with conflicting edits or cycles fail the load.
3. Standalone textures, embedded textures (`modeltexture`), materials and animations are remapped using their owner model and local index.
4. Scripts under `Assets/Scripts` are loaded and mapped by saved script ID.
5. The scene is parsed and every script, behavior reference, model, material override, animation, texture and constraint/body reference is remapped to the new session IDs.

> **Saving requirement:** `ProjectSave` copies only assets referenced by the scene (models and texture overrides) plus **all loaded scripts**, including unattached scripts. Saving fails if a scene references a model that is still loading or failed to load. New scripts created in the editor are saved under `Assets/Scripts/<sanitized-name>.lua` with `_2`, `_3`, … suffixes on collisions.

### Asset Shipping and Path Resolution

- Paths in the manifest are stored with `/` separators relative to the project `Assets/` folder. Loading resolves them through `AssetRegistry::SourceFolderSet(<project>/Assets)`.
- For `.gltf` sources, sidecar files with `.bin`, `.png`, `.jpg`, `.jpeg`, `.tga` or `.bmp` extensions beside the source are copied along with the model.
- Files already present in the project with the same size and timestamp are not recopied.
- `ProjectSave` writes `Scenes/scene.rune` and `project.rune` after copying assets/scripts. Scene and asset saving are not atomic; keep backups if saving over important work.

## Scene File (`Scenes/scene.rune`, `RuneScene 1`)

Scenes are line-oriented UTF-8 text. The first line must be `RuneScene 1`. Every entity starts with an `entity` line; component lines reference entities by their saved ID. Unrecognized record tokens fail the load; trailing fields on known records are tolerated (for example the material record's optional extended tail keeps older scene files loadable).

### Example

```text
RuneScene 1
entity 100 0 "Scene"
transform 100 0 0 0 0 0 0 1 1 1
entity 101 100 "Camera"
transform 101 0 0.65 1.6 -8 0 0 1 1 1
camera 101 60 0.1 1000 1
entity 102 100 "Directional Light"
transform 102 0 0 0 -45 -30 0 1 1 1
light 102 -0.5 -1 -0.3 1 1 1 1
entity 103 100 "Kobold"
transform 103 0 0 0 0 0 0 1 1 1
mesh 103 0 1
script 103 4
behavior 103 "Spin"
```

Saved entity IDs are the runtime `EntityId` values (`generation << 32 | index`); root entities store parent `0` (`InvalidEntityId`). Names and constraint/collider labels are quoted.

### Record Reference

| Record | Fields |
|--------|--------|
| `entity` | `id parent "Name"` — required header for each entity. Duplicate IDs are rejected. |
| `transform` | `entity px py pz rx ry rz sx sy sz` — position, Euler rotation in degrees, scale (local transform). |
| `camera` | `entity fieldOfView nearClip farClip primary` — `primary` is `0`/`1`. |
| `light` | `entity dx dy dz r g b intensity` — directional light direction, color and intensity. |
| `mesh` | `entity modelAssetId visible` — model handle (remapped on project load) and visibility (`0`/`1`). |
| `material` | `entity materialAssetId baseColorRGBA metallic roughness baseColorTex metallicRoughnessTex normalTex "name" [alphaMode alphaCutoff doubleSided] [extended tail]` — material override attached to the entity's `MeshComponent`. Legacy scenes may stop after the name; newer fields are optional. The extended tail includes specular, anisotropy, sheen, clearcoat, subsurface/diffuse transmission, transmission, IOR, thickness, attenuation, emissive, occlusion, normal scale, iridescence, dispersion, unlit, diffuse transmission color, remaining texture slots and per-slot UV transforms. |
| `animation` | `entity animationAssetId time speed loop playing` — `animationAssetId` of `INVALID_ASSET_ID`/`4294967295` means use the model's primary clip; flags are `0`/`1`. |
| `script` | `entity scriptAssetId` — one line per Lua/node-graph script attached to the entity. Multiple lines are allowed. |
| `behavior` | `entity "BehaviorName"` — one line per native C++ behavior name. |
| `rigidbody` | `entity motion mass friction restitution gravityScale enabled ragdoll` — `motion`: 0 Static, 1 Kinematic, 2 Dynamic; flags are `0`/`1`. |
| `collider` | `entity "Name" target skeletonSlot boneIndex shape shapeSizeX shapeSizeY shapeSizeZ radius height localPosXYZ localRotXYZ enabled` — `target`: 0 Entity, 1 Bone; `shape`: 0 Box, 1 Sphere, 2 Capsule. |
| `constraint` | `entity "Name" type bodyAEntity bodyACollider bodyBEntity bodyBCollider anchorAXYZ anchorBXYZ axisXYZ limitsMin limitsMax coneAngle friction priority enabled` — `type`: 0 Fixed, 1 Point, 2 Hinge, 3 Slider, 4 SwingTwist. `bodyXCollider = -1` means the entity's compound body; `>= 0` means a collider index on that entity. |

### Load/Save Behavior

- `Scene::SaveToString` writes live entities in registry iteration order, with all components listed above. `RigidBodyComponent` data (body settings, colliders, constraints) is included.
- `Scene::LoadFromString` validates the header, rejects duplicate entity IDs and unknown references, creates entities with remapped runtime IDs, restores parent/child links, then attaches components. It returns a `saved → runtime` entity remap used for selected entity restoration.
- `AnimationComponent` runtime fields `BoneOverrides` are **not** saved; they are cleared/rebuilt from animation and ragdoll simulation each session.
- Play/Stop uses the same serializer: Play captures a `SceneSnapshot` string and selection; Stop loads that string back and remaps the selection. Undo/redo history also stores these snapshots.
- `Scene::LoadFromString` itself preserves asset IDs; `ProjectLoad` then remaps them and handles unknown references: unknown models become invalid hidden meshes, unknown material overrides are dropped with a warning, unknown animations become invalid (falling back to the model's primary clip), and scripts not listed in the manifest are dropped with a warning.
- Scene files do not store skeleton bone edit data; those edits are manifest `skeletonbone` records applied when the project loads.

## Layouts and Theme

When a project is opened, the editor's main window uses `<project>/Layouts/imgui.ini` as its ImGui layout file. Additional editor state is stored under `Layouts/`:

- `imgui.ini` — docked window positions/sizes and ImGui window state.
- `imgui.layouts` — named workspace dock layouts, active layout, and per-workspace panel visibility masks for the **Scene** and **Animation** workspaces.
- `imgui.theme` — palette preset, style preset and custom background/accent colors.

These files are project data and are written when layouts/themes change and when the editor closes. **Reset Layout** resets the active workspace's dock layout and visibility defaults. Deleting the `Layouts` folder restores defaults on next open.

## Project C++ Gameplay

Each project has `<project>/Source/Gameplay.cpp`. It is independent of the engine's Premake workspace and compiled by the editor's **Build Gameplay** action into `<project>/Build/Gameplay.dll` or `<project>/Build/libGameplay.so`. The module is loaded from that path when a project is opened in the editor or player; when the binary changes, it is hot-reloaded. See [SCRIPTING.md](SCRIPTING.md) for the ABI, source/build details and limitations.

## Limitations and Notes

- Project save copies scene-referenced models/standalone textures and all loaded scripts. Unattached scripts are retained, but unused models/textures loaded during the session are not automatically copied unless referenced by the scene (or texture overrides).
- Material overrides are saved in the scene but are only usable if their material/target textures resolve through the manifest's ownership tables. A material override owned by no loaded model is warned about and dropped on load.
- The engine does not lock files; avoid saving while another process is writing the same project.
- `project.rune` and scene files are plain text and merge-friendly, but asset ID values in a scene are session IDs and only meaningful together with the matching manifest ownership records. Do not edit IDs by hand unless you also update the manifest.
