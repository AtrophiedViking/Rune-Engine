# Physics

Rune Engine uses **Jolt Physics** for Play-mode simulation and edit-mode authoring. `PhysicsWorld` (`Core/Platform/Client/Physics/PhysicsWorld.*`) wraps Jolt's `PhysicsSystem` and maps ECS `RigidBodyComponent` data to Jolt bodies and constraints. Physics debug rendering and editor tools are layered on top.

## Configuration and World Setup

`PhysicsWorld::Initialize`:

- Registers Jolt's default allocator, factory and types with reference-counted global init/shutdown (`AcquireJolt`/`ReleaseJolt`).
- Uses a 10 MB temp allocator and a `JobSystemThreadPool` with `max(1, hardware_concurrency - 1)` workers.
- Initializes `JPH::PhysicsSystem` with `Init(1024, 0, 1024, 1024, ...)`: 1024 max bodies, automatic body mutex count (`0`), 1024 max body pairs and 1024 max contact constraints.
- Default gravity: `(0, -9.81, 0)`.
- Object layers: **layer 0** = static/non-moving, **layer 1** = moving (kinematic/dynamic/bone). Broad-phase layers map both; `ObjectLayerPairFilter` disables static-vs-static collision (`object1 != 0 || object2 != 0`).
- Uses `JPH::StaticCompoundShape` for entity colliders, and `JPH::EmptyShape` for colliderless entities so constraints can still attach to an entity body.
- Per-entity `JPH::GroupFilterTable` disables collision **between all collider parts of the same entity** (entity compound body and every bone collider on that skeleton). Different entities collide normally.

### Runtime World Settings

| Setting | Default | Bounds | Persistence |
|---------|---------|--------|-------------|
| Gravity (`GravityGet/Set`) | `(0, -9.81, 0)` | Editing UI range −100…100 per axis | Runtime only; not stored in project/scene files |
| Fixed timestep (`FixedTimestepGet/Set`) | `1/60` s | clamped `1/240`–`0.1` s | Runtime only |
| Max substeps (`MaxSubStepsGet/Set`) | `4` | clamped `1`–`16` | Runtime only |
| Paused (`ClientLayer`) | false | — | Runtime only; reset on Play/Stop |

The **Physics** panel edits these values during an editor session. Startup values return to defaults on next launch.

## ECS Data Model

Physics data lives in `Core/Platform/Client/ECS/Components.h`:

### `RigidBodyComponent`

| Field | Meaning |
|-------|---------|
| `Motion` | `Static`, `Kinematic` or `Dynamic` (entity body motion; ignored for bone bodies in ragdoll mode) |
| `Mass` | Dynamic body mass in kg (Jolt computes inertia from shape; clamped ≥ 0.001 kg) |
| `Friction` | Body friction for entity and bone bodies |
| `Restitution` | Body restitution/bounciness |
| `GravityScale` | Gravity factor; kinematic/static entities use it on entity body, bone kinematic bodies use `0` unless ragdoll |
| `Enabled` | Disables the whole rigid body if false |
| `Ragdoll` | When true, suppresses the entity compound body and makes bone colliders dynamic ragdoll bodies driven by constraints and bone pose write-back |
| `Colliders` | Ordered vector of `ColliderData` (entity and/or bone colliders) |
| `Constraints` | Ordered vector of `PhysicsConstraint` owned by this entity |

### `ColliderData`

| Field | Meaning |
|-------|---------|
| `Name` | Display/debug label |
| `Target` | `Entity` (part of compound body) or `Bone` (separate body attached to skeleton joint) |
| `SkeletonSlot` | Skeleton index in the entity's model (`model.skeletonIds`) |
| `BoneIndex` | Joint index in that skeleton (for bone colliders) |
| `Shape` | `Box`, `Sphere`, `Capsule` |
| `ShapeSize` | Box full extents (x, y, z); Jolt half-extents are `*ShapeSize * 0.5` |
| `Radius` | Sphere/capsule radius (min 0.01) |
| `Height` | Capsule total height (min `2*radius`; Jolt half-height = `Height/2 - radius`) |
| `LocalPosition`, `LocalRotation` | Collider offset/orientation relative to entity body or bone (rotation in Euler degrees) |
| `Enabled` | Skips creating this collider when false |

Shape volume is used to distribute ragdoll mass across bone colliders.

