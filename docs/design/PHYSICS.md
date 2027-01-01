# Physics

Rune Engine uses **Jolt Physics** for Play-mode simulation and edit-mode authoring. `PhysicsWorld` (`Core/Platform/Client/Physics/PhysicsWorld.*`) wraps Jolt's `PhysicsSystem` and maps ECS `RigidBodyComponent` data to Jolt bodies and constraints. Physics debug rendering and editor tools are layered on top.

## Configuration and World Setup

`PhysicsWorld::Initialize`:

- Registers Jolt's default allocator, factory and types with reference-counted global init/shutdown (`AcquireJolt`/`ReleaseJolt`).
- Uses a 10 MB temp allocator and a `JobSystemThreadPool` with `max(1, hardware_concurrency - 1)` workers.
- Initializes `JPH::PhysicsSystem` with `Init(1024, 0, 1024, 1024, ...)`: 1024 max bodies, automatic body mutex count (`0`), 1024 max body pairs and 1024 max contact constraints.
- Default gravity: `(0, -9.81, 0)`.
- Broad-phase object layers: **layer 0** = static/non-moving, **layer 1** = moving (kinematic/dynamic/bone). Jolt's object-layer pair filter disables static-vs-static pairs. Custom gameplay collision layers/masks are enforced by a shared `MaskedGroupFilter` on every Jolt body group: two bodies collide only when each body's 32-bit mask contains the other's layer bit (`CollisionLayer` 0–31, `CollisionMask` default `0xFFFFFFFF`).
- Uses `JPH::StaticCompoundShape` for entity colliders, and `JPH::EmptyShape` for colliderless entities so constraints can still attach to an entity body.
- Per-entity self-collision is disabled by the group filter **except** for bone pairs explicitly allowed by a constraint's `CollideConnected` flag. Sensor colliders are separate kinematic Jolt bodies and never contribute mass or physical response.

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
| `Motion` | `Static`, `Kinematic` or `Dynamic` (entity body motion; dynamic bone bodies are driven by their solver) |
| `Mass` | Dynamic body mass in kg (Jolt computes inertia from shape; clamped ≥ 0.001 kg). For solver bones, mass is distributed over the dynamic bones by collider volume |
| `Friction` | Body friction for entity and bone bodies |
| `Restitution` | Body restitution/bounciness |
| `GravityScale` | Gravity factor; kinematic/static entities use it on the entity body, kinematic bone bodies use `0`, dynamic solver bones multiply it by the solver's gravity scale |
| `Enabled` | Disables the whole rigid body if false |
| `CollisionLayer`, `CollisionMask` | Entity-body/interaction layer (0–31) and 32-bit mask; masks must permit each other for two bodies to collide |
| `Solvers` | Ordered vector of `PhysicsSolver` physical animation solvers owned by this entity. Replaces the old global `Ragdoll` flag. |
| `Colliders` | Ordered vector of `ColliderData` (entity and/or bone colliders) |
| `Constraints` | Ordered vector of `PhysicsConstraint` owned by this entity |

### `PhysicsSolver`

| Field | Meaning |
|-------|---------|
| `Name` | Display label |
| `Type` | `Ragdoll` (no drive toward animation) or `PhysicalAnimation` (spring-drives dynamic bones toward the animated pose using `DriveStrength`, `DriveDamping`, `MaxDriveForce`) |
| `SkeletonSlot` | Skeleton index in the entity's model |
| `RootBone` | Bone index that roots the solver subtree; `-1` covers the whole skeleton slot |
| `Depth` | Maximum descendant generations below `RootBone` (`-1` = all descendants, `0` = root only) |
| `IncludeControlBones` | Includes control bones in a whole-skeleton solver; an explicitly selected control root is always included |
| `Enabled` | Disables the solver without deleting its authored colliders/constraints |
| `GravityScale` | Multiplier applied to the rigid body gravity scale for dynamic solver bones |
| `LinearDamping`, `AngularDamping` | Damping on dynamic solver bones |
| `DriveStrength`, `DriveDamping`, `MaxDriveForce` | Physical Animation spring drive gains and force/torque limit (`MaxDriveForce` ≤ 0 means unlimited) |
| `BoneOverrides` | Per-bone `PhysicsBoneOverride` list: mass scale, gravity scale, linear/angular damping (`< 0` keeps solver default), drive strength scale, collision enabled, collision layer, collision mask |

