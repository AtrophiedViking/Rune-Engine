# Editor Guide

The editor is the `ClientLayer` opened inside `Client` when a project is selected in the launcher. It uses a docked Dear ImGui workspace (docking build) over an offscreen Vulkan viewport.

## Launcher

On startup with no project, `LauncherLayer` shows a centered window:

- **Open Existing Project** — type/pick a folder, then **Open Project**. The folder must contain `project.rune` and the manifest's scene file. Standard subfolders are created if missing.
- **Create New Project** — enter a name and location (default `~/RuneProjects`; `Browse...` uses the native folder picker) and click **Create Project**. The folder `<location>/<name>` is created with starter scene, `Source/Gameplay.cpp`, asset folders and layouts, then opened.
- The launcher window closes after handing the project to an editor window. **Esc** closes the launcher.

For player-only startup and CLI behavior, see [PROJECTS.md](PROJECTS.md).

### Direct editor launch and QA flags

`Client --project <folder>` launches the standalone player. To open the editor directly without the Launcher:

```
Client --editor --project <folder> [--open-asset <entityName|*>]
       [--asset-bone <boneName>]
       [--asset-tab overview|body|move|input|anim|ik|cam|debug]
       [--asset-layout Asset|Animation|Character]
       [--asset-panel Hierarchy|Viewport|Inspector|Animation Graph|Timeline|
                      Asset Overview|Asset Browser|Materials|Character|Physics|Input|Validation]
       [--preview-character]
```

- `--editor` opens the editor window directly on the project (`--editor <folder>` also works).
- `--open-asset <name>` (alias `--open-rig`) automatically opens the Asset Editor for a matched entity name; `*` picks the first rigged entity.
- `--asset-bone <name>` (alias `--rig-bone`) selects a skeleton joint by name when the Asset Editor opens (implies `--open-asset *` when no rig target is given), making the Bone Physics inspector and constraint gizmo deterministic to reach.
- `--asset-tab <name>` (alias `--rig-tab`) selects a character-controller tab when the Asset Editor opens.
- `--asset-layout <name>` activates a named Asset Editor layout (for example `Asset`, `Animation`, or `Character`).
- `--asset-panel <name>` opens/focuses a specific Asset Editor panel tab (for example `Materials`, `Timeline`, `Asset Browser`, `Validation`).
- `--preview-character` enables Asset Editor character preview immediately (and implies `--open-asset *` when no target is given).

These flags make visual/QA runs deterministic without clicking through the Launcher, Scene Graph context menu, or tabs.

## Main Menus

| Menu | Items |
|------|-------|
| **File** | New Scene, Open Project... (`Ctrl+O`), Save Project (`Ctrl+S`), Save Project As... (`Ctrl+Shift+S`), Exit |
| **Edit** | Undo (`Ctrl+Z`), Redo (`Ctrl+Y` or `Ctrl+Shift+Z`), Theme submenu |
| **Edit > Theme** | Colors submenu with palette presets, Customize... (custom background/accent), Style submenu with style presets |
| **Edit > Gameplay Source (C++)** | Opens Script Editor in C++ Gameplay mode |
| **View** | Show/hide Scene Graph, Viewport, Inspector, Physics, Console, Asset Drawer, Script Editor, Node Editor, Transform Gizmo; Frame Selected (`F`); Orthographic View (`Numpad 5`); Reset Viewport Camera; Reset Layout |
| **Renderer** | Lighting Method (Unlit, Lambert, Blinn-Phong, PBR, Full BSDF); Full BSDF Pipeline toggle; Global Illumination (SSR + SSGI) toggle; Physics Debug submenu; pipeline status |

Global shortcuts: `Ctrl+S` saves, `Ctrl+Shift+S` saves as, `Ctrl+O` opens a project, `Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z` undo/redo. While a text field is focused, Undo/Redo/Escape are left to the field, but project open/save shortcuts still work.

## Workspaces and Layouts

A ribbon below the menu bar switches between two workspaces:

- **Scene** — default editing layout (Scene Graph, Viewport, Inspector, Console, Asset Drawer, Physics, Script Editor, Node Editor as visible).
- **Animation** — focused rig/animation layout (Scene Graph, Viewport, Inspector, Physics, etc.) with its own dock space and visibility defaults.

