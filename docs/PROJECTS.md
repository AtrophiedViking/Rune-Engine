# Projects and File Formats

Rune Engine stores editor/player data in **self-contained project folders** outside the engine repository. The engine discovers a project through its `project.rune` manifest; assets, scripts, source, layouts and generated gameplay binaries stay in the project folder.

## Launcher and Player Modes

`rune.exe` selects its mode at startup:

| Invocation | Mode | Behavior |
|------------|------|----------|
| `rune.exe` with no project | Launcher | Opens `LauncherLayer`; create a project or open an existing folder. |
| `rune.exe --project <folder>` | Standalone player | Reads `<folder>/project.rune` and starts `GameLayer` directly. |
| `rune.exe` with `project.rune` next to the executable | Standalone player | Ships a project beside the binary and starts directly into it. |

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
    imgui.ini                   # main editor ImGui docking/window state
    imgui.layouts               # main editor named workspace layouts and masks
    imgui.theme                 # palette/style choices and custom colors
    asset-editor.layouts        # Asset Editor named layouts, visibility, dock trees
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
skeletonjoint 0 0 12 0 "Pelvis Control"
skeletoncontrol 0 0 88 -1 "Control IK Target" 1 0 0 0 0 1 0 0 0 0 1 0 0 0.2 0 1
skeletonik 0 0 23 88 2 16 1 "IK 1" 0 -1 -1 0 0 1 1 180 0
skeletonrigconstraint 0 0 "Copy Arm" 0 23 88 1 1 1 1 1 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1
skeletonsocket 0 0 "HandSocket" 12 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1
skeletonbinding 0 0 88 "MoveX" 0 0.2 1
inputaction 2 "MoveX"
inputbinding "MoveX" 0 32 0 1 0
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
| `skeletonbone <modelSavedId> <skeletonIndex> <boneIndex> <parentIndex> <16 matrix floats>` | Editor bone reparent edit on an imported joint. The 16 floats are the `localOffset` 4×4 matrix in column-major order. |
| `skeletonjoint <modelSavedId> <skeletonIndex> <boneIndex> <control> "<name>"` | Editor-edited imported joint name and/or control flag. `control` is `0`/`1`; `name` is the current joint name. |
| `skeletoncontrol <modelSavedId> <skeletonIndex> <boneIndex> <parentIndex> "<name>" <16 matrix floats>` | Editor-created control joint appended to the skeleton. The 16 floats are its effective local bind transform relative to `parentIndex`, in column-major order. |
| `skeletonboneadd <modelSavedId> <skeletonIndex> <boneIndex> <parentIndex> "<name>" <16 matrix floats>` | Editor-created deform joint appended to the skeleton. The 16 floats are its effective local bind transform relative to `parentIndex`, in column-major order. |
| `skeletonik <modelSavedId> <skeletonIndex> <endBone> <targetBone> <chainLength> <iterations> <enabled> "<name>" [type chainRootBone poleBone poleX poleY poleZ weight maxAngleDegrees stretch switchAction]` | Editor-authored IK solver. `chainLength` is the number of parent joints above `endBone` that may rotate toward `targetBone`; optional tail: `type` 0 Two Bone, 1 CCD, 2 FABRIK, 3 Aim; `chainRootBone`/`poleBone` are joint indices or `-1`; limits/weight/stretch apply to the target pose; optional `switchAction` blends FK (0) to IK (1). Legacy rows without the tail load as CCD defaults. |
| `skeletonrigconstraint <modelSavedId> <skeletonIndex> "<name>" <type> <targetBone> <sourceBone> <copyPosition> <copyRotation> <copyScale> <weight> <enabled> <16 matrix floats>` | Editor-authored animation-space constraint. `type`: 0 Copy Transform, 1 Aim, 2 Parent. The 16 floats are the source-space offset matrix in column-major order. |
| `skeletonsocket <modelSavedId> <skeletonIndex> "<name>" <boneIndex> <16 matrix floats>` | Named socket attached to a joint; the 16 floats are its bone-local transform in column-major order. |
| `skeletonbinding <modelSavedId> <skeletonIndex> <boneIndex> "<actionName>" <channel> <scale> <enabled> [target "<targetName>"]` | Control-bone input binding. `channel`: 0 PositionX, 1 PositionY, 2 PositionZ, 3 RotationX, 4 RotationY, 5 RotationZ, 6 ScaleUniform; optional `target`: 0 BoneChannel, 1 Animation Parameter (by name), 2 IK Solver Weight (by solver name). |
| `skeletonstyle <modelSavedId> <skeletonIndex> <boneIndex> <shape> <r> <g> <b> <size>` | Control-bone editor shape/color/size. `shape`: 0 None, 1 Circle, 2 Square, 3 Diamond, 4 Cross. |
| `skeletonhumanoid <modelSavedId> <skeletonIndex> <19 role indices>` | Humanoid profile: hips, spine, chest, neck, head, left shoulder/upper arm/lower arm/hand, right shoulder/upper arm/lower arm/hand, left upper leg/lower leg/foot, right upper leg/lower leg/foot. `-1` = unassigned. |
| `retargetanim <savedId> <modelSavedId> <skeletonIndex> <duration> "<name>" <channelCount>` | Generated animation clip header (humanoid retargeting). Followed by channel and key rows. |
| `retargetchannel <animSavedId> <channelIndex> <nodeIndex> <path> <interpolation> <keyCount>` | Generated clip channel. `path`: 0 Translation, 1 Rotation, 2 Scale; `interpolation`: 0 Step, 1 Linear, 2 CubicSpline. |
| `retargetkey <animSavedId> <channelIndex> <keyIndex> <time> <x> <y> <z> <w>` | Generated clip keyframe value (translation/scale use xyz; rotation uses xyzw quaternion). Generated clips are appended to the target model's animation list and remapped on project load. |
| `inputcontext "<name>" <enabled>` | Named input context with enabled state. |
| `inputaction <type> "<name>" ["<context>" <enabled> <deadZone> <composite> <up> <down> <left> <right>]` | Project input action. `type`: 0 Bool, 1 Trigger, 2 Axis1D, 3 Axis2D; optional tail adds context, enabled flag, dead zone, composite type (0 None, 1 2D Keys) and composite GLFW key codes. Old rows without the tail default to context `Gameplay`, enabled, dead zone 0.2. |
| `inputbinding "<actionName>" <type> <code> <component> <scale> <invert> [modifier]` | Binding on a previously listed input action. `type`: 0 Key, 1 MouseButton, 2 GamepadButton, 3 GamepadAxis, 4 MouseAxis; `code` is a GLFW key/button id or joystick axis index; `component` selects Axis2D X/Y (or mouse/axis component); `invert` is `0`/`1`; optional `modifier`: 0 None, 1 Shift, 2 Ctrl, 3 Alt. |