### `ColliderData`

| Field | Meaning |
|-------|---------|
| `Name` | Display/debug label |
| `Target` | `Entity` (part of compound body) or `Bone` (separate body attached to skeleton joint) |
| `SkeletonSlot` | Skeleton index in the entity's model (`model.skeletonIds`) |
| `BoneIndex` | Joint index in that skeleton (for bone colliders) |
| `Shape` | `Box`, `Sphere`, `Capsule`, `ConvexHull` |
| `ShapeSize` | Box full extents (x, y, z); Jolt half-extents are `*ShapeSize * 0.5`. Also used as the convex hull fallback box extent |
| `Radius` | Sphere/capsule radius (min 0.01) |
| `Height` | Capsule total height (min `2*radius`; Jolt half-height = `Height/2 - radius`) |
| `LocalPosition`, `LocalRotation` | Collider offset/orientation relative to entity body or bone (rotation in Euler degrees) |
| `Enabled` | Skips creating this collider when false |
| `IsSensor` | Creates a separate kinematic sensor shape that reports contact events but has no physical response and is skipped for mass/volume |
| `CollisionLayer`, `CollisionMask` | Collider layer (0–31) and 32-bit mask (default all); used for the body group filter |
| `HullPoints` | Collider-local source points for `ConvexHull`, generated by fitting loaded mesh vertices. Jolt builds the hull from up to 200 downsampled points; degenerate hulls fall back to the point AABB box. |

Shape volume is summed per dynamic solver bone and used to distribute mass across dynamic bone bodies. Convex hull volume uses 75% of the source point AABB volume as a stable approximation.

### `PhysicsConstraint` and `PhysicsBodyRef`

- `PhysicsBodyRef { EntityId Entity; PhysicsBodyKind Kind; int SkeletonSlot; int BoneIndex; }` identifies a constraint endpoint. `Kind == Entity` targets the entity's compound body; `Kind == Bone` targets a skeleton joint directly via `(SkeletonSlot, BoneIndex)`, independent of collider setup.
- `ConstraintType`: `Fixed`, `Point`, `Hinge`, `Slider`, `SwingTwist`.
- `Name`, `BodyA`, `BodyB`, `Enabled`, `Priority` (Jolt constraint priority, clamped ≥ 0).
- `LocalAnchorA`, `LocalAnchorB` — anchors in each endpoint's local frame: entity-local for entity endpoints, bone-local for bone endpoints. They are transformed into world using the evaluated endpoint pose when constraints are created.
- `Axis` — local axis on body A transformed into world; `LocalAnchorB`/`Axis` follow body A's frame (bone-local when A targets a bone). Hinge/Slider/SwingTwist use this axis; Slider uses raw distance limits, Hinge uses degrees converted to radians, SwingTwist uses twist limits in degrees.
- `LimitsMin`, `LimitsMax` — Hinge/SwingTwist angular limits in degrees; Slider linear limits (Jolt units, usually meters). Defaults −180/+180.
- `ConeAngle` — SwingTwist half-cone angle in degrees (clamped 0–180); swing uses a cone.
- `Friction` — Hinge/SwingTwist max friction torque, Slider max friction force (0 = frictionless).
- `Priority` — Jolt constraint priority (non-negative).
- `CollideConnected` — allows collision between the two connected bodies (otherwise same-entity pairs are suppressed by default).
- `MotorEnabled`, `MotorFrequency`, `MotorDamping`, `MotorTarget`, `MotorMaxForce` — hinge/twist/slider motor drive using Jolt spring settings; target is degrees for Hinge/SwingTwist and meters for Slider.

A constraint is stored on the **owning entity's** `RigidBodyComponent::Constraints`, but its `BodyA`/`BodyB` references can point to other entities or bones. The owner entity only needs the component for grouping/storage/serialization; both referenced endpoints must resolve to enabled distinct bodies.

## Body Creation (`PhysicsWorld::Rebuild`)

`Rebuild(scene)` clears all Jolt bodies and constraints, then creates bodies from the current ECS state. It is called on Play start/stop, after undo/redo, on scene/project load, and after edit-mode physics changes. At the end it calls `OptimizeBroadPhase` to rebuild a balanced broad-phase tree (avoiding Jolt quadtree node exhaustion when bodies are repeatedly cleared/re-added during editing).

