# Architecture Overview

## Purpose

This document describes the high-level architecture of Rune Engine.

---

## System Diagram

```
┌─────────────────┐     ┌──────────────────┐
│   Client App    │────▶│  Vulkan Renderer │
└─────────────────┘     └──────────────────┘
        │                         │
        │ Layer Stack             │ Swapchain
        ▼                         ▼
┌─────────────────┐     ┌──────────────────┐
│   GUI (ImGui)   │     │   Asset Manager  │
└─────────────────┘     └──────────────────┘
```

---

## Core Components

| Component | File Location | Responsibility |
|-----------|---------------|----------------|
| Application | `Core/Source/Application.h` | Entry point, singleton pattern |
| Window | `Core/Platform/Client/Window.h` | GLFW surface, Vulkan instance |
| Layer | `Core/Source/Layer.h` | UI/Game logic abstraction |
| Renderer | `Core/Platform/Client/Renderer/` | Vulkan command submission |

---

## Design Decisions (TODO)

1. **Why headless server?** [Your answer here]
2. **Why multiple windows?** [Your answer here]
3. **Layer vs Scene management** [Your answer here]

---

*Last updated: YYYY-MM-DD*
