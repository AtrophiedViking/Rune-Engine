# Entity Component System (ECS)

## Purpose

Rune Engine's ECS is a lightweight, reflection-free registry and scene layer in namespace `Rune`, located at `Core/Platform/Client/ECS/`. It stores all persistent scene state and is shared by the renderer, animation, physics, scripting and editor.

## Entity Handles

`Core/Platform/Client/ECS/Entity.h`:

- `EntityId` is a `uint64_t`: `(generation << 32) | index`.
- `InvalidEntityId = 0`.
- Helpers: `MakeEntityId(index, generation)`, `EntityIndex(id)`, `EntityGeneration(id)`.
- Each slot holds an index and generation. `Registry::Destroy` removes the entity's components, increments the slot generation and frees the index for reuse. Stale IDs fail `Registry::Alive`.
- Entity IDs are runtime values. Scene serialization writes them for intra-file references; `ProjectLoad`/Play restoration remap them to newly created runtime IDs.

## Registry

`Core/Platform/Client/ECS/Registry.h/.cpp`:

- Components are stored in per-type sparse-set pools (`ComponentPool<T>`): a dense `std::vector<T>` plus a sparse index map from entity index to dense slot.
- `Emplace<T>(entity, args...)` replaces an existing component of that type or appends/inserts into the dense arrays; returns a reference.
- `TryGet<T>` returns a pointer or null; `Has<T>` checks presence; `Remove<T>` swap-and-pops the dense slot and updates the sparse map.
- `Destroy(entity)` removes the entity from every component pool (via `ComponentPoolBase`) after the caller handles hierarchy; `Scene::DestroyEntity` first destroys children recursively and detaches from its parent.
- `Each<Ts...>(fn)` iterates live entities that have all requested component types; `EachEntity(fn)` visits every live entity. `Clear()` resets all pools and slots; `EntityCount()` reports live count.
- There is no component type registration or runtime reflection; iteration is compile-time typed.

## Components (`ECS/Components.h`)

| Component | Fields | Purpose |
|-----------|--------|---------|
| `NameComponent` | `Name` | Display name in Scene Graph/Inspector; `Scene::FindByName` and script/gameplay lookup. |
| `TransformComponent` | `Position`, `Rotation` (Euler degrees), `Scale` | Local transform relative to parent. World transforms derive through the hierarchy. |
| `HierarchyComponent` | `Parent`, `Children` | Parent entity ID and ordered child list; roots live in `Scene::RootsGet()`. |
| `CameraComponent` | `FieldOfView`, `NearClip`, `FarClip`, `Primary` | Scene camera; Play/viewport uses `SceneCameraGet`. |
| `LightComponent` | `Direction`, `Color`, `Intensity` | Directional light used by renderer (up to 8 active). |
| `MeshComponent` | `Model` (`AssetId`), `Visible`, `MaterialOverrides` | Instances a `ModelAsset`; `MaterialOverride { AssetId Material; MaterialAsset Value; }` overrides a model material. |
| `AnimationComponent` | `Animation` (`AssetId`), `Time`, `Speed`, `Loop`, `Playing`, `BoneOverrides` | Clip selection (invalid ID = model primary clip), playback state and runtime per-bone local overrides (physics solver output). |
| `ScriptComponent` | `Scripts` (`vector<AssetId>`), `Behaviors` (`vector<string>`) | Lua/node-graph script assets and named native C++ gameplay behaviors attached to the entity. |
| `RigidBodyComponent` | `Motion`, `Mass`, `Friction`, `Restitution`, `GravityScale`, `Enabled`, `Solvers`, `Colliders`, `Constraints` | Jolt body settings, per-entity physics solvers, collider list and owned constraint list. |

Physics-related nested types in `Components.h`:

- `RigidBodyType { Static, Kinematic, Dynamic }`.
- `PhysicsSolverType { Ragdoll }`; `PhysicsSolver { Name, Type, SkeletonSlot, RootBone, Depth, IncludeControlBones, Enabled, GravityScale, LinearDamping, AngularDamping }` selects a skeleton branch for physical animation. Bones outside every enabled solver remain kinematic.
- `ColliderData { Name, Target (Entity/Bone), SkeletonSlot, BoneIndex, Shape (Box/Sphere/Capsule/ConvexHull), ShapeSize, Radius, Height, LocalPosition, LocalRotation, Enabled, HullPoints }`.
- `ConstraintType { Fixed, Point, Hinge, Slider, SwingTwist }`.
- `PhysicsBodyKind { Entity, Bone }`; `PhysicsBodyRef { EntityId Entity; PhysicsBodyKind Kind; int SkeletonSlot; int BoneIndex; }` — entity endpoints target the entity compound body; bone endpoints target a skeleton joint directly, independent of colliders.
- `PhysicsConstraint { Name, Type, BodyA, BodyB, LocalAnchorA, LocalAnchorB, Axis, LimitsMin, LimitsMax, ConeAngle, Friction, Priority, Enabled }`.

See [PHYSICS.md](PHYSICS.md) for exact semantics and [SCRIPTING.md](../SCRIPTING.md) for script/behavior dispatch.

## Transform Utilities

`ECS/TransformUtils.h` is the single source for transform math shared by renderer, physics, animation, editor and scripts:

- Euler-degree ↔ rotation matrix/quaternion conversion (`TransformRotationMatrixGet`, `TransformRotationDegreesGet`, etc.).
- Local transform composition (`TransformLocalTransformGet`/`TransformMatrixGet`) and hierarchy world transform evaluation (`EntityWorldTransformGet`).
- All `TransformComponent::Rotation` values are **Euler degrees**, while Jolt and shader rotations use quaternions/matrices produced by these helpers.
- Editor reparenting preserves world pose by adjusting a child's local transform using the parent world transform (`EditorTransformApply`); physics inverse-transforms dynamic body world poses into parent-local transforms when writing back.