For each enabled `RigidBodyComponent`:

1. Compute entity world transform via `EntityWorldTransformGet` (hierarchy-aware).
2. Create a per-entity `GroupFilterTable` with subgroups `0` (entity compound) and `1..N` (bone bodies); disable self-collision among all of them.
3. **Entity body** (unless suppressed by an active physics solver):
   - A solver-driven entity suppresses its compound body as long as no enabled constraint anywhere targets the entity as an endpoint. Referencing the entity keeps the body alive so control bones and other systems can anchor to it.
   - Combine enabled `Target == Entity` colliders into a `StaticCompoundShape` with each child's local position/rotation and shape; if none exist, use `EmptyShape`. `ConvexHull` children use Jolt `ConvexHullShapeSettings` from `HullPoints` (degenerate hulls fall back to a centered AABB box).
   - Map motion: `Static` → `EMotionType::Static` layer 0; `Kinematic` → `Kinematic` layer 1; `Dynamic` → `Dynamic` layer 1.
   - Apply friction, restitution, gravity scale; dynamic bodies compute inertia with mass override (`max(0.001, Mass)`). Static bodies are created without activation; moving bodies activate.
   - User data stores the `EntityId`.
4. **Bone bodies**: one Jolt body per bone that has enabled `Target == Bone` colliders, is referenced by an enabled constraint, or is covered by an enabled `PhysicsSolver`:
   - Body origin is the evaluated bone pivot world transform from `PhysicsBoneWorldTransformGet` (entity world × mesh local × joint world), using a per-frame `ColliderPoseCache` so each skeleton is evaluated once. Rotation is decomposed from an orthonormalized basis; entity, model and joint scales are applied to shapes via Jolt `Shape::ScaleShape` (entity colliders scale with the entity transform; bone colliders scale with entity + joint animation scale). Kinematic bone shapes are rescaled when animated scale changes.
   - An inactive `AnimationComponent` (not playing at Time 0) or no component evaluates the skeleton bind/T pose in both rendering and physics; solver `BoneOverrides` still apply.
   - Enabled bone colliders on that bone become child shapes of a `StaticCompoundShape` in bone-local space (`LocalPosition`/`LocalRotation`); bones with no colliders use `EmptyShape`.
   - Bones covered by an enabled solver are **Dynamic** and use the solver's gravity multiplier and linear/angular damping. All other bone bodies (including control bones with colliders or constraints) are **Kinematic** with zero gravity.
   - Dynamic bone mass is distributed by summed collider volume across dynamic bones in the entity, with a floor of 0.005 kg.
   - Each bone body's collision subgroup is its build index + 1; keyed by `(EntityId, skeletonSlot, boneIndex)` for constraint lookup, with a `Dynamic` flag used by stepping/write-back.
5. **Constraints** (`CreateConstraints`): for each enabled owner body and enabled constraint, resolve `BodyA`/`BodyB` directly to entity or bone Jolt bodies, skip invalid/same bodies, compute world anchors from the actual Jolt body poses, and create:
   - **Point** — `JPH::PointConstraint` at world anchors.
   - **Hinge** — `JPH::HingeConstraint` with world hinge axis/normal, degree limits converted to radians, friction as `mMaxFrictionTorque`.
   - **Slider** — `JPH::SliderConstraint` with axis/normal, `mAutoDetectPoint = false`, raw limits, friction as `mMaxFrictionForce`.
   - **Swing Twist** — `JPH::SwingTwistConstraint` with twist axis/normal, cone swing type (`Cone`), swing half-cone angle from `ConeAngle`, twist limits converted to radians, friction torque.
   - **Fixed** — `JPH::FixedConstraint` at anchors with identical world axes for both bodies (`mAutoDetectPoint = false`) so Jolt stores the current relative orientation as rest pose instead of snapping to centers of mass.
   - Local anchors are multiplied by the endpoint body's scale before rotating into world space, so constraints stay aligned with scaled joints/entities.
   - Constraints are added to Jolt with clamped priority and tracked for cleanup.

If entity or bone creation fails (invalid shape etc.), warnings are logged and the body is skipped; constraints referencing missing bodies are skipped.