### `PhysicsConstraint` and `PhysicsBodyRef`

- `PhysicsBodyRef { EntityId Entity; int Collider; }` identifies a body: `Collider == -1` is the entity's compound body, `Collider >= 0` is a bone collider index on that entity (the index in `RigidBodyComponent::Colliders`, not the bone index).
- `ConstraintType`: `Fixed`, `Point`, `Hinge`, `Slider`, `SwingTwist`.
- `Name`, `BodyA`, `BodyB`, `Enabled`, `Priority` (Jolt constraint priority, clamped ≥ 0).
- `LocalAnchorA`, `LocalAnchorB` — anchors in each body's local frame (transformed into world via the actual Jolt body pose when constraints are created).
- `Axis` — local axis on body A transformed into world; `LocalAnchorB`/`Axis` follow body A's frame. Hinge/Slider/SwingTwist use this axis; Slider uses raw distance limits, Hinge uses degrees converted to radians, SwingTwist uses twist limits in degrees.
- `LimitsMin`, `LimitsMax` — Hinge/SwingTwist angular limits in degrees; Slider linear limits (Jolt units, usually meters). Defaults −180/+180.
- `ConeAngle` — SwingTwist half-cone angle in degrees (clamped 0–180); swing uses a cone.
- `Friction` — Hinge/SwingTwist max friction torque, Slider max friction force (0 = frictionless).
- `Priority` — Jolt constraint priority (non-negative).

A constraint is stored on the **owning entity's** `RigidBodyComponent::Constraints`, but its `BodyA`/`BodyB` references can point to other entities/colliders. The owner entity only needs the component for grouping/storage/serialization; both referenced bodies must be enabled and distinct.

## Body Creation (`PhysicsWorld::Rebuild`)

`Rebuild(scene)` clears all Jolt bodies and constraints, then creates bodies from the current ECS state. It is called on Play start/stop, after undo/redo, on scene/project load, and after edit-mode physics changes. At the end it calls `OptimizeBroadPhase` to rebuild a balanced broad-phase tree (avoiding Jolt quadtree node exhaustion when bodies are repeatedly cleared/re-added during editing).

For each enabled `RigidBodyComponent`:

1. Compute entity world transform via `EntityWorldTransformGet` (hierarchy-aware).
2. Create a per-entity `GroupFilterTable` with subgroups `0` (entity compound) and `1..N` (bone colliders); disable self-collision among all of them.
3. **Entity body** (unless `Ragdoll`):
   - Combine enabled `Target == Entity` colliders into a `StaticCompoundShape` with each child's local position/rotation and shape; if none exist, use `EmptyShape`.
   - Map motion: `Static` → `EMotionType::Static` layer 0; `Kinematic` → `Kinematic` layer 1; `Dynamic` → `Dynamic` layer 1.
   - Apply friction, restitution, gravity scale; dynamic bodies compute inertia with mass override (`max(0.001, Mass)`). Static bodies are created without activation; moving bodies activate.
   - User data stores the `EntityId`.
4. **Bone bodies**: for each enabled `Target == Bone` collider:
   - World transform is evaluated from the entity/skeleton pose, skeleton joint world transform and collider local transform, using a per-frame `ColliderPoseCache` so each skeleton is evaluated once for all its bone colliders.
   - Kinematic by default (`mGravityFactor = 0`), or **Dynamic** when `Ragdoll` is true.
   - Ragdoll mass is distributed by collider volume relative to total bone-collider volume, with a floor of 0.005 kg; damping `linear 0.05`, `angular 0.1` (ragdoll) or `0.05` (kinematic).
   - Each bone body's collision subgroup is `colliderIndex + 1`; keyed by `(EntityId, colliderIndex)` for constraint lookup.
