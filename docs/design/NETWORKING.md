# Networking Design - P2P

## Purpose

This document outlines the networking architecture for Rune Engine, starting with P2P connectivity using GameNetworkingSockets.

---

## Current State

- **Library:** `Vendor/GameNetworkingSockets/`
- **Server code:** `Core/Platform/Server/Application-Server.h` (stub)
- **Build file:** `Build-Basic-Server.lua` (separate workspace)

---

## Goals (TODO - Fill in your plans)

### P2P Architecture

- [ ] Direct host connectivity or relay-based?
- [ ] NAT traversal strategy (STUN/TURN)?
- [ ] Authority model: lockstep, client-authoritative, server-authoritative?
- [ ] State synchronization approach?

### Future Expansion

- [ ] Dedicated servers?
- [ ] Matchmaking service?
- [ ] Voice chat integration?

---

## Integration Points (TODO)

| Component | Networking Hook |
|-----------|-----------------|
| Application | Connection state management |
| ECS | Replicated entities/components |
| Layer | Lobby/UI overlay |

---

*Last updated: YYYY-MM-DD*