## Stepping (`PhysicsWorld::Step`)

`Step(scene, deltaTime)` runs during Play only:

1. **Kinematic targets**: for each enabled kinematic entity body and each enabled non-dynamic bone body, compute its target world position/rotation from the entity transform or evaluated bone pivot and remember the body's current Jolt pose.
2. **Accumulator**: add `clamp(deltaTime, 0, 0.1)` to a fixed-step accumulator. `stepsToRun = min(MaxSubSteps, floor(accumulator / FixedTimestep))`.
3. For each fixed substep `s`:
   - `alpha = (s + 1) / stepsToRun`.
   - Move each kinematic target from its start pose toward the current frame target using linear interpolation and quaternion `SLERP`, via `MoveKinematic(body, pos, rot, fixedStep)` so the substeps see continuous velocity instead of a teleport.
   - Call `PhysicsSystem.Update(fixedStep, 1, tempAllocator, jobSystem)`.
4. Subtract consumed time; if the substep cap was reached and at least one fixed step remains, reset the accumulator to 0 (drops time rather than spiraling).
5. **Dynamic entity write-back**: for each enabled dynamic entity body, read Jolt world pose; if the entity has a parent, convert world position/rotation into parent-local `TransformComponent` values; write `Position` and Euler `Rotation` (`TransformRotationDegreesGet`). Scale is left unchanged.
6. **Solver bone write-back**: for each enabled entity with at least one dynamic bone body, convert each simulated dynamic bone pose (body origin is the bone pivot) back into a model-space joint world transform and then into local joint transforms; store them in `AnimationComponent::BoneOverrides` (creating an `AnimationComponent` when the model has a skeleton and none exists). Kinematic bones outside every solver are not written back and continue to follow animation/IK, so partial solvers blend with animated bones. Renderer skinning and bone-collider evaluation then use the same resolved pose.

`AccumulatorReset()` clears accumulated time; the editor calls it every frame while physics is paused. The Physics panel **Step Frame** calls `Step(scene, FixedTimestep)` once while paused.

Physics paused state is editor-only: `ClientLayer` checks `m_PhysicsPaused` before stepping; animations and scripts continue to run while physics is paused unless the user stops Play.

## Physics Solvers

`Physics/PhysicsSolverBuilder.h/.cpp` and `Physics/PhysicsSolverUtils.h/.cpp`:

- `PhysicsSolverBoneIndicesGet(skeleton, solver, slot, out)` resolves a solver branch: `RootBone = -1` covers the whole skeleton slot; otherwise `RootBone` plus descendants up to `Depth` (`-1` = all). Control bones are skipped unless `IncludeControlBones` is set, except an explicitly selected control root, which is always included.
- `PhysicsSolverBuild(scene, assets, entity, solverIndex)` adds missing geometry for the solver branch:
  - One mesh-fitted `ConvexHull` collider per solver bone, using vertices primarily weighted to that bone expressed in bind-bone-local space. If no usable weighted vertices exist, falls back to a fitted capsule/sphere.
  - One aligned parent/child `SwingTwist` constraint at each bone pivot, including a boundary joint to a parent outside the solver (that parent body remains kinematic).
  - Existing authored colliders/constraints are preserved; duplicate parent/child constraints are not added.
- `PhysicsFitColliderToBone(scene, assets, entity, collider)` fits a bone collider to its bone: convex hulls from weighted mesh vertices, other shapes as capsule/sphere.
- `PhysicsColliderHullFit(scene, assets, entity, collider)` builds collider-local convex hull points from the model (entity target) or weighted bone vertices (bone target), deduplicating via a spatial grid and farthest-point sampling to at most 200 points.

Full or partial physical animation:

