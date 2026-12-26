# Entity Component System (ECS) Design

## Purpose

Design document for Rune Engine's entity-component system.

---

## Current State

- **Location:** `Core/Platform/Client/ECS/`
- **Status:** Initial implementation in place, integrated with the editor
- **Namespace:** `Rune`

### Entity handles

- Entity IDs are 64-bit handles packing a 32-bit index and a 32-bit generation.
- Destroyed entities advance their generation, so stale IDs fail `Registry::Alive`.
- Freed indices are reused for new entities.

### Registry

- Components are stored in typed sparse-set pools (dense component array plus an index map).
- `Emplace`, `TryGet`, `Has`, `Remove` and `Each<Ts...>` operate through the registry.
- `Destroy` removes the entity from every component pool before recycling its slot.
- `EachEntity` visits every live entity and is used by scene traversal and saving.

### Core components

| Component | Purpose |
|-----------|---------|
| `NameComponent` | Display name in the Scene Graph and Inspector |
| `TransformComponent` | Position, Euler rotation and scale |
| `HierarchyComponent` | Parent entity and ordered child list |
| `CameraComponent` | Field of view, clip planes and primary flag |
| `LightComponent` | Direction, color and intensity |
| `MeshComponent` | Model asset handle, visibility and material overrides |
| `AnimationComponent` | Clip selection, playback state and runtime pose overrides |
| `RigidBodyComponent` | Physics body settings, colliders and constraints |

### Transform utilities

`ECS/TransformUtils.h` is the single place for Euler-degree rotation conversion,
hierarchy world transforms and local transform composition. Renderer, physics
and editor code all share these helpers.

### Scene

`Rune::Scene` wraps a `Registry` and manages root entities and hierarchy:

- `CreateEntity(name, parent)` creates an entity with name, transform and hierarchy components.
- `DestroyEntity` recursively destroys children and detaches from the parent.
- `SetParent` prevents cycles and reparents between roots and children.
- `SaveToFile` serializes live entities and their components.
- `LoadFromFile` validates and restores entities, parent links, transforms, cameras, lights and mesh components.
- `FindByName` looks up an entity by its `NameComponent`.

---

## Integration Points

| Subsystem | ECS Interaction |
|-----------|-----------------|
| Renderer | Future mesh, transform and camera components |
| Editor | Scene Graph tree, selection and Inspector component editing |
| Input | Process input and modify components |
| Networking | Replicate authoritative components |

---

*Last updated: 2026-12-22*
