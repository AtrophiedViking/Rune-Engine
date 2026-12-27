# Networking

> **Status: planned / not implemented.** This document records the current repository state and the intended P2P design. Nothing described here is currently usable by projects, scripts or the editor.

## Current Repository State

What exists today:

- `Vendor/GameNetworkingSockets/` contains the GameNetworkingSockets license, README and public headers (`include/steam/*.h`); prebuilt binaries under `Vendor/GameNetworkingSockets/bin/` are gitignored and may be copied beside binaries by build scripts if present.
- `Core/Build-Core-Headless.lua` defines a static `Core-Headless` library built from `Core/Source/**` and `Core/Platform/Server/**` (reserved).
- `Server/Build-Server.lua` defines a `Server` console target that links `Core-Headless` and uses `defines { "HEADLESS" }`; it includes `Vendor/GameNetworkingSockets/include`.
- `Build-Basic-Server.lua` is a separate Premake workspace for `Core-Headless` + `Server`.
- `.github/workflows/build.yml` builds only the application workspace (`Basic-Application`), not the server workspace.

What does **not** exist:

- `Server/Source/Main.cpp` has no code/entry point.
- No `Core/Platform/Server` networking, transport, sessions, serialization or replication code is present or wired up.
- No client-side networking, UI, lobby, matchmaking, voice or relay code exists.
- No engine layer/script/gameplay API exposes network state or RPCs.
- The engine does not link or initialize GameNetworkingSockets at runtime; headers only are vendored/tracked.

The `Basic-Server` build is therefore scaffolding only and will not produce a functioning server until network code and an entry point are added.

## Intended Direction

The long-term goal is peer-to-peer multiplayer built on GameNetworkingSockets, with optional dedicated/relay infrastructure later. The following points are **open design questions**, not commitments:

### Transport and Connectivity

- Use GameNetworkingSockets reliable/unreliable messaging over UDP; provide authenticated encryption via its built-in crypto if enabled.
- P2P direct connections first; decide on NAT traversal (ICE/STUN/TURN or a custom rendezvous/relay) and signaling transport.
- Decide whether to ship GameNetworkingSockets binaries or build it from source (currently Windows DLL copying is conditional on vendored binaries existing).

### Authority and Synchronization

- Authority model: host-authoritative (listen server) vs peer-to-peer authoritative vs server-authoritative. Recommendation for gameplay correctness: host/server-authoritative simulation with client prediction/interpolation where needed.
- Tick/snapshot rate and serialization format for ECS state (entities, transforms, animation state, physics bodies/components, scripts/behaviors).
- Delta compression/baseline management; spawning and despawning entities; ownership/control transfer; interest management.
- Physics replication: replicate kinematic/authoritative dynamic transforms and/or inputs; avoid running divergent dynamic simulations unless deterministic.
- Scripting: authority for Lua/node-graph/C++ gameplay behaviors; RPC and synchronized variables are not designed yet.

### Lobby and Session Model

- Discovery (direct IP/port, invite codes, relay metadata) and lobby UI.
- Connection lifecycle: connect/authenticate, join scene, leave/disconnect, reconnect/timeouts.
- Server packaging: headless `Server` using `Core-Headless` plus shared ECS/assets/simulation without Vulkan/GLFW/ImGui.

### Security and Robustness

- Message validation and size limits; rate limiting; malformed packet handling.
- Trust boundaries: never trust client-authored authoritative state; validate asset/entity references; prevent script/bundle injection from remote peers.
- Use GameNetworkingSockets' identity/certificates if enabled; avoid unauthenticated raw application data.

### Future Expansion

- Dedicated servers and orchestration.
- Matchmaking service and relay fleet.
- Voice chat / VoIP integration.
- Replay/demo recording and deterministic lockstep (only if simulation determinism is made a requirement).

## Intended Integration Points

| Subsystem | Planned networking hook |
|-----------|-------------------------|
| Application / Window | Network service ownership, connection/state events, server headless loop |
| ECS / Scene | Replicated entity/component model, spawn/despawn, snapshot/delta serialization, authority metadata |
| Physics | Authoritative dynamic body poses / kinematic targets / input replication |
| Asset/Project | Networked assets must resolve through project manifests; no engine checkout dependency at runtime |
| Scripting / C++ gameplay | Network-aware APIs and RPC/state hooks (not designed yet) |
| Editor | Host/join controls, session diagnostics and network debug views (not designed yet) |

## Implementation Prerequisites

Before adding networking code:

1. Define the authority/tick/snapshot contract and which components are replicated.
2. Decide how GameNetworkingSockets is acquired and built on both platforms and how its runtime libraries ship.
3. Implement a headless server application loop using `Core-Headless` (renderer/ImGui/GLFW must remain excluded from headless builds).
4. Add automated or scripted integration tests for serialization and deterministic test scenarios; the repository currently has no test suite.
5. Update this document from *planned* to *current* only as features land, keeping unimplemented items clearly marked.

## Reference

- GameNetworkingSockets upstream: <https://github.com/ValveSoftware/GameNetworkingSockets>
- Vendored headers/license: `Vendor/GameNetworkingSockets/`

---

*Last updated: 2026-12-27*