- Per-entity `PhysicsSolver` records replace the old global `Ragdoll` checkbox. Multiple solvers can drive disjoint or overlapping branches of the same rig; bones covered by any enabled solver become dynamic, all other bones remain kinematic (animated/IK).
- On `Rebuild`, a solver-driven entity suppresses its compound body only when no enabled constraint references the entity; referencing it keeps the body active so control bones and other systems can anchor to it.
- On each step, only dynamic solver bones write poses through `AnimationComponent::BoneOverrides`; kinematic bones outside the solver continue following animation and IK.
- `PhysicalAnimation` solvers apply a spring drive toward each dynamic bone's animated target each substep: force = `(positionError * DriveStrength - linearVelocity * DriveDamping) * mass`, torque similarly from rotation error/angular velocity; `MaxDriveForce > 0` clamps force and torque. Per-bone overrides scale mass/gravity/damping/drive and can disable collision or override layer/mask; disabled collision skips those bone colliders when building bodies.
- Control bones are ordinary skeleton joints for constraint endpoints. A control bone with a collider or referenced by a constraint gets a Jolt body; adding it to (or rooting) a solver makes it dynamic, and **Constrain to Entity Body (Fixed)** or any endpoint combination can connect it to entity bodies and other entities' bones.

Convex hull colliders:

- `MeshAsset::collisionVertices` retains CPU-side positions/joint indices/weights from model load for hull fitting.
- Entity hulls use all model mesh vertices transformed by each mesh instance's local transform; bone hulls use vertices whose dominant skin weight belongs to that bone, transformed into bone bind-local space using the skeleton's authored skin `inverseBind` matrix (the same matrix the skinning shader applies), so hulls and deformed mesh share the exact bone-local frame during animation. Project load refreshes stored convex hull points from the remapped models to migrate older saved hulls.
- Jolt builds `ConvexHullShape` from up to 200 points with a 0.02 convex radius. Degenerate hulls fall back to a centered AABB box built from the same points. Debug rendering draws hull face edges.

## Runtime Queries and Events

- **Contacts**: a Jolt `ContactListener` records `PhysicsContactEvent` entries during each `Step` (cleared at the start of the step). Each event stores entity A/B, skeleton slot/bone A/B (`-1` for entity bodies), world contact point, normal, impulse (0 for sensors), and a `Sensor` flag set when either body is a sensor. `PhysicsWorld::ContactsGet()` returns the most recent step's events; Lua exposes `rune.getContactCount()`/`rune.getContact(index)`, and native gameplay exposes `PhysicsContactCountGet`/`PhysicsContactGet`.
- **Sensors**: enabled `ColliderData::IsSensor` shapes are created as separate kinematic Jolt bodies with `mIsSensor = true`. They report contacts (with `Sensor = true`) but apply no physical response and are excluded from mass/volume distribution.
- **Raycast**: `PhysicsWorld::Raycast(origin, direction, maxDistance, hit, ignoreEntity)` takes a normalized direction and length; it casts the world (skipping bodies owned by `ignoreEntity`) and fills entity, skeleton slot/bone, hit point, surface normal, and distance. Exposed as `rune.raycast` and host `PhysicsRaycast`. Sensors are still raycastable Jolt bodies.
- **Character controller**: `CharacterControllerComponent` (see `ECS/Components.h`) stores capsule/mass/slope/step/snap/collision-filter/movement/jump/root-motion/foot-IK/camera configuration. `PhysicsWorld::CharacterControllerStep` maintains a persistent Jolt `CharacterVirtual` per entity (shape, mass, `mMaxStrength` push strength, skin padding, supporting volume, max slope), applies gravity in air and platform Y on ground, runs `ExtendedUpdate` with configured stick-to-floor/stairs and a body filter that ignores self and enforces collision layer/mask, and returns grounded/steep/wall/ground-normal/velocity state. `CharacterControllersUpdate` (Character/CharacterRuntime.cpp) polls input actions or script external input, applies acceleration/deceleration/air control, facing, jump buffering/coyote time/multi-jump, root motion, animation parameter sync, foot IK raycasts (`RigFootPlacementSolve` with weight), and follow-camera updates. On Play, it runs after animation advance and before scripts/physics. `CharacterControllerReset` clears persistent states on scene rebuild/teleport. Legacy transient `CharacterMove` remains as a thin script helper.
- **Foot placement**: `RigFootPlacementSolve(scene, assets, physics, entity, slot, footBone, controlBone, maxDistance = 2, groundOffset = 0, weight = 1)` raycasts downward from the foot bone (ignoring the same entity), converts the hit point to model space, blends the target with the control's current world position by `weight`, and positions the control bone's local override. Pair it with a Two Bone/CCD IK solver targeting that control bone. Exposed as `rune.placeFootIK` and host `FootPlacementSolve`. `CharacterControllersUpdate` calls it each grounded frame for configured left/right foot controls and resets the control override while airborne.

