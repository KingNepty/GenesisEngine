# Genesis Engine Overview

Genesis is a Vulkan-first modular C++ game engine with both editor and runtime components.

## Project Identity

- Name: Genesis Engine
- Language: C++
- Graphics API: Vulkan-first
- Scope: editor + runtime
- Goal: modular game engine architecture with reusable engine systems and game code consuming public APIs only.

## Layered Architecture

Genesis follows strict layers:

```txt
foundation → core systems → high-level systems → editor → games
```

## Layer Meaning

### Foundation

Low-level utilities and shared primitives.

Examples:

- platform abstractions
- logging
- math helpers
- memory utilities
- basic containers

### Core Systems

Reusable engine infrastructure.

Examples:

- ECS
- renderer
- asset system
- job system
- resource management

### High-Level Systems

Gameplay-facing engine systems built on top of core systems.

Examples:

- scene system
- physics integration
- gameplay framework
- animation systems
- terrain systems

### Editor

Editor UI, tools, panels, inspectors, asset editing, and workflow features.

### Games

Game-specific code that consumes engine public APIs.
Game code must not patch or modify engine internals.

## Source of Truth Docs

Architectural or feature changes must update relevant documentation:

- `Docs/ARCHITECTURE.md`
- `Docs/FEATURE_LOCATIONS.md`
- `Docs/RT_SHADOWS_ARCHITECTURE.md`
- `Docs/IMPLEMENTED_FEATURES.md` if present

## Feature Placement Rule

- Engine features go in the appropriate `Engine/` module.
- Game-specific logic goes in `Editor/Games/...` or the relevant game layer.
- If unsure, choose the most reusable, lowest valid layer.