5. **Constraints** (`CreateConstraints`): for each enabled owner body and enabled constraint, resolve `BodyA`/`BodyB` to Jolt bodies, skip invalid/same bodies, compute world anchors from the actual Jolt body poses, and create:
   - **Point** — `JPH::PointConstraint` at world anchors.
   - **Hinge** — `JPH::HingeConstraint` with world hinge axis/normal, degree limits converted to radians, friction as `mMaxFrictionTorque`.
   - **Slider** — `JPH::SliderConstraint` with axis/normal, `mAutoDetectPoint = false`, raw limits, friction as `mMaxFrictionForce`.
   - **Swing Twist** — `JPH::SwingTwistConstraint` with twist axis/normal, cone swing type (`Cone`), swing half-cone angle from `ConeAngle`, twist limits converted to radians, friction torque.
   - **Fixed** — `JPH::FixedConstraint` at anchors with identical world axes for both bodies (`mAutoDetectPoint = false`) so Jolt stores the current relative orientation as rest pose instead of snapping to centers of mass.
   - Constraints are added to Jolt with clamped priority and tracked for cleanup.

If entity or bone creation fails (invalid shape etc.), warnings are logged and the body is skipped; constraints referencing missing bodies are skipped.

## Stepping (`PhysicsWorld::Step`)

`Step(scene, deltaTime)` runs during Play only:

1. **Kinematic targets**: for each enabled kinematic entity body and each enabled non-ragdoll bone collider, compute its target world position/rotation from ECS/animation and remember the body's current Jolt pose.
2. **Accumulator**: add `clamp(deltaTime, 0, 0.1)` to a fixed-step accumulator. `stepsToRun = min(MaxSubSteps, floor(accumulator / FixedTimestep))`.
3. For each fixed substep `s`:
   - `alpha = (s + 1) / stepsToRun`.
   - Move each kinematic target from its start pose toward the current frame target using linear interpolation and quaternion `SLERP`, via `MoveKinematic(body, pos, rot, fixedStep)` so the substeps see continuous velocity instead of a teleport.
   - Call `PhysicsSystem.Update(fixedStep, 1, tempAllocator, jobSystem)`.
4. Subtract consumed time; if the substep cap was reached and at least one fixed step remains, reset the accumulator to 0 (drops time rather than spiraling).
5. **Dynamic entity write-back**: for each enabled dynamic entity body, read Jolt world pose; if the entity has a parent, convert world position/rotation into parent-local `TransformComponent` values; write `Position` and Euler `Rotation` (`TransformRotationDegreesGet`). Scale is left unchanged.
6. **Ragdoll bone write-back**: for each enabled `Ragdoll` entity with a model, convert each simulated dynamic bone collider body pose back into a model-space joint world transform and then into local joint transforms; store them in `AnimationComponent::BoneOverrides` (creating an `AnimationComponent` when the model has a skeleton and none exists). Renderer skinning and bone-collider evaluation then use the same resolved pose.

`AccumulatorReset()` clears accumulated time; the editor calls it every frame while physics is paused. The Physics panel **Step Frame** calls `Step(scene, FixedTimestep)` once while paused.

Physics paused state is editor-only: `ClientLayer` checks `m_PhysicsPaused` before stepping; animations and scripts continue to run while physics is paused unless the user stops Play.

## Ragdolls

`Physics/RagdollBuilder.h/.cpp`:

- `RagdollBuild(scene, assets, entity, skeletonSlot = 0)`:
  - Fits one capsule/sphere collider to every bone in the selected skeleton (and preserves existing entity colliders/unrelated constraints).
  - Creates aligned parent/child `SwingTwist` constraints at bone pivots between the corresponding bone colliders.
  - Enables `RigidBodyComponent::Ragdoll`.
  - Returns counts of created bone colliders and constraints.
- `RagdollFitColliderToBone(scene, assets, entity, collider)` fits an existing bone collider's shape, offset and orientation to its bone.

Ragdoll mode behavior:

- On `Rebuild`, no entity compound body is created; bone colliders become dynamic bodies and the swing-twist constraints hold the skeleton chain together. Self-collision within the skeleton is disabled by the entity group filter.
- On each step, simulated bone body poses replace the animated pose through `AnimationComponent::BoneOverrides`, so the visual mesh follows the ragdoll.
- In the Inspector's Physics section, enabling **Ragdoll** when bone colliders/constraints are missing automatically calls `RagdollBuild`, and clears existing `BoneOverrides`. **Build Ragdoll From Skeleton** runs `RagdollBuild` explicitly. Bone colliders/constraints can also be added/removed individually; colliders can be fitted to bone or model bounds.

## Editor Integration

### Scene Graph