## Editor Integration

### Asset Editor

- **Physics Solvers** section (always visible for the active skeleton slot): add a Ragdoll or Physical Animation solver for the selected bone branch or the whole skeleton, edit enabled/name/type/root/depth/include-controls/gravity/damping, drive strength/damping/max force, per-bone overrides (mass/gravity/damping/drive/collision), remove, or rebuild missing colliders/joints. Adding a solver auto-builds mesh-fitted convex hull colliders and aligned constraints, clears `BoneOverrides`, and rebuilds physics. **Preview Physics** in the Asset Editor toolbar temporarily simulates the rig without entering Play.
- **Bone Physics** is edited for the selected bone: convex hull/box/sphere/capsule colliders with add/remove/fit, sensor and collision layer/mask fields, constraints referencing the selected bone (including collide-connected and motor drive fields), **Add Constraint to Parent**, and **Constrain to Entity Body (Fixed)**. A **Collider Gizmo** toolbar toggle edits the selected bone collider's local transform in the Rig Viewport.
- Constraint endpoints are chosen directly from entity bodies and skeleton bones (including control bones on any entity), never from bone colliders. Removing a bone collider never removes or reindexes constraints.
- Deleting an editor-created bone remaps solver roots and discards solvers whose root bone was removed.

### Inspector Physics Section

For the selected entity (`ClientPhysicsEditor.cpp`):

- **Body**: type (Static/Kinematic/Dynamic), mass, friction, restitution, gravity scale, enabled, and a solver count summary. The old global **Ragdoll** checkbox and **Build Ragdoll From Skeleton** button are removed; solvers are authored in the Asset Editor.
- **Colliders**: list with per-collider fields (name, target entity/bone, skeleton/bone selection for bone colliders, shape including **Convex Hull**, size/radius/height, hull point count, local position/rotation, enabled), **Fit to Model**/`Fit Hull to Model`/`Fit to Bone`/`Fit Hull to Bone`, add/remove buttons. Scene Graph **Add Collider > Convex Hull** creates a model-fitted entity hull.
- **Constraints**: in the Asset Editor Inspector, constraints referencing the selected bone are listed with type, endpoint choices (entity body or skeleton bone, including control bones), local anchors, axis, limits, cone angle, friction, priority, enabled, add/remove. Endpoint choices cover enabled entities and their loaded skeleton bones.
- Physics edits mark the world for rebuild; rebuilds happen when safe (not while an ImGui item is active).

### Physics Debug Overlay