Each workspace stores its own ImGui dock-space ID, dock layout and panel visibility mask. **Reset Layout** (View menu or ribbon) resets the active workspace to defaults. Layout state persists under the project's `Layouts/` folder (`imgui.ini`, `imgui.layouts`, `imgui.theme`) and is saved on changes and when the editor closes. Panels can also be toggled from the View menu; closing a panel updates the active workspace's visibility mask.

Theme settings are project-scoped and apply live to the ImGui style and the embedded TextEditor palettes.

## Panels

### Scene Graph

The Scene Graph shows the entity hierarchy (`HierarchyComponent` roots and children), plus expandable sections for each entity's entity colliders. Skeleton bones, rig editing, bone colliders and constraints live in the dedicated Asset Editor window opened from a rigged mesh.

- **Selection** — clicking an entity selects it for Inspector/physics; selecting an entity collider focuses that collider in the Inspector.
- **Create entities** — right-click empty space or use the tree's Add Entity menu to add entities, meshes (from loaded models), lights and cameras.
- **Entity context menu** — add Mesh, Light, Camera, Collider (Box/Sphere/Capsule/Convex Hull), Script (attach existing `[Lua]`/`[Graph]`, New Lua Script, New Node Graph), Native Behaviors (C++); remove individual entity colliders/scripts/behaviors. Meshes with a rig expose **Open Asset Editor**.
- **Drag-and-drop reparenting** — drag an entity onto another entity to reparent it while preserving world pose.

### Asset Editor

The Asset Editor opens in its own window (a dedicated `RigEditorLayer`) for editing an entity's rig, character, animation graph and physics assets without putting bones in the Scene Graph. Right-click a mesh entity that has a rig in the Scene Graph and choose **Open Asset Editor**. Re-opening for another mesh switches the existing Asset Editor window; closing it leaves the main editor open.

The window uses a dock layout with **Hierarchy**, **Viewport**, **Inspector**, **Animation Graph**, **Timeline**, **Asset Overview**, **Asset Browser**, **Materials**, **Character**, **Physics**, **Input**, and **Validation** panels. Drag panel tabs to rearrange or tab them together; close a panel with its tab `X` and re-open it from the **View** menu. The **Layouts** ribbon (toolbar) and **Layout** menu manage named workspaces: the built-ins are **Asset**, **Animation**, and **Character**. `+` creates a layout from the current docking arrangement, right-click a layout button to rename or close it, and **Reset** restores the default arrangement. Asset Editor layouts are saved separately in `<project>/Layouts/asset-editor.layouts`; the active layout restores the panel visibility, dock tree and split ratios.

The Asset Editor opens for any mesh entity, including non-skinned meshes with no skeleton. Use **Asset Browser** to select and open models, skeletons, materials, textures, animation clips and scripts even when they are not on the current entity (opening an owned asset switches the editor to an entity using its model, adding the model to the scene if needed).

The dockable panels are:

- **Hierarchy** — entity, model, and skeleton (with a skeleton-slot selector when a model has multiple skeletons), plus the expandable joint tree. Click a bone to select it.
  - **Adding, renaming and deleting bones** — right-click a bone for **Add Child Bone**, **Rename Bone**, and **Delete Bone** (or **Delete Bone and Children** when it has children). Right-click empty hierarchy space to add a root bone. Added bones are editable and can be deleted; imported bones cannot be deleted. Selecting a bone exposes an editable **Name** field and **Control Bone** checkbox in the Inspector. Deleting an editor-created bone remaps colliders, constraints, bone overrides, and IK solvers; constraints referencing a removed bone are discarded.
  - **Control bones** — check **Control Bone** on any selected bone to mark it non-deforming. Control bones do not skin vertices, are excluded from physics solvers unless included explicitly, can drive IK, can be positioned when editor-created, can be selected as constraint endpoints (including constraints to entity bodies and other entities' bones), and can be added to or root a physics solver so they participate in simulation. They are marked `[Control]` in the hierarchy.
  - **Reparenting** — drag a bone onto another bone in the same skeleton. Its sampled world transform is preserved through a stored local offset; dropped edits are applied after the tree draw and reflected immediately.
  - **Persistence** — reparent edits set `SkeletonJoint::reparented` and `localOffset`; imported-joint renames and control toggles save as `skeletonjoint` rows; project save writes reparent edits as `skeletonbone` rows, editor-created control bones as `skeletoncontrol` rows, editor-created deform bones as `skeletonboneadd` rows, IK solvers (type, chain root, pole, weight, angle limits, stretch) as `skeletonik` rows, animation-space constraints as `skeletonrigconstraint` rows, sockets as `skeletonsocket` rows, control bindings as `skeletonbinding` rows, and input actions/bindings as `inputaction`/`inputbinding` rows. Project load restores created joints before joint/reparent edits and solvers, constraints, sockets and bindings after the hierarchy. State-machine parameters/states/transitions/layers and physics bone overrides save in the scene (`animparam`, `animstate`, `animtransition`, `animlayer`, `solverbone`).
- **Viewport** — isolated preview of only the asset/rig entity, with its own camera and player controls.
  - **Bones** — the **Overlays** popup **Bones** toggle shows the full skeleton: deform bones in pale blue, control bones in cyan, the selected bone in yellow, and IK end/target links in magenta. Colliders and constraints remain selected-bone-only. The same **Bones** toggle is available under **Renderer > Physics Debug** for the main Viewport.
  - **Camera** — MMB orbit, Shift+MMB pan, wheel zoom, Numpad 1/3/7 views, Numpad 5 orthographic, and F/Home/Numpad `.` to frame the rig entity or selected bone.
  - **Overlays** — the toolbar **Overlays** popup groups viewport toggles: **Bones** (deform bones pale blue, control bones cyan, selected bone yellow), **IK Links**, **Sockets**, **Rig Constraints**, **Solver Bones**, **Control Shapes**, and **Character Debug**. Colliders and physics constraints remain selected-bone-only.
  - **Selection and gizmos** — click a bone in the viewport to select it. **Move** / **Rotate** / **Scale** and **Local** control the selected bone's transform gizmo; **Collider Gizmo** edits the selected bone collider's local transform. **Constraint Gizmo** edits the active constraint handle chosen under Inspector **Bone Physics > Constraints**: **Anchor A Gizmo** / **Anchor B Gizmo** translate that endpoint's local anchor in its body frame, and **Axis Gizmo** (Hinge/Slider/Swing Twist) rotates the constraint axis in Endpoint A's frame around the anchor. Newly added constraints auto-select Anchor A and enable Constraint Gizmo. Gizmo and inspector drags are recorded in Asset Editor undo/redo.
  - **Preview** — **Preview Physics** temporarily simulates the rig inside the Asset Editor without starting Play; per-IK **Preview Enabled** / **Preview Weight** overrides are available in IK Solver entries. **Preview Character** drives the Character Controller (input movement/jump, foot IK, animation parameters) live in the rig viewport. Preview movement is relative to the Asset Editor camera's yaw and the scene follow camera is not updated or moved during preview.
  - **Toolbar** — **Frame** recentres on the selected bone (or the rig entity's mesh bounds when no bone is selected); **Undo** / **Redo** (Ctrl+Z / Ctrl+Y) step through up to 64 rig snapshots.
- **Inspector** — focuses on the selected bone: editable name, **Control Bone** checkbox, parent/children, bind-pose and current-pose details, control-bone transform and **Control Shape** fields for control bones, and **Sockets**. Non-skinned meshes show model summary and point to Materials/Timeline/Asset panels. Entity systems live in the dedicated panels below.

- **Animation Graph** — the standalone dockable widget for authoring the state machine and event graph together. Toolbar **View** switches **Both** (side-by-side State Graph and Event Graph panes), **State** or **Event**. Both panes share selection: selecting a state node shows its State Enter/Exit/Time sources in the Event Graph and highlights bound events; selecting a transition arrow shows its Transition Start/End sources and bound events; clicking an Event Graph source selects the matching state or transition. Selected State/Transition details provide **Link Event** buttons that arm Event Link mode with that source, then clicking an Event definition node creates the binding.
  - **State Graph authoring** — Ctrl+click multi-selects states, left-drag on empty canvas box-selects, and clicking any selected state drags the whole selection. **Snap** snaps dragged nodes to a 32 px grid. Toolbar **Copy/Paste/Duplicate/Delete**, **Align...** (Align X/Y, Distribute X/Y), **Auto Layout**, **Reset View**, and a state search box (Enter centres the first match) are available; Ctrl+C/V/D and Delete work in the focused graph. Transitions show condition summaries plus bound event names; selecting a transition opens the inline **Transition Conditions** editor for From/To, crossfade, offset, exit time, interrupt, easing, AND/OR condition list and Remove Transition (event bindings are remapped).
  - **Live debug & test** — **Live Debug & Test** shows current/previous state, transition progress, active events, editable test parameter controls (float/bool/trigger) and **Emit** buttons for event definitions with optional payload override. Active/previous states and live transitions are highlighted on the State Graph; recently dispatched events and their edges pulse on the Event Graph. **Event Trace** records priority-ordered dispatch/consumption.
  - **Bone mask painting** — in the Animation Controller's Layers section, **Enable Bone Mask Painting** opens the brush canvas: click/drag paints included bones, Ctrl/right-drag erases, with brush radius, Paint/Erase modes, Fill All and Invert. Painted bones drive only that layer.
- **Timeline** — playback and clip inspection for the entity's `AnimationComponent`: Play/Pause, Stop, frame step, Loop, Speed, Direct Clip/state preview, a clickable/drag scrubbable ruler with duration ticks, clip-local state-event and state-time event markers, clip list, active clip info and transition progress. The Animation Controller editor (direct clip, retargeting, parameters, states, transitions, layers) lives below the timeline controls.
- **Asset Overview** — metadata for the selected asset (or the current entity model): source path, mesh/vertex/index counts, material/skeleton/clip counts, bounds, skeleton joint/control/IK/socket/humanoid validation summary, material factors and assigned texture count, texture dimensions/format/owner, animation duration/channels/keyframes/generated flag, script kind/path/lines, plus quick-open buttons and inline asset lists.
- **Asset Browser** — searchable, type-filtered list of loaded models, skeletons, materials, textures, animation clips and scripts. Selecting an asset shows its actions: **Open**/add owner model to the scene, edit material override, preview clip in Timeline, inspect texture, open script in the main editor; rename material/skeleton/animation clips, duplicate any clip as an editor-generated clip, delete generated clips (clearing scene references), reset entity material overrides, and delete scripts. Imported GLB-owned data is reimport-managed; reverting an asset default or renaming an imported clip returns to the source value on reload unless saved as an override/generated asset.
- **Materials** — per-model material slot selector and full material editor (Surface, Emission, Specular & Sheen, Clearcoat, Transmission, Iridescence, Textures), writing a per-entity `MaterialOverride` saved with the scene, with Reset to Asset Default. The **Textures** section lists assigned slots, lets you inspect any loaded texture, shows a cached GPU preview, source path, dimensions/format and materials referencing it.
- **Character** — Character Controller tabs (Overview/telemetry, Body, Move, Input, Animation, IK, Camera, Debug), Humanoid Profile and IK Solvers (the same sections previously embedded in the Inspector).
- **Physics** — Physics Solvers, animation-space Rig Constraints, and selected-bone Bone Physics (colliders/constraints) sections.
- **Input** — project-wide Input Actions plus Control Bindings for the selected control bone.
- **Validation** — validation issues as clickable rows: selecting an issue selects a referenced bone (when the message names one) and focuses the related Hierarchy/Character/Physics/Input/Inspector/Timeline panel; hover shows the full message. Model-level checks are shown for non-skinned meshes.

### Viewport

The Viewport panel displays the offscreen `ViewportRenderer` color texture, with a toolbar above it:

- **Play/Stop** and state text (`Playing`/`Stopped`).
- **Gizmo** radio buttons: Move, Rotate, Scale; **Snap** and **Local** checkboxes.
- Viewport camera hint tooltip listing controls.

Camera controls (viewport focused, editor mode only):

| Input | Action |
|-------|--------|
| Middle-mouse drag | Orbit |
| Shift + middle-mouse drag | Pan |
| Mouse wheel | Zoom |
| Numpad 1 / Numpad 3 / Numpad 7 | Front / Right / Top view (Ctrl = opposite view) |
| Numpad 5 or View > Orthographic View | Toggle perspective/orthographic |
| F, Home, or Numpad `.` | Frame selected entity (View > Frame Selected) |
| W / E / R | Translate / Rotate / Scale gizmo tool (when viewport focused and not typing) |

The editor camera is independent of scene cameras. During Play the viewport uses the scene's primary `CameraComponent` (`SceneCameraGet`), disables editor camera input, hides the transform gizmo, and displays the scene from the game camera. The viewport renders the scene plus physics debug wireframes when enabled.

### Inspector

The Inspector edits the selected entity (or the focused physics item). Sections appear based on components:

- **Entity** — name, runtime ID, hierarchy parent/children; counts of entities, Jolt bodies and components when nothing is selected.
- **Mesh** — model ID/name, loaded meshes/primitives, skeleton summary, visibility, material overrides/editor (base color, metallic, roughness, texture slots and extended Full BSDF parameters).
- **Camera** — field of view, near/far clip, primary flag.
- **Directional Light** — direction, color, intensity.
- **Animation** — add/remove animation component; clip selection (Auto/Primary or clips from the model), time, speed, loop, playing. Newly added models start in their loaded bind/T pose without an `AnimationComponent`; an added component defaults to `Playing = false` and only applies the selected clip once playback is enabled or Time is scrubbed away from 0.
- **Scripts** — attached Lua/graph scripts with type labels and **Edit** buttons (graphs open Node Editor; Lua opens Script Editor); attached native behaviors.
- **Physics** — body settings, entity colliders and a solver summary (see [PHYSICS.md](design/PHYSICS.md)). Physics solvers, bone colliders, constraints and convex hull fitting are edited in the Asset Editor window's Inspector rather than the main editor Inspector.
- **Collider focused editor** — when an entity collider is selected in the Scene Graph, the Inspector shows its dedicated fields.

Most edits are tracked into undo/redo history; a continuous edit (drag, active text field) commits when interaction ends.

### Physics Panel

World-level Jolt controls:

- Shows Play state (`Play mode · Running`, `Paused`, or `Edit mode`).
- During Play: **Pause** checkbox and **Step Frame** button (steps `PhysicsWorld` by the fixed timestep while paused; disabled when not paused).
- **Gravity** vector edit with **Default** restoring `(0, -9.81, 0)`.
- **Fixed Timestep** (clamped 1/240–0.1 s, displays Hz) and **Max Sub Steps** (clamped 1–16).
- Entity/body/collider/constraint counts for diagnostics.

### Console

Displays the engine logger output (info/warn/error, including `[Lua]`, `Gameplay:` and Jolt messages). Useful for script compilation errors, hot-reload notices, physics warnings and project save/load diagnostics.

### Asset Drawer

Browses an asset source folder (defaults to the active project's `Assets` folder; **Browse...**/**Apply** can point it elsewhere for the session) and lists `.glb`/`.gltf` models and textures recursively, with a filter box, **Rescan**, and a **Hot Reload** checkbox controlling `AssetRegistry` hot reload.

- **Models**: each row shows `Not loaded`, `Loading...`, `Ready` or `Failed`, the model ID when loaded, and action buttons. **Add** loads the model asynchronously (if needed), waits for it to be ready, then adds a scene entity with `MeshComponent` (and `AnimationComponent` when the model has clips) named after the file stem. **Load** starts an async load; **Reload** reparses/reuploads an already loaded model; failed models can be reloaded and added once ready.
- **Textures**: **Load** decodes/uploads a standalone texture synchronously; loaded textures show `Watching` (hot-reload monitored by the registry). Models/textures already cached by the registry are not loaded twice.

### Script Editor

Two modes selected by radio buttons:

- **Lua Scripts** — project script selector (`[Lua]` / `[Graph]`), name field, TextEditor with Lua syntax highlighting, line/character count and save state. Hand-written Lua edits auto-save after ~0.4 s of idle and can be saved immediately with **Save**. A graph script is shown read-only with a notice to use Node Editor. Name edits regenerate a sanitized stem when saved.
- **C++ Gameplay** — selects files under `<project>/Source/` (C++ syntax highlighting), shows modified/saved state, path relative to `Source/`, error messages and build output. Edits auto-save after ~0.4 s of idle; **Save** forces a write. **Build Gameplay** saves dirty source, starts an asynchronous build and displays success/failure plus the tail of compiler output. **Create Starter Gameplay.cpp** appears when the project has no source files. If the file changes on disk, the editor reloads it when safe.

Script Editor mode can be opened directly to C++ via **Edit > Gameplay Source (C++)**.

### Node Editor

Edits `ScriptKind::NodeGraph` assets with a custom ImGui canvas.

- Script selector (`[Graph]`/`[Lua]`); selecting a Lua script shows a direction to Script Editor.
- **Name** field; **Add Node** popup; **Fit View**, **Reset View** (zoom 1, pan 0) and **Save**.
- Canvas: middle-drag pan, wheel zoom (0.3×–2.5×), grid, node header colors by category; node title and text payload fields in the properties pane when a node is selected.
- Adding nodes: button or right-click canvas → node template list (all 12 templates from [SCRIPTING.md](SCRIPTING.md)).
- Editing: drag a node body to move it; drag from an output pin to an input pin on another node (or from an input to an output) to link; the editor requires opposite pin sides, allows one incoming link per input pin, and removes duplicate links. Click a link to select it and use **Delete Link**; **Delete**/**Backspace** deletes a selected node; node context menu offers **Duplicate** and **Delete Node**.
- Auto-save regenerates Lua and saves to the `.lua` file after ~0.35 s idle; switching scripts flushes pending changes. Generated Lua and graph header format are documented in [SCRIPTING.md](SCRIPTING.md).

## Play and Stop

`PlayScene` (viewport **Play** button):

1. Commits any active inspector/gizmo edit to history and cancels drag state.
2. Captures a full scene snapshot and selected entity via `SceneSnapshot` (same text format as scene saving).
3. Resets `AnimationComponent.Time` to 0 for playing animations.
4. Sets Play state, unpauses physics, resets viewport input, initializes `LuaScriptRuntime` and `GameplayModule` play sessions, rebuilds Jolt bodies from the current scene, and logs `Play mode started`.

While playing, each update advances animation time, runs Lua scripts (and graph scripts), runs native gameplay, then steps physics (unless paused). The viewport uses the scene camera and no transform gizmo; script/behavior edits and physics debug remain available.

`StopScene`:

1. Ends Lua and gameplay sessions (triggering `onDestroy` callbacks).
2. Restores the scene from the Play snapshot and remaps the selected entity.
3. Clears physics selection, exits Play, rebuilds physics, resets input/selection focus, and logs `Play mode stopped`.

Stop is also invoked before closing the editor, switching projects, or loading a new scene.

## Undo and Redo

- Scene edits are tracked as snapshots (`SceneHistory` / `SceneSnapshot`): capture scene text plus selected entity, record changes, and restore with entity ID remapping.
- Continuous interactions (inspector drags/text edits, gizmo drags) begin a history transaction and commit when the interaction ends.
- `Ctrl+Z` undo, `Ctrl+Y` or `Ctrl+Shift+Z` redo; menu items are disabled when no history is available.
- Importing/loading a project or scene clears or resets history appropriately. Play/Stop uses the snapshot mechanism separately and does not add Play-time mutations to edit history.

## Physics Debug Visualization

**Renderer > Physics Debug** submenu:

- **Enabled** — master toggle for the wireframe overlay.
- **Bones** — draws skeleton bones, control bones and IK target links.
- **Colliders** — draws entity compound colliders (green static, blue kinematic, orange dynamic; box/sphere/capsule shapes).
- **Bone Colliders** — draws bone colliders (purple).
- **Constraints** — draws constraint visualizations.
- **Constraint Axes** — draws constraint axis lines.
- **Control Shapes** — draws control-bone shapes/colors from the skeleton asset.
- **Character Controllers** — draws the character capsule (cyan grounded, orange wall hit, yellow airborne), foot cross and optional foot IK rays/ground-normal/velocity debug arrows.
- **Character Debug** — toggles the extra ground-normal, velocity and foot-ray annotations.
- **Reset Settings** — restores defaults (all enabled except reset re-enables defaults).

The overlay is rebuilt from live ECS collider/constraint settings every frame, so it reflects edit-mode changes and Play simulation. It uses the `ColliderRenderer` and `ColliderVertex/Fragment` shaders.

## Editor Workflows

- **Add a model** — ensure the file is under `<project>/Assets/Models/` (or load from Asset Drawer's active asset root), select it in Asset Drawer and add it; or Scene Graph context menu **Add Mesh** for an already loaded model. Save Project copies referenced files and sidecars into the project.
- **Edit a material** — select the entity, use the Mesh/material section of the Inspector to edit overrides and texture slots; save Project preserves them in the scene.
- **Create a physical animation rig** — open the Asset Editor for a rigged mesh, select a bone, then use **Physics Solvers > Add Solver (Selected Bone)** or **Add Whole-Skeleton Solver**. Choose **Ragdoll** or **Physical Animation**; the solver auto-creates missing mesh-fitted convex hull colliders and aligned joints. Physical Animation solvers expose drive strength, damping, and max drive force plus per-bone overrides; switch **Depth** or **Include Control Bones** and press **Build Colliders & Joints** after changing the branch. Press Play (or **Preview Physics** in the Asset Editor) to simulate. Partial solvers leave bones outside the branch animated/kinematic.
- **Add, rename, delete or mark a control bone** — in the Asset Editor hierarchy, right-click a bone to add a child bone, rename it, or delete it, or right-click empty hierarchy space to add a root bone. With a bone selected, edit **Name** and toggle **Control Bone** in the Inspector. Project save persists added bones, renames, and control flags.
- **Reparent a bone** — right-click a mesh entity with a rig in the Scene Graph, choose **Open Asset Editor**, then drag a bone onto another bone in the same skeleton. Project save persists the edit.
- **Create a bone constraint** — open the Asset Editor window for a rigged mesh, select a bone, then use **Add Constraint to Parent** or **Constrain to Entity Body (Fixed)** in the Asset Editor Inspector's **Bone Physics** section, or edit an existing constraint's endpoints to any entity/bone (including control bones) on any entity. Constraints also support collide-connected and motor drive (frequency/damping/target/max force). Anchor and axis values can be typed in the constraint fields or dragged in the viewport through **Anchor A Gizmo**, **Anchor B Gizmo** and **Axis Gizmo** (see Rig Viewport selection and gizmos).
- **Set up IK** — add an IK solver on a bone, choose Two Bone/CCD/FABRIK/Aim, target, chain root/length, pole, weight, iteration count, and stretch; **Auto IK Chain** creates a control and solver in one click. Link an input action under **IK/FK Switch Action** to blend FK to IK. For manual foot placement, create an independent root control bone, target it from a Two Bone/CCD IK solver, and call `rune.placeFootIK` (or `FootPlacementSolve` in C++).
- **Create a playable character** — open the Asset Editor for a rigged mesh, use **Set Up Character (Auto)** (or **Top Down** / **Side Scroller**), then toggle **Preview Character** in the Asset Editor or press **Play** in the main Viewport. WASD/left stick moves camera-relative with speed/grounded/jump/crouch animation parameters, space/A jumps with coyote time and jump buffering, Shift sprints, Ctrl crouches, and foot IK targets are placed by down-raycasts while grounded. Model forward is auto-detected from mesh bounds (so +Z-facing glTF characters turn and run visually forward; override or re-detect under **Debug > Model Forward Offset**), and gamepad left-stick up maps to forward. During **Preview Character**, movement and optional Face Camera use the Asset Editor viewport's yaw and no scene camera is touched. During **Play** or in a standalone player, the linked `FollowCameraComponent` owns camera placement and rotates with its Look action (arrow keys/right stick/mouse axes); character Facing Mode only rotates the character and never writes camera yaw. All setup data and runtime settings save in the scene; humanoid roles, foot IK style and input actions save in `project.rune`.
- **Character movement and camera controls** — in the Asset Editor **Body** tab choose Capsule/Sphere/Box and movement mode (Grounded/Ladder/Swim/Fly/Slide). **Move** configures mode speeds, slide deceleration, variable jump height, interaction distance, and action bindings for Slide/DropThrough/Interact; **IK** has an arbitrary list of named foot IK entries (humanoid 2, quadruped/multi-leg 3+) with Add/Remove/Move Up/Move Down, per-entry foot/control/chain-root bones, ray distance, ground offset, weight, ground-normal alignment, and live grounded/applied status. Ground bodies expose **Surface** and **One-Way Platform** in the Inspector Physics section; surface friction scales movement speed/acceleration and DropThrough temporarily ignores one-way bodies. Ground velocity/yaw carries the character, and **Cam** supports Follow/Shoulder/Aim/Lock-On modes, aim FOV zoom, collision layer/mask, lock target ID and shake testing. The Overview **Setup Presets** section saves/loads custom character presets and exports telemetry CSV with event markers.
- **Bind controls to input** — define actions/contexts under **Input Actions** in the Asset Editor using **Bind** capture (press a key/button), set composites/dead zones/modifiers, then on a control bone add **Control Bindings** mapping an action to a bone channel, animation parameter, or IK weight. Actions also support Hold/Tap/Repeat behavior, response curves, required-held-action chords, per-device profiles, and duplicate-binding conflict warnings. Scripts/native gameplay read the same action map through `rune.getAction`/`getAxis2D` or the host input callbacks.
- **Attach an entity to a socket** — add a socket to a bone, then attach another entity at runtime with `rune.attachToSocket(entity, rigEntity, slot, socket, ...)` or read its world transform with `rune.getSocketPosition`/`getSocketTransform`.
- **Animate with a state machine** — in the Asset Editor **Animation Graph** panel, choose **Both**, **State** or **Event** and lay out states in the **State Graph** with **Link Transition** (click source then target). Drag state nodes, middle-drag pan, wheel zoom, or use **Auto Layout** / **Reset View**. State and transition nodes share selection with the Event Graph; selected state/transition details list bound events and **Link Event** buttons that arm the Event Graph source for the next event node click. Add parameters, states (1D/2D blend clips or arbitrary weighted **Blend Nodes**, speed parameter, root-motion mode, events with payloads), multi-condition transitions (exit time, offset, interrupt, easing) and masked layers in the Animation Controller inspector. Scripts drive the machine with `rune.setAnimParameter`, `rune.setAnimTrigger`, `rune.setAnimState`, and consume events with `rune.consumeAnimEvent` / `rune.consumeAnimEventData` / `rune.consumeAnimEventRecord`.
- **Author event-graph events** — in the **Animation Graph** panel **Event Graph** pane, use **Add Event** to create a typed definition (String/Float/Int/Bool/Vector2/Vector3, default payload, priority, enabled), then **Link Event Edge** and click a source node and an event node, or use a state/transition **Link Event** shortcut in the State Graph pane. Visible sources follow shared selection and bound events; Graph sources include Graph Enter/Exit, State Enter/Exit/Time (any or specific state), and Transition Start/End (any or specific index). Select an edge to edit condition parameter/compare/threshold and payload override, or double-click its label. The pane validates graph references and payload syntax; **Event Trace** shows priority-ordered dispatch/consumption. Graph-level/manual events can be emitted with `rune.emitAnimEvent`.
- **Retarget a humanoid clip across skeletons** — give the source and target skeletons valid **Humanoid Profile** role maps (validation reports missing required roles, out-of-range bones and duplicate assignments; **Auto-Detect / Repair** handles common Mixamo/glTF naming). In the Asset Editor **Animation Controller**, open **Retarget Animation (Humanoid)**, choose the source model/slot/clip, sample rate, root translation handling and scale (`0 = auto` from hips/head proportions), then click **Retarget Clip to Current Skeleton**. The generated clip uses target node indices, is added to the target model's clip list and project save, and is assigned as the current **Direct Clip**. C++ callers can use `AnimationRetargetHumanoid` and `AssetRegistry::AnimationAdd` directly.
- **Hot reload** — Lua edits auto-save and reload while playing; node graph edits auto-save and reload; C++ gameplay builds are detected and reloaded by the module loader. See [SCRIPTING.md](SCRIPTING.md).

## Known Editor Limits

- Scene Graph/Inspector and physics drag operations mutate the scene in edit mode; Play disables gizmo editing and camera controls. Some editor actions (new scene/project, Play) stop active Play first.
- There is no multi-entity selection, copy/paste/prefab system, or asset import wizard; models are imported by placing `.glb`/`.gltf` files in the project assets folder (and optionally sidecars) and loading them through the Asset Drawer.
- The launcher creates/opens folders only; project renaming/moving is done outside the editor.
- Play snapshot restoration rebuilds entities from text, so runtime-only component state not serialized (for example `BoneTransformOverride`) is discarded on Stop.
- **Automated character QA** — run `Client.exe --project <folder> --qa-character smoke --qa-report <file>` to execute a deterministic player simulation (grounding, movement, variable jump/landing, fly-mode hook, drop-through, camera shake, raycast/sphere/capsule/overlap queries, preset round trip, multi-foot IK entry solving, event-graph priority/condition/transition/manual-event/validation/round-trip checks, scene serialization round trip, humanoid validation/cross-skeleton retargeting, generated-clip manifest round trip and input defaults). The process exits non-zero when any check fails.
- Constraint handles support translation of Anchor A/Anchor B and rotation of the constraint axis; limits, cone angle, friction and motor settings remain Inspector fields. Retargeting uses the humanoid role maps and bakes a sampled clip (default 30 Hz); non-humanoid or bone-name-only retargeting without role maps is not supported.
