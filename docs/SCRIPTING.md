# Scripting: Lua, Node Graphs and C++ Gameplay

Rune Engine supports three authoring surfaces on entities:

| Surface | Runtime | Storage | Hot reload |
|---------|---------|---------|------------|
| Lua script | `LuaScriptRuntime` (Lua 5.4.6 + sol2) | `Assets/Scripts/<name>.lua` | File stamp/size/content change detected every update |
| Node graph | Compiled to Lua, then run by `LuaScriptRuntime` | `.lua` file: JSON comment header + generated Lua | Node Editor auto-saves while editing; Lua runtime reloads the generated script |
| C++ gameplay module | `GameplayModule` loading `Gameplay.dll` / `libGameplay.so` through a pure C ABI | `<project>/Source/**.cpp` → `<project>/Build/` | Binary change detected and swapped without restarting |

All three can coexist on the same entities. They share the ECS scene and can read/write `TransformComponent` values. **During Play, update order is: input poll → animation advance/root motion → character controllers → Lua/graph scripts → native gameplay module → physics step.** See [the relationship section](#runtime-relationship-and-limits) for what is and is not bridged.

---

## Lua Scripts

### Files, Creation and Attachment

- Lua scripts live under `<project>/Assets/Scripts/`. `ProjectLoad` loads each manifest `script` entry (see [PROJECTS.md](PROJECTS.md)); `ProjectSave` writes every loaded script as a plain `.lua` file.
- Create a script from the Scene Graph entity context menu: **Add Script > New Lua Script**. It is created in memory and attached to the clicked entity immediately; the Script Editor opens it for editing. Saving the project ships it under `Assets/Scripts/<sanitized-name>.lua`.
- Attachment is stored in `ScriptComponent::Scripts` (`std::vector<AssetId>`). One script asset can be attached to many entities; each attached entity gets its own Lua **instance** table.
- Removing a script from an entity (Scene Graph **Remove Script** or Inspector) triggers that instance's `onDestroy` if Play is active.
- Texture/code hot reload does not invalidate GPU assets for scripts.

### Script Shape and Lifecycle

A Lua script returns a table containing lifecycle functions:

```lua
local Script = {}

function Script:onStart()
    rune.log("Started on entity " .. tostring(self.entity))
end

function Script:onUpdate(dt)
    local rotation = rune.getRotation(self.entity)
    rune.setRotation(self.entity, rotation.x, rotation.y + 90 * dt, rotation.z)
end

function Script:onDestroy()
    rune.log("Stopped")
end

return Script
```

- `onStart(self)` — called when the script instance is activated for an entity at Play start, or when the script is newly attached during Play.
- `onUpdate(self, dt)` — called every Play update (before C++ gameplay and physics) with the frame `dt` in seconds.
- `onDestroy(self)` — called when the script is detached, its entity is destroyed, its script asset is removed or reloaded, or Play stops.
- All three callbacks are optional.
- For convenience, the runtime also accepts scripts that do not return a table but define `onStart` / `onUpdate` / `onDestroy` as globals in the chunk (the chunk environment falls back to these). Prefer the returned-table form above.
- Every instance table has:
  - `self.entity` — numeric `EntityId` (unsigned 64-bit) of the owning entity.
  - `self.script` — script display name.
- The chunk environment inherits standard globals and sets `__scriptName`. Loaded standard libraries: `base`, `math`, `string`, `table`, `utf8`, `coroutine`, `os`. `io`, `package` and `debug` are not opened.
- A script without any lifecycle function fails compilation with `script must return a table with onStart/onUpdate/onDestroy functions`.

### The `rune` Library

`rune` is a global table bound before any script runs.

| Function | Arguments | Returns | Behavior |
|----------|-----------|---------|----------|
| `rune.log(message)` | string | — | Writes an info log prefixed with `[Lua]`. |
| `rune.warn(message)` | string | — | Writes a warning log. |
| `rune.error(message)` | string | — | Writes an error log. |
| `rune.getPosition(entity)` | EntityId | `{x, y, z}` table | Reads local `TransformComponent.Position`; returns zeros if the entity has no transform. |
| `rune.getRotation(entity)` | EntityId | `{x, y, z}` table | Reads local Euler rotation in **degrees**. |
| `rune.getScale(entity)` | EntityId | `{x, y, z}` table | Reads local scale. |
| `rune.setPosition(entity, x, y, z)` | EntityId, 3 numbers | boolean | Writes local position; returns `false` if the entity has no transform. |
| `rune.setRotation(entity, x, y, z)` | EntityId, 3 numbers | boolean | Writes Euler rotation in degrees. |
| `rune.setScale(entity, x, y, z)` | EntityId, 3 numbers | boolean | Writes local scale. |
| `rune.findEntity(name)` | string | numeric EntityId | First live entity whose `NameComponent` matches; returns `0` (`InvalidEntityId`) if not found. Linear scan. |
| `rune.getTime()` | — | number | Seconds since Play began (advanced by frame `dt`). |
| `rune.getDeltaTime()` | — | number | `dt` from the most recent update. |
| `rune.getAction(name[, component])` | string, optional number | number | Aggregated input action value. For Axis2D, `component` 0/1 selects X/Y; Bool/Trigger return 0 or 1. Missing actions return 0. |
| `rune.getAxis2D(name)` | string | `{x, y}` | Two-axis action value clamped to unit length. |
| `rune.actionPressed(name)` | string | boolean | Rising edge for Bool/Trigger actions; active state for Axis actions. |
| `rune.consumeTrigger(name)` | string | boolean | One-shot edge/active check per frame: true on the first call while active, false on later calls in the same frame. |
| `rune.setAnimParameter(entity, name, value)` | EntityId, string, number | boolean | Sets a Bool/Float parameter (Trigger coerces to active when non-zero). |
| `rune.setAnimTrigger(entity, name)` | EntityId, string | boolean | Sets a Trigger parameter active for state-machine transition checks. |
| `rune.setAnimState(entity, state[, duration])` | EntityId, string, optional number | boolean | Requests a state and crossfades from the current state; `duration` defaults to 0.25 s. |
| `rune.consumeAnimEvent(entity)` | EntityId | string or nil | Pops the oldest animation state event queued during the last update. |
| `rune.setControlTransform(entity, slot, bone[, px, py, pz, rx, ry, rz])` | EntityId, slot, string, optional numbers | boolean | Sets local position and/or Euler rotation (degrees) on a control bone; omitted fields keep their current values. |
| `rune.resetControl(entity, slot, bone)` | EntityId, slot, string | boolean | Clears authored overrides and restores the control bone's animated/bind local transform. |
| `rune.getBonePosition(entity, slot, bone)` | EntityId, slot, string | `{x, y, z}` | World-space bone pivot after animation, constraints, IK, and physics write-back; zeros if unresolved. |
| `rune.getBoneRotation(entity, slot, bone)` | EntityId, slot, string | `{x, y, z}` | World-space bone rotation in Euler degrees. |
| `rune.getSocketPosition(entity, slot, socket)` | EntityId, slot, string | `{x, y, z}` | World-space socket position. |
| `rune.getSocketTransform(entity, slot, socket)` | EntityId, slot, string | `{position, rotation, scale, valid}` | World-space socket transform; rotation in Euler degrees. |
| `rune.attachToSocket(entity, rigEntity, slot, socket[, ox, oy, oz, rx, ry, rz])` | EntityId, EntityId, slot, string, optional numbers | boolean | Adds/replaces a socket attachment so `entity` follows `socket` on `rigEntity` with local offset position and Euler rotation. |
| `rune.setSolver(entity, name[, enabled[, strength]])` | EntityId, string, optional int/number | boolean | Updates a physics solver's enabled state and/or drive strength (negative values leave a field unchanged) and rebuilds physics. |
| `rune.applyImpulse(entity, slot[, bone], x, y, z)` | EntityId, slot, optional string, 3 numbers | boolean | Applies a world-space impulse to the entity compound body or a named bone body. |
| `rune.getContactCount()` | — | number | Number of contact events from the most recent physics step. |
| `rune.getContact(index)` | number | table or nil | Contact fields: `entityA`, `entityB`, `slotA`, `slotB`, `boneA`, `boneB`, `point`, `normal`, `impulse`, `sensor`. |
| `rune.moveCharacter(entity, x, y, z, dt)` | EntityId, 3 numbers, number | boolean | Moves the entity with a Jolt `CharacterVirtual` capsule (radius 0.35, height 1.8) and writes the resolved world transform back. |
| `rune.raycast(ox, oy, oz, dx, dy, dz, maxDistance[, ignoreEntity])` | 7 numbers, optional EntityId | table or nil | World raycast skipping `ignoreEntity`; returns `{hit, entity, slot, bone, point, normal, distance}` or `nil`. |
| `rune.placeFootIK(entity, slot, footBone, controlBone[, maxDistance, groundOffset])` | EntityId, slot, 2 strings, optional numbers | boolean | Raycasts down from `footBone` (default 2 m), then positions `controlBone` at the ground hit plus `groundOffset` for a Two Bone/CCD IK solver targeting that control. |
| `rune.setCharacterInput(entity, moveX, moveY[, jump])` | EntityId, 2 numbers, optional bool | boolean | Supplies external movement input to a `CharacterControllerComponent` (works alongside or instead of input actions). |
| `rune.jumpCharacter(entity)` | EntityId | boolean | Requests a jump (subject to jump count/coyote/buffer rules). |
| `rune.teleportCharacter(entity, x, y, z)` | EntityId, 3 numbers | boolean | Teleports the controller to a world position and resets its persistent physics state. |
| `rune.getCharacterState(entity)` | EntityId | table or nil | `{grounded, steep, wall, crouching, jumping, jumpCount, velocity, groundNormal}`. |
| `rune.consumeCharacterEvent(entity)` | EntityId | string or nil | Pops the oldest controller event (`Jump`, `Landed`, `WallHit`). |
| `rune.setCharacterUseInput(entity, enabled)` | EntityId, bool | boolean | Toggles automatic input-action polling for the controller. |
| `rune.setInputContext(name, enabled)` | string, bool | boolean | Enables/disables a named input context at runtime. |
| `rune.isInputContextEnabled(name)` | string | boolean | Returns whether a context is enabled (missing contexts default to enabled). |
| `rune.setActionEnabled(name, enabled)` | string, bool | boolean | Enables/disables one input action. |
| `rune.rebindAction(action, bindingIndex, sourceType, code[, component])` | string, int, int, int, optional int | boolean | Rebinds an action binding at runtime. `sourceType`: 0 Key, 1 MouseButton, 2 GamepadButton, 3 GamepadAxis, 4 MouseAxis. |

Transform setters modify the entity's **local** `TransformComponent`. World transforms are computed from the hierarchy by renderer/physics helpers. Scripting also exposes rig/input/animation/physics runtime calls above, but still does not create/destroy entities, mutate arbitrary ECS components, or query assets directly.

### Runtime Semantics and Hot Reload

`LuaScriptRuntime` initializes once per editor/player layer, owns one `sol::state`, and is driven by `BeginPlay`, `Update`, `EndPlay`, `ReloadAll` and `Shutdown`.

During Play:

1. `BeginPlay(scene)` clears definitions and establishes the active scene, then reconciles attachments: every `(entity, scriptId)` listed in `ScriptComponent::Scripts` is loaded/compiled and gets an instance table; `onStart` runs on new instances.
2. Each `Update(scene, dt)` advances elapsed time, recompiles scripts whose source changed, reconciles attachments (adding new instances and calling `onDestroy` on detached ones), then calls `onUpdate(dt)` for each active instance.
3. `EndPlay()` calls `onDestroy` on all active instances and clears the play scene pointer.

Hot reload details:

- The **file on disk is the source of truth** when the script has a `SourcePath` and the file is readable. Otherwise the in-memory editor `ScriptAsset::Source` is used (for a script not yet saved).
- Each definition tracks file last-write time, file size and a hash of source text. Any change triggers recompilation.
- If recompilation succeeds, existing instances of that script receive `onDestroy` under the old definition and are restarted (`onStart`) under the new definition on the same entities.
- If compilation fails, the error is logged and **the previous valid definition keeps running**; the failed stamp/hash is remembered so the error is not logged every frame. Fixing the file triggers a fresh compile.
- Runtime errors in a lifecycle callback are caught by `sol::protected_function`, logged as `Lua script '<name>': <callback>: <error>`, and stored in `LastErrorGet()`. The error does not crash the runtime; that script's later callbacks continue unless subsequent state is invalid.
- Scripts added/removed from `ScriptComponent::Scripts` during Play are reconciled on the next update without restarting Play.

### Character, Camera, Input and Query Helpers

- Character control: `setCharacterInput`, `jumpCharacter`, `teleportCharacter`, `setCharacterUseInput`, `setCharacterMovementMode(entity, mode 0..4)`, `dropThroughCharacter`, `addCharacterVelocity`, `hitReactionCharacter(entity, x, y, z [, solver])`, `getUpCharacter(entity [, solver])`, `shakeCharacterCamera(entity, amplitude, duration)`, `setupCharacter`, `saveCharacterPreset(entity, path)`, `loadCharacterPreset(entity, path)`.
- `getCharacterState(entity)` returns grounded/steep/wall/crouching/jumping, velocity, ground normal/velocity/angular velocity, ground friction, surface name, ground entity, last interact entity, movement mode, sliding, crouch-blocked and drop-through timer. `consumeCharacterEvent(entity)` returns queued events such as `Jump`, `Landed`, `WallHit`, `SlideStart`, `SlideEnd`, `Interact`, `Interact:<name>`, `CrouchBlocked`, `Surface:<name>`, `DropThrough`, `HitReaction`, and `GetUp`.
- Multi-foot IK: `getFootIkCount(entity)`, `getFootIk(entity, index)` (`{name, enabled, footBone, controlBone, chainRootBone, raycastDistance, groundOffset, weight, alignToGround}`), `setFootIk(entity, index, table)` (index == count appends; returns stored index), `removeFootIk(entity, index)`, and `getFootIkState(entity, index)` (`{grounded, applied, weight, groundPoint, groundNormal}`). `getCharacterState(entity)` includes `footIkCount`. Legacy `placeFootIK` remains available for one-off manual placement.
- Animation event graph: `emitAnimEvent(entity, name[, payload])` emits a graph-level/manual event, `consumeAnimEventRecord(entity)` returns `{event, payload, payloadType, priority, source, sourceLabel}` with priority-ordered consumption, `getAnimEventTrace(entity[, limit])` returns recent dispatch records (`consumed` marks whether each was consumed), and `getAnimEventIssues(entity)` returns validation issue strings. Existing `consumeAnimEventData(entity)` returns `{ event, payload }` and consumes the same priority-sorted queue. Payload types are 0 String, 1 Float, 2 Int, 3 Bool, 4 Vector2, 5 Vector3. Layers support per-bone painted masks and states support arbitrary 2D blend nodes.
- Physics queries: `raycast`, `sphereCast`, `capsuleCast`, `overlapSphere` (optional ignored entity); queries honor collision layers/masks.
- Input: `setInputDeviceProfile(profile)`, `getBindingConflict(action, bindingIndex)`, plus existing context/rebind helpers. Actions support Hold/Tap/Repeat behavior, response curves, required-held-action chords and device profiles.

### Current Lua Limitations

- No supported API to call another script, asset, graph or native behavior by name.
- No general component API (transforms, input, animation/rig, socket and physics helpers are exposed individually); no entity creation/destruction.
- No `io`/`package`/`debug` standard libraries; scripts cannot load files or modules themselves.
- `findEntity` returns the first matching name and cannot distinguish duplicates.
- Scripts run on the main thread; blocking or expensive Lua code stalls the frame.
- Serialized scene/project files store script `AssetId`s; they are remapped on project load via the manifest.

---

## Node Graph Scripts

Node graphs are an **authoring format that compiles to Lua**. There is no separate graph VM or graph runtime: the generated Lua is executed by `LuaScriptRuntime` using the same `rune.*` API, lifecycle table and hot-reload rules as hand-written Lua.

### Editor Workflow

- Create: Scene Graph entity context menu → **Add Script > New Node Graph**. The graph is created, attached to the entity, and the **Node Editor** focuses on it.
- In **Node Editor**:
  - **Add Node** button or right-click the canvas opens the node template list.
  - Middle-drag pans; wheel zooms (clamped 0.3×–2.5×); **Fit View** and **Reset View** are available.
  - Left-drag nodes to move them. Drag from one pin to another pin on a different node to create a link (the editor requires opposite pin sides, allows one incoming link per input pin, and removes duplicate links; reverse dragging from an input to an output also works).
  - Click a link to select it and use **Delete Link** in the footer. **Delete**/**Backspace** deletes the selected node; right-click a node for **Duplicate** / **Delete Node**; the properties pane edits the selected node's title and text parameter.
  - Graph edits regenerate the Lua and **auto-save the `.lua` file** after a short idle delay (~0.35 s); **Save** forces it immediately. Switching scripts flushes pending changes.
- **Script Editor > Lua Scripts** shows `[Graph]` scripts as read-only direction ("edit in Node Editor"); `[Lua]` scripts open normally.
- Graph `Name` is editable in Node Editor and is stored in the graph header as well as used as the asset display name. The file is placed under `Assets/Scripts/` with a sanitized stem on project save.

### File Format

A graph script is a valid Lua file consisting of a comment header followed by generated Lua:

```lua
-- RUNE_NODE_GRAPH_BEGIN
-- {
--   "type": "RuneNodeGraph",
--   "version": 1,
--   "name": "Orbit",
--   "nodes": [
--     {
--       "id": 1,
--       "type": "On Update",
--       "title": "On Update",
--       "position": [0.0, 0.0],
--       "inputs": [],
--       "outputs": ["Flow", "Delta Time"],
--       "text": ""
--     },
--     {
--       "id": 2,
--       "type": "Rotate",
--       "title": "Rotate",
--       "position": [260.0, 0.0],
--       "inputs": ["Flow", "Vector"],
--       "outputs": ["Flow"],
--       "text": "0, 90, 0"
--     }
--   ],
--   "links": [
--     { "fromNode": 1, "fromPin": 0, "toNode": 2, "toPin": 0 }
--   ]
-- }
-- RUNE_NODE_GRAPH_END
-- Generated by Rune Node Editor from node graph 'Orbit'.
-- Edit the graph in the Node Editor, or edit this Lua directly as a Lua script.

local Script = {}

local function run_onUpdate(self, dt)
    do
        local v = { x = 0, y = 90, z = 0 }
        local p = rune.getRotation(self.entity)
        rune.setRotation(self.entity, p.x + v.x, p.y + v.y, p.z + v.z)
    end
end

function Script:onUpdate(dt)
    run_onUpdate(self)
end

return Script
```

- The header is JSON with `type: "RuneNodeGraph"`, `version: 1`, `name`, `nodes` and `links`. Every JSON line is prefixed with `-- `; markers are exact lines `-- RUNE_NODE_GRAPH_BEGIN` / `-- RUNE_NODE_GRAPH_END`.
- Loader behavior: if the begin marker is present, the end marker and JSON must be valid and the graph is decoded into `ScriptAsset::Nodes/Links`; the generated Lua is recomputed from the graph. If the Lua below the header is edited by hand but the header remains, the next graph load regenerates and overwrites those manual edits. Remove the header (making it a plain Lua script) to hand-maintain the generated code as a normal `[Lua]` script.
- **Legacy JSON**: files whose trimmed content starts with `{`, parse as JSON, and contain `"type": "RuneScript"` with version 1 are still accepted. `"kind": "nodegraph"` loads nodes/links and generates Lua; otherwise `"source"` is loaded as Lua text. New saves always use the Lua-header format.

### Node Templates

All nodes have a unique numeric ID, `title`, canvas `position`, `inputs` pin list, `outputs` pin list and a text payload (`text`). Pins are identified by index; semantics use pin names.

| Node type | Inputs | Outputs | Default `text` | Generated behavior / use |
|-----------|--------|---------|----------------|---------------------------|
| `On Start` | — | `Flow` | empty | Starts a flow chain in `onStart` once per instance. |
| `On Update` | — | `Flow`, `Delta Time` | empty | Starts a flow chain in `onUpdate`; its `Delta Time` output can drive a `Branch` condition (`dt ~= 0`). |
| `On Destroy` | — | `Flow` | empty | Starts a flow chain in `onDestroy`. |
| `Log` | `Flow` | `Flow` | `Hello from script` | Emits `rune.log("<escaped text>")`. |
| `Translate` | `Flow`, `Vector` | `Flow` | `0, 0.1, 0` | Reads current position, adds vector component-wise, writes position. |
| `Rotate` | `Flow`, `Vector` | `Flow` | `0, 90, 0` | Reads current Euler rotation, adds vector (degrees), writes rotation. |
| `Set Position` | `Flow`, `Vector` | `Flow` | `0, 0, 0` | Sets absolute local position. |
| `Set Rotation` | `Flow`, `Vector` | `Flow` | `0, 0, 0` | Sets absolute Euler rotation in degrees. |
| `Set Scale` | `Flow`, `Vector` | `Flow` | `1, 1, 1` | Sets absolute local scale. |
| `Branch` | `Flow`, `Condition` | `True`, `False` | empty | Emits `if <condition> then <True flow> else <False flow> end`. |
| `Number` | — | `Value` | `0` | Literal value node. |
| `Vector` | — | `Value` | `0, 0, 0` | Literal vector node feeding `Vector` inputs. |

### Code Generation Rules

`ScriptNodeGraphSourceGenerate` emits a returned `Script` table with only the event functions present in the graph (`run_onStart`, `run_onUpdate`, `run_onDestroy` wrappers). Rules:

- For each event node of the matching type, the generator walks its `Flow` output recursively. Multiple outgoing links from a flow pin are emitted in link order; cyclic flow links are skipped with a `-- skipped cyclic link to node N` comment.
- `Log`, `Translate`, `Rotate`, `Set Position`, `Set Rotation` and `Set Scale` are statements in the flow chain. `On *`, `Branch`, `Number` and `Vector` are not valid generic flow targets (emitting them as Flow targets is a no-op except Branch, which handles flow itself).
- A `Vector` input uses the first incoming link from a `Vector` node's `text`, or falls back to the node's own `text` (`x, y, z`; commas/semicolons/spaces accepted). Invalid or non-finite numbers become `0`.
- `Branch` condition, first match wins:
  1. Linked `Number` → `<value> ~= 0`.
  2. Linked `Vector` → any component nonzero.
  3. Linked `On Update` `Delta Time` output → `dt ~= 0`.
  4. Node text `true` / `false` / numeric value.
  5. Otherwise `false`.
- String literals in `Log` are escaped for Lua (`\\`, `\"`, newlines, tabs, non-printable bytes as `\NNN`).
- If an event node exists but has no reachable flow statements, its body contains a comment (`-- no connected flow nodes`). A graph with no event node emits a comment explaining how to add one.

Current codegen constraints:

- Data nodes (`Number`, `Vector`) are **literal sources only**; there are no arithmetic, comparison, math or variable nodes, and `Number` is only consumed by `Branch` conditions.
- There is one incoming data connection per input pin and no automatic type coercion beyond the rules above.
- Multiple event nodes of the same type each generate their own flow chain within the same lifecycle function.
- Generated code uses `rune.*` only; it cannot access other scripts, assets or native behaviors.

### Hot Reload

Graph edits auto-save the `.lua` file, so the Lua runtime sees a changed file on the next Play update, recompiles, and restarts the graph's active instances just like a hand-written Lua script. Deleting/replacing a node in the graph and saving preserves the header and regenerated code. Project save/load writes/reads the graph header and restores nodes, links, positions and generated behavior.

---

## Native C++ Gameplay

Native gameplay is project-scoped C++ compiled into a shared library and loaded at runtime. It uses a pure C ABI (`Core/Platform/Client/Scripting/GameplayApi.h`) so the module can be rebuilt and reloaded while the editor/player keeps running.

### Source and Build

- Starter source: `<project>/Source/Gameplay.cpp` (created with new projects; also creatable from **Script Editor > C++ Gameplay > Create Starter Gameplay.cpp**).
- **Build Gameplay** in **Script Editor > C++ Gameplay** saves modified C++ files, compiles all `.cpp`/`.cc`/`.cxx` files recursively under `<project>/Source/`, and writes `<project>/Build/Gameplay.dll` + `Gameplay.lib` (Windows) or `<project>/Build/libGameplay.so` (Linux).
- The compiler receives engine include directories (`Core/Source`, `Core/Platform/Client`, `Core/Platform/Client/Scripting`, and vendored headers) and links `Core.lib`/`Core.dll` or `libCore.so` plus Vulkan. Project code may therefore `#include` engine headers and call exported engine APIs when needed, but the supported cross-module contract is the C ABI in `GameplayApi.h`.
- Configuration follows the running engine binary: `DEBUG` + `/MDd` in Debug; `RELEASE`/`DIST` + `/MD` (Windows) or `-O2 -DNDEBUG` (Linux). See [BUILDING.md](BUILDING.md) for exact flags.
- Build logs are shown in the Script Editor (last 6000 characters); temporary build scripts/logs are created in the system temp directory. A failed build leaves any previously loaded module active.

### ABI (`GameplayApi.h`)

```c
#define RUNE_GAMEPLAY_ABI_VERSION 1u
#define RUNE_GAMEPLAY_ENTRY_NAME "RuneGameplayEntry"

typedef struct RuneGameplayHost {
    uint32_t Size;
    void (*Log)(int Level, const char* Message);            // 0=info, 1=warn, 2=error
    int  (*TransformGet)(uint64_t Entity, float OutPosition[3],
                         float OutRotationDegrees[3], float OutScale[3]);
    int  (*TransformSet)(uint64_t Entity, const float InPosition[3],
                         const float InRotationDegrees[3], const float InScale[3]);
    int  (*EntityFind)(const char* Name, uint64_t* OutEntity);
    double (*TimeGet)(void);
    // Input actions
    float (*InputActionGet)(const char* Name, int Component);
    int   (*InputActionPressed)(const char* Name);
    int   (*InputConsumeTrigger)(const char* Name);
    // Animation state machine / rig / sockets
    int (*AnimationParameterSet)(uint64_t Entity, const char* Name, float Value);
    int (*AnimationStateSet)(uint64_t Entity, const char* State, float Duration);
    int (*AnimationTriggerFire)(uint64_t Entity, const char* Name);
    int (*AnimationEventConsume)(uint64_t Entity, char* OutEvent, int OutSize);
    int (*ControlBoneSetLocal)(uint64_t Entity, int SkeletonSlot, const char* Bone,
        const float Position[3], const float RotationDegrees[3]);
    int (*BoneWorldGet)(uint64_t Entity, int SkeletonSlot, const char* Bone,
        float OutPosition[3], float OutRotationDegrees[3]);
    int (*SocketGet)(uint64_t Entity, int SkeletonSlot, const char* Socket,
        float OutPosition[3], float OutRotationDegrees[3], float OutScale[3]);
    int (*SocketAttach)(uint64_t Entity, uint64_t RigEntity, int SkeletonSlot, const char* Socket,
        const float OffsetPosition[3], const float OffsetRotationDegrees[3]);
    // Physics
    int (*PhysicsSolverSet)(uint64_t Entity, const char* SolverName, int Enabled, float Strength);
    int (*PhysicsImpulseApply)(uint64_t Entity, int SkeletonSlot, const char* BoneOrNull,
        const float Impulse[3]);
    int (*PhysicsContactCountGet)(void);
    int (*PhysicsContactGet)(int Index, uint64_t* OutEntityA, int* OutSkeletonSlotA, int* OutBoneA,
        uint64_t* OutEntityB, int* OutSkeletonSlotB, int* OutBoneB,
        float OutPoint[3], float OutNormal[3], float* OutImpulse, int* OutSensor);
    int (*CharacterMove)(uint64_t Entity, const float Displacement[3], float DeltaTime);
    int (*CharacterInputSet)(uint64_t Entity, float MoveX, float MoveY, int Jump);
    int (*CharacterJump)(uint64_t Entity);
    int (*CharacterTeleport)(uint64_t Entity, float X, float Y, float Z);
    int (*CharacterEventConsume)(uint64_t Entity, char* OutEvent, int OutSize);
    int (*InputContextSet)(const char* Name, int Enabled);
    int (*InputContextGet)(const char* Name);
    int (*InputActionEnabledSet)(const char* Name, int Enabled);
    int (*InputActionRebind)(const char* Name, int BindingIndex, int SourceType, int Code, int Component);
    int (*PhysicsRaycast)(const float Origin[3], const float Direction[3], float MaxDistance,
        uint64_t IgnoreEntity, float OutPoint[3], float OutNormal[3], float* OutDistance,
        uint64_t* OutEntity, int* OutSkeletonSlot, int* OutBone);
    int (*FootPlacementSolve)(uint64_t Entity, int SkeletonSlot, const char* FootBone,
        const char* ControlBone, float MaxDistance, float GroundOffset);
    void* UserData; // host-owned; do not dereference in a module
} RuneGameplayHost;

typedef struct RuneGameplayBehavior {
    const char* Name;
    void (*OnStart)(uint64_t Entity, const RuneGameplayHost* Host);
    void (*OnUpdate)(uint64_t Entity, float DeltaTime, const RuneGameplayHost* Host);
    void (*OnDestroy)(uint64_t Entity, const RuneGameplayHost* Host);
} RuneGameplayBehavior;

typedef struct RuneGameplayModule {
    uint32_t AbiVersion;
    uint32_t BehaviorCount;
    const RuneGameplayBehavior* (*BehaviorGet)(uint32_t Index);
    void (*Initialize)(const RuneGameplayHost* Host);
    void (*Shutdown)(void);
    void (*Update)(float DeltaTime); // optional global per-frame tick
} RuneGameplayModule;

typedef const RuneGameplayModule* (*RuneGameplayEntryFn)(
    uint32_t HostAbiVersion, const RuneGameplayHost* Host);
```

The module must export:

```cpp
extern "C" RUNE_GAMEPLAY_EXPORT const RuneGameplayModule*
RuneGameplayEntry(uint32_t HostAbiVersion, const RuneGameplayHost* Host);
```

The host rejects an entry that returns null or a module whose `AbiVersion` is not `RUNE_GAMEPLAY_ABI_VERSION` (currently 1).

### Host Callback Semantics

All callbacks run on the main thread during the editor/player update.

| Callback | Result |
|----------|--------|
| `Log(level, message)` | Routes to the engine logger with a `Gameplay:` prefix. `level >= 2` is error, `1` is warn, otherwise info. |
| `TransformGet(entity, pos, rotDeg, scale)` | Copies local transform components. Returns `1` on success, `0` if the entity/transform does not exist. Output pointers may be null individually. |
| `TransformSet(entity, pos, rotDeg, scale)` | Writes local transform components; null input pointers leave that field unchanged. Returns `1` if written, `0` otherwise. |
| `EntityFind(name, outEntity)` | Finds the first entity with that name; returns `1` and writes `*outEntity` on success, `0` otherwise. |
| `TimeGet()` | Seconds elapsed in the current Play session for the module (`GameplayModule::BeginPlay` resets it to 0; `Update` adds `dt`). |
| `InputActionGet(name, component)` | Aggregated action value; `component` 0/1 selects Axis2D X/Y. Missing actions return 0. |
| `InputActionPressed(name)` | Returns `1` on a Bool/Trigger rising edge or while an Axis action is active. |
| `InputConsumeTrigger(name)` | One-shot per frame: returns `1` on the first active call, then `0` for the rest of that frame. |
| `AnimationParameterSet` / `AnimationTriggerFire` | Set a state-machine Bool/Float/Trigger parameter; returns `1` if the named parameter exists. |
| `AnimationStateSet(entity, state, duration)` | Requests a state and crossfades over `duration` seconds (negative uses 0.25 s). |
| `AnimationEventConsume(entity, out, size)` | Copies the oldest queued state event (NUL-terminated, truncated to `size`) into `out`; returns `1` if one was available. |
| `ControlBoneSetLocal` | Sets a control bone's local override position and/or Euler rotation; null components keep the current values. |
| `BoneWorldGet` / `SocketGet` | Return world-space bone/socket position and Euler rotation (SocketGet also scale). Outputs may be null individually. |
| `SocketAttach` | Adds/replaces a socket attachment on `entity` following a socket on `rigEntity` with local offset position/rotation. |
| `PhysicsSolverSet` | Updates a solver's enabled state and/or drive strength (negative leaves unchanged) and rebuilds physics. |
| `PhysicsImpulseApply` | Applies a world impulse to an entity body or named bone body (`null`/empty = entity compound body). |
| `PhysicsContactCountGet` / `PhysicsContactGet` | Reads contact events from the most recent physics step (sensor flag included); outputs may be null individually. |
| `CharacterMove` | Moves the entity with a Jolt `CharacterVirtual` capsule and writes the resolved world transform; returns `1` if moved. |
| `CharacterInputSet` / `CharacterJump` | Provide external movement input or request a jump for a `CharacterControllerComponent`; returns `1` if the component exists. |
| `CharacterTeleport` | Teleports the controller to a world position and resets its persistent physics state; returns `1` if moved. |
| `CharacterEventConsume` | Copies the oldest controller event into `OutEvent` (NUL-terminated) and returns `1` if one was queued. |
| `InputContextSet` / `InputContextGet` / `InputActionEnabledSet` | Enable/query input contexts and action enabled flags. |
| `InputActionRebind` | Rebinds an action binding at runtime; `SourceType` matches `InputSourceType`. |
| `PhysicsRaycast` | Raycasts the world skipping `IgnoreEntity`; writes hit point/normal/distance and hit entity/slot/bone; returns `1` on hit. |
| `FootPlacementSolve` | Raycasts down from `FootBone` and positions `ControlBone` at the hit (+ground offset); returns `1` on success. |
| `UserData` | Host internal pointer. Do not inspect or retain. |

The behavior template contains two working examples: `Spin` (rotates Y at 120°/s) and `Bob` (vertical sine offset around starting height, phase derived from entity ID). Both log lifecycle events.

### Attachment and Dispatch

- Entities attach behaviors by **name** through `ScriptComponent::Behaviors` (`std::vector<std::string>`). In the editor, the Scene Graph context menu exposes **Add Script > Native Behaviors (C++)**, listing the behaviors reported by the loaded module. Behaviors are added/removed as strings; project save writes `behavior` lines in the scene.
- If no module is loaded, the menu shows `Native Behaviors (no gameplay module)`.
- While playing, `GameplayModule::Reconcile` compares attached names against the loaded module's `BehaviorGet` list:
  - New `(entity, behaviorName)` pairs get active records and call `OnStart(entity, host)`.
  - Detached, destroyed or unknown names get `OnDestroy(entity, host)` (if still resolvable in the module) and are removed.
  - Unknown behavior names are silently ignored until a module exposing them is loaded.
- Each frame during Play, `GameplayModule::Update(dt)`:
  1. Checks for hot reload.
  2. Advances module time.
  3. Calls module `Update(dt)` (if present) — global tick before per-entity behaviors.
  4. Reconciles attachments.
  5. Copies the active list and calls `OnUpdate(entity, dt, host)` for each entry (copy avoids invalidation if callbacks indirectly change attachments).
- `BeginPlay(scene)` resets time and reconciles; `EndPlay()` calls `OnDestroy` for all active behaviors and clears state. Removing the module (`Unload`) also destroys active behaviors and calls `Shutdown`.

### Hot Reload and Validation

- The editor polls the module file every ~0.5 seconds while stopped; during Play, `Update` polls each frame. A change is accepted only after last-write time and size remain stable for 150 ms.
- A new module is loaded by copying `<project>/Build/Gameplay.dll` (or `libGameplay.so`) to a per-process temporary file (`rune_gameplay_<counter>_<pid>.<ext>` in the temp directory, or the binary's directory on failure), then `LoadLibraryW`/`dlopen(RTLD_NOW|RTLD_LOCAL)`. This allows the compiler/linker to overwrite the original binary while the old module is mapped.
- Copy/load retries up to 30 times (15 ms apart) to tolerate a linker still flushing the file. Entry point and ABI are validated before swapping.
- Swap order: validate new load → call `OnDestroy` on old active behaviors → old `Shutdown()` → unload old library/delete temp copy → install new module → call new `Initialize(host)` → if playing, reconcile attachments and call `OnStart` on the same entities.
- If loading fails, the error is logged and the **previous module remains active**. On success, behavior state is reset (module globals reinitialized by `Initialize`).

### Runtime Relationship and Limits

```text
Play frame (ClientLayer / GameLayer):
  1. poll InputSystem
  2. advance skeletal animation time; root motion and pending state transitions
  3. CharacterControllersUpdate(scene, dt)  // movement, foot IK, animation parameters, cameras
  4. LuaScriptRuntime.Update(scene, dt)     // hand-written Lua + generated node graphs
  5. GameplayModule.Update(dt)              // module Update(), then per-entity C++ behaviors
  6. PhysicsWorld.Step(scene, dt)           // physics reads/writes transforms
```

- **Shared state:** Lua scripts, node graphs and C++ behaviors all operate on the same ECS scene during a Play session. They see each other's transform mutations in subsequent steps of the order above and can share entities via `NameComponent`.
- **No Lua ⇄ C++ bridge:** `RuneGameplayHost` has no Lua state, script/graph callbacks, component access beyond transforms or physics hooks. Lua has no API to call native behaviors or other scripts. A node graph is executed only by `LuaScriptRuntime`; C++ gameplay cannot inspect or run graph nodes through the ABI.
- **Engine headers:** because project modules include engine headers and link `Core`, C++ code can call exported engine APIs (for example `Rune::Application::Get()` / `AssetRegistryGet()` to inspect `ScriptAsset` graph data) when running inside the engine process. That is not a supported scripting/graph execution bridge: the module is not given the live `LuaScriptRuntime` or scene pointer, and such direct access couples the module to engine internals. Use `GameplayApi.h` for stable behavior.
- **Threading:** module callbacks and build orchestration run on the main thread except the asynchronous compiler process; do not call host callbacks from worker threads.
- **Module output location:** fixed to `<project>/Build/Gameplay.dll` on Windows and `<project>/Build/libGameplay.so` on Linux. A packaged shipped game must include that binary (and `Core`/runtime dependencies) alongside the project for native behaviors to load.
- **Unsupported edge cases:** if an entity is destroyed while playing, `OnDestroy` is invoked with the old entity ID; transforms for that ID then return 0. Reusing names across entities is resolved first-match via `EntityFind`, matching Lua's `findEntity`.

---

## Testing Scripting Changes Manually

1. Open/create a project; the Console should report `Gameplay module loaded` or a warning if no module exists yet.
2. Add a Lua script or node graph to an entity and press **Play**. Console should show `Lua script '<name>' loaded...`, any `[Lua]` logs, and behavior lifecycle logs from the C++ module.
3. Edit a Lua script or graph while playing. The Console should report `Lua script '<name>' loaded...` again and the behavior should restart (`onDestroy`/`onStart`); for a node graph, editing a Log node text should produce an immediate `[Lua] ...` message on the next Play update.
4. Introduce a deliberate Lua syntax error: Console logs the error and the last good version keeps running; fix the error to recover.
5. Build C++ gameplay while playing: on success, Console logs `Gameplay module hot reloaded` and behaviors restart on entities that still list them. On failure, the old module remains loaded.
6. Press **Stop**: `onDestroy` logs appear, the scene returns to its pre-play snapshot, and the editor camera/selection return.
