# Editor Guide

The editor is the `ClientLayer` opened inside `Client` when a project is selected in the launcher. It uses a docked Dear ImGui workspace (docking build) over an offscreen Vulkan viewport.

## Launcher

On startup with no project, `LauncherLayer` shows a centered window:

- **Open Existing Project** — type/pick a folder, then **Open Project**. The folder must contain `project.rune` and the manifest's scene file. Standard subfolders are created if missing.
- **Create New Project** — enter a name and location (default `~/RuneProjects`; `Browse...` uses the native folder picker) and click **Create Project**. The folder `<location>/<name>` is created with starter scene, `Source/Gameplay.cpp`, asset folders and layouts, then opened.
- The launcher window closes after handing the project to an editor window. **Esc** closes the launcher.

For player-only startup and CLI behavior, see [PROJECTS.md](PROJECTS.md).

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

The Scene Graph shows the entity hierarchy (`HierarchyComponent` roots and children), plus expandable sections for each entity's skeleton bones, colliders/constraints and scripts.

- **Selection** — clicking an entity selects it for Inspector/physics; selecting a bone, collider or constraint focuses that item in the Physics/Inspector area.
- **Create entities** — right-click empty space or use the tree's Add Entity menu to add entities, meshes (from loaded models), lights and cameras.
- **Entity context menu** — add Mesh, Light, Camera, Collider (Box/Sphere/Capsule entity collider or Bone Collider), Constraint (Fixed/Point/Hinge/Slider/Swing Twist), Script (attach existing `[Lua]`/`[Graph]`, New Lua Script, New Node Graph), Native Behaviors (C++); remove individual colliders/constraints/scripts/behaviors.
- **Drag-and-drop reparenting** — drag an entity onto another entity to reparent it while preserving world pose. Holding **Ctrl or Alt** while dropping on an entity creates a physics constraint between the two bodies instead of reparenting.
- **Bones** — skeleton joints are shown under their entities. Dragging a bone onto another bone in the **same skeleton** reparents it (preserving its sampled world transform via a stored local offset); holding **Ctrl or Alt** forces constraint creation instead. Dropping a bone on another skeleton creates a constraint. Drags are re-armed for ImGui tree widgets when Ctrl/Alt is held so modifier drags work reliably.
- **Physics drag targets** — dropping an entity, collider or bone onto another collider/constraint/entity binds or creates constraint endpoints; if a bone endpoint has no bone collider, one is created and fitted automatically.
- **Bone reparenting persistence** — reparent edits set `SkeletonJoint::reparented` and `localOffset`; project save writes only modified joints as `skeletonbone` manifest rows, and project load reapplies them parent-before-child with cycle/duplicate validation.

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
- **Animation** — add/remove animation component; clip selection (Auto/Primary or clips from the model), time, speed, loop, playing.
- **Scripts** — attached Lua/graph scripts with type labels and **Edit** buttons (graphs open Node Editor; Lua opens Script Editor); attached native behaviors.
- **Physics** — body settings, colliders, constraints, ragdoll tools (see [PHYSICS.md](design/PHYSICS.md)).
- **Bone / Collider / Constraint focused editors** — when a bone, collider or constraint is selected in the Scene Graph, the Inspector shows its dedicated fields.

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
- **Colliders** — draws entity compound colliders (green static, blue kinematic, orange dynamic; box/sphere/capsule shapes).
- **Bone Colliders** — draws bone colliders (purple).
- **Constraints** — draws constraint visualizations.
- **Constraint Axes** — draws constraint axis lines.
- **Reset Settings** — restores defaults (all enabled except reset re-enables defaults).

The overlay is rebuilt from live ECS collider/constraint settings every frame, so it reflects edit-mode changes and Play simulation. It uses the `ColliderRenderer` and `ColliderVertex/Fragment` shaders.

## Editor Workflows

- **Add a model** — ensure the file is under `<project>/Assets/Models/` (or load from Asset Drawer's active asset root), select it in Asset Drawer and add it; or Scene Graph context menu **Add Mesh** for an already loaded model. Save Project copies referenced files and sidecars into the project.
- **Edit a material** — select the entity, use the Mesh/material section of the Inspector to edit overrides and texture slots; save Project preserves them in the scene.
- **Create a ragdoll** — select an animated skinned entity, open the Physics section, click **Build Ragdoll From Skeleton** (or enable **Ragdoll**; if bone colliders/constraints are missing the editor builds them automatically and clears `BoneOverrides`). Press Play to simulate.
- **Reparent a bone** — expand the entity's **Bones** group in Scene Graph, drag a bone onto another bone in the same skeleton. Project save persists the edit.
- **Create a constraint by drag** — drag an entity, collider or bone onto another entity, collider or bone; hold Ctrl/Alt for entity-to-entity constraints; a fitted bone collider is created automatically when needed.
- **Hot reload** — Lua edits auto-save and reload while playing; node graph edits auto-save and reload; C++ gameplay builds are detected and reloaded by the module loader. See [SCRIPTING.md](SCRIPTING.md).

## Known Editor Limits

- Scene Graph/Inspector and physics drag operations mutate the scene in edit mode; Play disables gizmo editing and camera controls. Some editor actions (new scene/project, Play) stop active Play first.
- There is no multi-entity selection, copy/paste/prefab system, or asset import wizard; models are imported by placing `.glb`/`.gltf` files in the project assets folder (and optionally sidecars) and loading them through the Asset Drawer.
- The launcher creates/opens folders only; project renaming/moving is done outside the editor.
- Play snapshot restoration rebuilds entities from text, so runtime-only component state not serialized (for example `BoneTransformOverride`) is discarded on Stop.