## Scene

`Core/Platform/Client/ECS/Resource/Scene.h/.cpp` wraps a `Registry` and manages roots and hierarchy invariants:

- `CreateEntity(name, parent)` creates an entity with `NameComponent`, `TransformComponent` and `HierarchyComponent`; attaches it as a child of a live `parent` or appends it to `m_Roots`.
- `DestroyEntity(entity)` recursively destroys children, detaches from parent/root list and removes the entity from the registry.
- `CanSetParent(child, parent)` rejects self-parenting, same-parent no-op, non-live entities, entities without hierarchy components and cycles (checks `IsDescendant(parent, child)`). `SetParent` detaches from the old parent/roots then attaches to the new parent/root.
- `FindByName(name)` returns the first live entity whose `NameComponent::Name` matches, or `InvalidEntityId`.
- `Clear()` resets the registry and roots.
- `SaveToString()` / `SaveToFile(path)` serializes live entities and components in a text format.
- `LoadFromString(data, remap)` / `LoadFromFile(path)` parses the text format, validates references, creates entities/hierarchy/components and optionally returns a saved-ID → runtime-ID map.
- `RootsGet()` exposes the root list for hierarchy traversal and editor display.

### Scene Serialization Summary

Header: `RuneScene 1`. Records: `entity`, `transform`, `camera`, `light`, `mesh`, `material`, `animation`, `script`, `behavior`, `rigidbody`, `solver`, `collider`, `constraint`. Exact fields, optional material tails and examples are documented in [PROJECTS.md](../PROJECTS.md#scene-file-scenesscenerune-runscene-1).

Key behaviors:

- `LoadFromString` reads all entities first, then attaches component records that reference saved entity IDs; unknown references / duplicate entity IDs / malformed records fail the load.
- Parent links are restored after all entities exist; children lists are rebuilt from parent fields (not serialized explicitly).
- Script, behavior, model/material/animation/texture and physics body references are stored by ID/index. `ProjectLoad` remaps asset IDs before/while loading; physics entity references are remapped from saved to runtime entity IDs after loading.
- Material overrides use an extensible tail: older records up to the quoted material name still parse; newer fields (alpha, double-sided, Full BSDF parameters, remaining texture slots, UV transforms) are optional when present and validated/clamped on load.
- `AnimationComponent::BoneOverrides` are runtime-only and not serialized.
- The same serializer backs scene files, Play/Stop snapshots and undo/redo `SceneSnapshot`s.

## System Integration

| Subsystem | How it uses the ECS |
|-----------|---------------------|
| Renderer | Walks registry for `MeshComponent`, `TransformComponent`, hierarchy, `AnimationComponent`, `LightComponent`, `CameraComponent`, `ScriptComponent`; builds draw lists, lights, shadow casters, skinning palettes and material overrides. |
| Animation | Advances `AnimationComponent::Time`; samples `AnimationAsset` channels against `SkeletonAsset`; applies `BoneOverrides`. Models without an `AnimationComponent` are static. |
| Physics | Reads `RigidBodyComponent`/`PhysicsSolver`/`ColliderData`/`PhysicsConstraint` to build Jolt bodies/constraints; writes dynamic entity poses back to `TransformComponent` and dynamic solver-bone poses to `AnimationComponent::BoneOverrides`. |
| Lua scripting | Reconciles `ScriptComponent::Scripts` each update, creates per-entity instances and exposes transform/name/time operations through `rune.*`. |
| C++ gameplay | Reconciles `ScriptComponent::Behaviors` by name; exposes transform/name/time/log callbacks through `RuneGameplayHost`. |
| Editor | Scene Graph displays hierarchy/bones/colliders/constraints/scripts; Inspector edits components; gizmo edits transforms; physics editor edits colliders/constraints; add/remove/reparent operations keep hierarchy and selection consistent. |
| Project save/load | Serializes scene, assets/manifest remapping, script IDs/behavior names, skeleton edits and physics data. |

## Update and Lifetime Notes

- Hierarchy-cycle prevention is enforced by `Scene::SetParent`; direct mutation of `HierarchyComponent` fields should use `Scene` APIs to keep the roots list and children lists consistent.
- `Scene::DestroyEntity` recursively destroys children; removing a parent does not orphan children.
- `Registry::Each`/`EachEntity` must not destroy entities or mutate pools in ways that invalidate the iteration unless the calling code is designed for it (for example copying IDs first, as Lua/gameplay reconcile and several editor loops do).
- `Scene` has no built-in stable persistence IDs; saved/runtime ID mapping is handled by `LoadFromString` and `ProjectLoad`.
- `Scene` is not thread-safe; all ECS access happens on the main thread in current code. Physics workers operate only on Jolt's own bodies during `PhysicsSystem.Update`.
- Components are plain data; systems use `TryGet`/`Each` and tolerate missing optional components (for example an entity without a transform simply ignores transform writes).

## Adding New Component Data

1. Add the struct to `ECS/Components.h` (or include its header from there).
2. Use `Registry::Emplace/TryGet/Has/Remove` in systems that need it.
3. Extend `Scene::SaveToString`/`LoadFromString` (`LoadedEntity` + record tokens) so Play snapshots, undo/redo, scene files and project load include the data. Keep old files loadable where practical.
4. Update editor UI (Scene Graph/Inspector/context menu) and any project manifest ownership if the component stores `AssetId`s.
5. Add rebuild/invalidation hooks where required (for example physics edits call `PhysicsWorld::Rebuild`, animation pose changes invalidate cached poses).
6. Update this document and [PROJECTS.md](../PROJECTS.md).

---

*Last updated: 2026-12-27*