### Asset ID Remapping

Asset IDs are process-local pool indices and are **not stable across sessions**. The manifest stores the IDs that the saved scene refers to and enough ownership information to rebuild them on load:

1. `ProjectLoad` loads each `model` entry through `AssetRegistry::ModelLoad` and builds `saved model ID → new model ID`.
2. Skeleton edits are applied to the newly loaded skeletons: editor-created control and deform bones are appended in bone-index order and their hierarchy/transforms restored, then bone reparent edits are applied parent-before-child with duplicate/cycle validation, and IK solvers, rig constraints, sockets and control bindings are restored. Input actions are restored into `InputSystem`. Rows with conflicting edits or cycles fail the load.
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
| `followcamera2` | Optional extended follow camera: mode, lock target, aim action, shoulder offset, aim distance scale/FOV, collision layer/mask, shake defaults. Older `followcamera` rows remain valid. |
| `character2` / `characterstrings2` / `characterfoot2` | Extended character controller: shape/box extents, movement mode and mode speeds, slide deceleration, variable jump settings, interaction distance, Slide/DropThrough/Interact actions, and per-foot ground-normal alignment. |
| `rigidbody2` | Optional rigid body extension: one-way platform flag and surface name. |
| `animblend` / `animevent2` / `animlayer3` | Animation state arbitrary blend nodes, event payloads, and painted per-bone layer masks. |
| `animevent3` | `entity stateIndex eventIndex payloadType priority enabled` — extended state-event typing, priority and enabled flag. `payloadType`: 0 String, 1 Float, 2 Int, 3 Bool, 4 Vector2, 5 Vector3. |
| `animeventdef` | `entity index payloadType priority enabled graphX graphY "Name" "DefaultPayload" "Description"` — graph-level typed event definition and saved Event Graph node position. |
| `animeventlink` | `entity index sourceType enabled "SourceState" transitionIndex time useCondition conditionCompare conditionThreshold usePayloadOverride "Event" "ConditionParameter" "PayloadOverride"` — event-graph edge. `sourceType`: 0 StateTime, 1 StateEnter, 2 StateExit, 3 TransitionStart, 4 TransitionEnd, 5 GraphEnter, 6 GraphExit, 7 Manual. `conditionCompare` matches transition compare (0 Greater, 1 Less, 2 True, 3 False, 4 Trigger). |
| `animeventgraph` | `entity panX panY zoom` — saved Event Graph canvas view. |
| `characterfoot3` | `entity footIndex enabled alignToGround raycastDistance groundOffset weight "Name" "FootBone" "ControlBone" "ChainRootBone"` — arbitrary foot IK entry. Legacy `characterfoot`/`characterfoot2` rows remain loadable and populate the first two entries. |
| `animation` | `entity animationAssetId time speed loop playing` — `animationAssetId` of `INVALID_ASSET_ID`/`4294967295` means use the model's primary clip; flags are `0`/`1`. |
| `animcurrent` | `entity "StateName"` — current state for the list-based animation state machine. |
| `animparam` | `entity "Name" type value defaultValue` — state-machine parameter; `type`: 0 Bool, 1 Float, 2 Trigger. |
| `animstate` | `entity "Name" clip secondClip "blendParameter" loop speed rootMotion bindPose eventCount [eventTime "eventName"]...` — animation state. `SecondClip` + `blendParameter` form a 1D blend state; events fire when playback crosses their time. |
| `animtransition` | `entity "fromState" "toState" "parameter" compare threshold duration` — transition rule; empty `fromState` matches any state; `compare`: 0 Greater, 1 Less, 2 True, 3 False, 4 Trigger; `duration` is the crossfade seconds. |
| `animlayer` | `entity "Name" clip "blendParameter" weight additive enabled` — layer clip applied over the base pose (additive or weighted). |
| `socketattach` | `entity targetEntity skeletonSlot "socket" offsetPosXYZ offsetRotXYZ offsetScaleXYZ` — component that follows a socket on the target rig each frame. |
| `script` | `entity scriptAssetId` — one line per Lua/node-graph script attached to the entity. Multiple lines are allowed. |
| `behavior` | `entity "BehaviorName"` — one line per native C++ behavior name. |
| `rigidbody` | `entity motion mass friction restitution gravityScale enabled [collisionLayer collisionMask]` — `motion`: 0 Static, 1 Kinematic, 2 Dynamic; flags are `0`/`1`. New saves write collision layer/mask (`0..31`, 32-bit mask). Legacy scenes may end with a single `legacyRagdoll` flag; when set to `1`, loading migrates it to a full-skeleton physics solver. |
| `solver` | `entity "Name" type skeletonSlot rootBone depth includeControlBones enabled gravityScale linearDamping angularDamping [driveStrength driveDamping maxDriveForce]` — per-entity physical animation solver; `type`: 0 Ragdoll, 1 Physical Animation; `rootBone = -1` covers the whole skeleton slot; `depth = -1` covers all descendants (0 = root only). The trailing drive trio is optional for older saves and controls the spring drive used by Physical Animation solvers. |
| `solverbone` | `entity "solverName" skeletonSlot boneIndex massScale gravityScale linearDamping angularDamping driveStrengthScale collisionEnabled collisionLayer collisionMask` — per-bone override belonging to a solver (falls back to the first solver when the name is missing). Damping `< 0` keeps the solver default; `collisionLayer` is `0..31` (`4294967295` inherits the entity body layer) and `collisionMask` is a 32-bit mask. |
| `collider` | `entity "Name" target skeletonSlot boneIndex shape shapeSizeX shapeSizeY shapeSizeZ radius height localPosXYZ localRotXYZ enabled [pointCount [hullPointsXYZ...] sensor collisionLayer collisionMask]` — `target`: 0 Entity, 1 Bone; `shape`: 0 Box, 1 Sphere, 2 Capsule, 3 Convex Hull. `pointCount` is the convex-hull source point count (`0` for other shapes); convex hull records append collider-local source points used to build the Jolt hull. Optional trailing values: sensor (`0`/`1`, sensor shapes generate contact events without physical response), collision layer (`0..31`), collision mask (32-bit). |
| `constraint` | `entity "Name" type bodyAEntity legacyACollider bodyBEntity legacyBCollider anchorAXYZ anchorBXYZ axisXYZ limitsMin limitsMax coneAngle friction priority enabled bodyASkeletonSlot bodyABoneIndex bodyBSkeletonSlot bodyBBoneIndex [collideConnected motorEnabled motorFrequency motorDamping motorTarget motorMaxForce]` — `type`: 0 Fixed, 1 Point, 2 Hinge, 3 Slider, 4 SwingTwist. Current files write `legacyACollider`/`legacyBCollider` as `-1` and encode endpoints with the trailing skeleton-slot/bone-index pairs (`skeletonSlot = -1`/`boneIndex = -1` means the entity compound body; `boneIndex >= 0` means that skeleton joint). Optional trailing values control whether connected bodies collide and hinge/twist/slider motor drive (target in degrees for hinge/twist or meters for slider). Legacy files without the trailing pairs resolve `legacyXCollider >= 0` to the matching bone collider on load and convert anchors/axis to bone-local space. |

