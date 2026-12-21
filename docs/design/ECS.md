# Entity Component System (ECS) Design

## Purpose

Design document for Rune Engine's entity-component system.

---

## Current State

- **Location:** `Core/Platform/Client/ECS/`
- **Module:** C++20 module (`VECS.cpp`, `VECS.h`)
- **Status:** Stub implementation, awaiting infrastructure

---

## Design Choices (TODO)

### Custom vs Library

**Decision needed:** Build custom ECS or integrate existing library?

| Option | Pros | Cons |
|--------|------|------|
| **Custom (current)** | Full control, learning opportunity | More work, potential bugs |
| **EnTT** | Mature, header-only, performant | Less control, dependency |
| **Flecs** | Feature-rich, scalable | Larger footprint |

### Component Design

- [ ] Store components in contiguous arrays (SoA)?
- [ ] Handle component dependencies?
- [ ] System execution order management?

---

## Integration Points (TODO)

| Subsystem | ECS Interaction |
|-----------|-----------------|
| Renderer | DrawComponent, TransformComponent |
| Input | Process input → modify components |
| Networking | Replicate authoritative components |

---

*Last updated: YYYY-MM-DD*