**Renderer > Physics Debug** controls `PhysicsDebugSettings` (see [RENDERING.md](RENDERING.md#pass-order)): master enable, colliders, bone colliders, constraints, constraint axes, reset settings. The overlay colors static green, kinematic blue, dynamic orange and bone colliders purple.

## Persistence

`RigidBodyComponent`, `PhysicsSolver`, `PhysicsBoneOverride`, `ColliderData` and `PhysicsConstraint` are serialized to scene files as `rigidbody`, `solver`, `solverbone`, `collider` and `constraint` records (see [PROJECTS.md](../PROJECTS.md#scene-file-scenesscenerune-runscene-1)); `PhysicsBodyRef::Entity` values are remapped on scene/project load. Entity bodies persist `CollisionLayer`/`CollisionMask`; constraint endpoints persist their skeleton slot and bone index; convex hull colliders persist their `HullPoints` after the enabled flag, followed by optional sensor/layer/mask fields; constraints persist optional collide-connected and motor fields. Solver records persist type and optional drive gains; `solverbone` rows persist per-bone overrides. Legacy `rigidbody` records with the old trailing ragdoll flag migrate to a full-skeleton solver on load (excluding control bones), and legacy scenes that stored collider-index constraint endpoints are migrated to direct bone references. Constraint/collider/solver `Name` strings are quoted.

Not persisted:

- World gravity, fixed timestep, max substeps, paused state (Physics panel runtime state).
- Physics debug visualization settings (editor session state).
- Jolt body IDs, contact state and constraints/bodies (rebuilt from ECS).
- `AnimationComponent::BoneOverrides` (ragdoll pose state; rebuilt/cleared per session).

## Limitations and Behaviors to Know

- **Dynamic bodies ignore ECS transform edits while playing**: after the first step, Jolt's pose overwrites `TransformComponent` for dynamic entity bodies. Use kinematic bodies for script/animation-driven movement; dynamic bodies are driven by Jolt.
- **Kinematic bodies follow ECS/animation**, interpolated across fixed substeps via `MoveKinematic`; collisions with dynamic bodies respond accordingly.
- **Bone bodies follow the animated skeleton** when not covered by a solver (kinematic targets at bone pivots, carrying their bone colliders as compound children), using the skeleton pose after animation sampling and local bone overrides. Bones covered by an enabled solver are dynamic and drive the skeleton instead, including control bones that root or belong to a solver.
- **Removing a solver** stops driving its branch but leaves authored colliders and constraints in place; remove them explicitly if they should not remain as kinematic colliders.
- **Sensors and contact events** are polled per step (`ContactsGet`); there are no per-body begin/end callbacks or persistent contact manifold API. Contacts are cleared at the start of each `Step`, so events only cover the most recent step.
- **Collision filtering** uses 32 custom layers (`CollisionLayer` 0–31) plus 32-bit masks on entity bodies, colliders and per-bone overrides; two bodies collide only when both masks include the other's layer, and same-entity bodies stay suppressed unless connected by a `CollideConnected` constraint.
- **Raycasts and shape queries** return the closest world hit (including sensors). `Raycast` accepts optional ignore lists, collision masks and layer checks; `SphereCast`, `CapsuleCast`, `OverlapSphere` and `QueryBlocked` use the same filters. Lua exposes `rune.raycast`, `rune.sphereCast`, `rune.capsuleCast`, and `rune.overlapSphere`.
- **Character controller** uses a persistent Capsule, Sphere or Box Jolt `CharacterVirtual` with configurable dimensions, slopes, steps, grounding, collision filters, jump/coyote/buffer/variable jump height, surface friction modifiers, platform velocity/yaw carry, drop-through of one-way bodies, animation parameter driving, root motion and foot IK. Movement modes Grounded/Ladder/Swim/Fly/Slide are exposed in the Asset Editor; scripts can switch them with `rune.setCharacterMovementMode`.
- **Foot placement** iterates every configured `CharacterControllerComponent::FootIkEntries` (arbitrary count, e.g. 2 humanoid or 4 quadruped legs) in order. Each entry raycasts downward from its foot bone, blends by weight, positions its control bone and (when `AlignToGround` is enabled) rotates toward the ground normal; per-entry runtime results (grounded/applied/weight/ground point/normal) are stored in `FootIkStates`. Character runtime passes the resolved character ground normal each grounded frame. Scripts configure entries through `setFootIk`/`getFootIkState`; legacy `characterfoot` rows load into the first two entries.
- **One-way platforms** are flagged per `RigidBodyComponent` (`OneWayPlatform`); the character body filter ignores those bodies while a DropThrough action or script request is active.
- **Surface response** uses the ground rigid body's `SurfaceName` (reported through character events `Surface:<name>`) and `Friction` (scales character speed/acceleration).
- **No soft bodies** or joints to world shortcuts beyond body-ref endpoints.
- **Fixed capacities** from Jolt initialization (1024 bodies/broad-phase pairs/contact constraints/body pairs) bound very large scenes; exceeding them can fail body creation or trigger Jolt warnings.
- **Constraint endpoints** must reference enabled bodies; constraints referencing missing/disabled/same bodies are skipped at rebuild. Bone endpoints reference `(EntityId, SkeletonSlot, BoneIndex)` directly; the bone body is created if that bone has colliders or is referenced by a constraint (empty shape when it has no colliders).
- **Changing physics data while playing** marks a rebuild; rebuilding clears Jolt bodies/constraints and resets simulation state (kinematic/dynamic velocities) from ECS poses.
- **Editing limitations**: bone collider local transforms and constraint handles have Asset Editor gizmos: Anchor A/Anchor B translate the local anchor in its endpoint frame and Axis rotates the constraint direction in Endpoint A's frame. Limits, cone angle, friction, motor settings and entity collider fields remain numeric/vector fields. Constraint axes/anchors are expressed in endpoint frames (entity-local or bone-local).

---

*Last updated: 2026-12-27*