### Load/Save Behavior

- `Scene::SaveToString` writes live entities in registry iteration order, with all components listed above. `RigidBodyComponent` data (body settings, physics solvers, colliders including convex hull points, constraints) is included.
- `Scene::LoadFromString` validates the header, rejects duplicate entity IDs and unknown references, creates entities with remapped runtime IDs, restores parent/child links, then attaches components. It returns a `saved → runtime` entity remap used for selected entity restoration.
- `AnimationComponent` runtime fields (`PhysicsOverrides`, `PreviousState`/`PreviousTime`, transition progress, `PendingState`, `ActiveEvents`, event dispatch queue/trace/sequence and transition-event state, IK preview overrides) are **not** saved; they are cleared/rebuilt from animation and physics solver simulation each session. State-machine parameters, states, transitions, layers, event definitions/bindings and Event Graph view layout are saved.
- Play/Stop uses the same serializer: Play captures a `SceneSnapshot` string and selection; Stop loads that string back and remaps the selection. Undo/redo history also stores these snapshots.
- `Scene::LoadFromString` itself preserves asset IDs; `ProjectLoad` then remaps them and handles unknown references: unknown models become invalid hidden meshes, unknown material overrides are dropped with a warning, unknown animations become invalid (falling back to the model's primary clip), and scripts not listed in the manifest are dropped with a warning.
- Scene files do not store skeleton rig data; those edits are manifest `skeletonbone`, `skeletonjoint`, `skeletoncontrol`, `skeletonboneadd`, `skeletonik`, `skeletonrigconstraint`, `skeletonsocket`, `skeletonbinding`, `skeletonstyle` and `skeletonhumanoid` records applied when the project loads. Editor-generated retargeted clips use `retargetanim`/`retargetchannel`/`retargetkey` records and are appended to the target model's animation list on load.
- Character controllers are scene records: `character` (body, movement, input/parameter metadata, skeleton slot, camera settings), `characterstrings` (action/parameter names), `characterfoot3` (arbitrary foot IK entries; legacy `characterfoot`/`characterfoot2` rows populate the first two entries), and `followcamera` (target, distance, pivot, sensitivity, collision, runtime yaw/pitch). Animation state extensions use `animstate2` (extra 2D blend clips, speed parameter, root-motion mode/lock, graph position), `animtransition2` (multiple conditions, exit time, offset, interrupt, easing), `animlayer2` (bone-mask root/depth), and the `animevent*` records for event-graph definitions, bindings, extended state events and saved canvas view. Older scene files without these rows still load.

## Layouts and Theme

When a project is opened, the editor's main window uses `<project>/Layouts/imgui.ini` as its ImGui layout file. Additional editor state is stored under `Layouts/`:

- `imgui.ini` — main editor docked window positions/sizes and ImGui window state.
- `imgui.layouts` — named workspace dock layouts, active layout, and per-workspace panel visibility masks for the **Scene** and **Animation** workspaces.
- `imgui.theme` — palette preset, style preset and custom background/accent colors.
- `asset-editor.layouts` — Asset Editor named layouts (`Asset`, `Animation`, `Character` and custom layouts), active layout, panel visibility masks and dock trees for the **Hierarchy**, **Viewport**, **Inspector**, and **Animation Graph** panels.

These files are project data and are written when layouts/themes change and when the editor closes. **Reset Layout** resets the active workspace's dock layout and visibility defaults. Deleting the `Layouts` folder restores defaults on next open.

## Project C++ Gameplay

Each project has `<project>/Source/Gameplay.cpp`. It is independent of the engine's Premake workspace and compiled by the editor's **Build Gameplay** action into `<project>/Build/Gameplay.dll` or `<project>/Build/libGameplay.so`. The module is loaded from that path when a project is opened in the editor or player; when the binary changes, it is hot-reloaded. See [SCRIPTING.md](SCRIPTING.md) for the ABI, source/build details and limitations.

## Limitations and Notes

- Project save copies scene-referenced models/standalone textures and all loaded scripts. Unattached scripts are retained, but unused models/textures loaded during the session are not automatically copied unless referenced by the scene (or texture overrides).
- Material overrides are saved in the scene but are only usable if their material/target textures resolve through the manifest's ownership tables. A material override owned by no loaded model is warned about and dropped on load.
- The engine does not lock files; avoid saving while another process is writing the same project.
- `project.rune` and scene files are plain text and merge-friendly, but asset ID values in a scene are session IDs and only meaningful together with the matching manifest ownership records. Do not edit IDs by hand unless you also update the manifest.