- Entity context menu: **Add Collider** (Box/Sphere/Capsule entity colliders, Bone Collider), **Remove Collider**, **Add Constraint** (Fixed/Point/Hinge/Slider/Swing Twist), **Remove Constraint**.
- Dragging an **entity** onto another entity with **Ctrl/Alt** creates a constraint instead of reparenting; dragging entities, colliders or bones onto a bone/collider/constraint/entity creates or binds constraint endpoints. Missing bone colliders are auto-created and fitted (`EnsureBoneCollider`).
- Bone drops on the same skeleton reparent bones (no constraint) unless **Ctrl/Alt** is held, which forces a constraint; cross-skeleton bone drops create constraints.
- Selecting a bone, collider or constraint focuses its fields in the Inspector/Physics editor.

### Inspector Physics Section

For the selected entity (`ClientPhysicsEditor.cpp`):

- **Body**: type (Static/Kinematic/Dynamic), mass, friction, restitution, gravity scale, enabled, ragdoll, **Build Ragdoll From Skeleton**.
- **Colliders**: list with per-collider fields (name, target entity/bone, skeleton/bone selection for bone colliders, shape, size/radius/height, local position/rotation, enabled), **Fit to Model Bounds** or **Fit to Bone**, add/remove buttons. When a collider is focused, the same fields plus removal are shown at the top.
- **Constraints**: list of constraints owned by the entity with type, endpoint body choices (entity compound or bone collider), local anchors, axis, limits, cone angle, friction, priority, enabled, add/remove. Endpoint choices exclude incompatible/disabled bodies and include enabled bone colliders, with validation before edits apply.
- Physics edits mark the world for rebuild; rebuilds happen when safe (not while an ImGui item is active).

### Physics Debug Overlay

**Renderer > Physics Debug** controls `PhysicsDebugSettings` (see [RENDERING.md](RENDERING.md#pass-order)): master enable, colliders, bone colliders, constraints, constraint axes, reset settings. The overlay colors static green, kinematic blue, dynamic orange and bone colliders purple.

## Persistence

`RigidBodyComponent`, `ColliderData` and `PhysicsConstraint` are serialized to scene files as `rigidbody`, `collider` and `constraint` records (see [PROJECTS.md](../PROJECTS.md#scene-file-scenesscenerune-runscene-1)); `PhysicsBodyRef::Entity` values are remapped on scene/project load. Constraint/collider `Name` strings are quoted.

Not persisted:

- World gravity, fixed timestep, max substeps, paused state (Physics panel runtime state).
- Physics debug visualization settings (editor session state).
- Jolt body IDs, contact state and constraints/bodies (rebuilt from ECS).
- `AnimationComponent::BoneOverrides` (ragdoll pose state; rebuilt/cleared per session).

## Limitations and Behaviors to Know

- **Dynamic bodies ignore ECS transform edits while playing**: after the first step, Jolt's pose overwrites `TransformComponent` for dynamic entity bodies. Use kinematic bodies for script/animation-driven movement; dynamic bodies are driven by Jolt.
- **Kinematic bodies follow ECS/animation**, interpolated across fixed substeps via `MoveKinematic`; collisions with dynamic bodies respond accordingly.
- **Bone colliders follow the animated skeleton** in normal mode (kinematic targets), using the skeleton pose after animation sampling and local bone overrides. With `Ragdoll` enabled, bone colliders drive the skeleton instead.
- **No collision event callbacks, triggers, sensors, ray casts, character controllers, joints-to-world shortcuts beyond body-ref endpoints, or soft bodies** are exposed.
- **One collision layer pair** (static vs moving); no custom collision layers/masks per collider beyond per-entity self-collision disabling.
- **Fixed capacities** from Jolt initialization (1024 bodies/broad-phase pairs/contact constraints/body pairs) bound very large scenes; exceeding them can fail body creation or trigger Jolt warnings.
- **Constraint endpoints** must reference enabled bodies; constraints referencing missing/disabled/same bodies are skipped at rebuild. Bone endpoints require an enabled matching bone collider at `body.Collider` index.
- **Changing physics data while playing** marks a rebuild; rebuilding clears Jolt bodies/constraints and resets simulation state (kinematic/dynamic velocities) from ECS poses.
- **Editing limitations**: there is no physics gizmo/handles for collider/constraint placement; fields are numeric/vector drag inputs. Constraint axes/anchors are expressed in the endpoint bodies' local frames.

---

*Last updated: 2026-12-27*
