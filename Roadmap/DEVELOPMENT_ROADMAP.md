# Genesis Engine — Gameplay-Centric Development Roadmap

> Version: 2.0.0  
> Last Updated: 2026-03-20

---

## Baseline (Already Implemented, Preserved)

All completed systems remain in-place and are now treated as a stable platform for gameplay-first evolution.

| Legacy Phase | System | Status |
|---|---|---|
| 0-5 | Foundation, Core, Platform, Job System | ✅ Done |
| 6-9 | Vulkan Bootstrap, Pipeline, Bindless, Frame Graph | ✅ Done |
| 10-11 | ECS Core, Runtime/Main Loop | ✅ Done |
| 12-13 | Asset System, Scene System | ✅ Done |
| 14-16 | Primitives, Shadows, Editor Core | ✅ Done |
| 18 | Asset Browser + Hot Reload | ✅ Done |

Current gaps to close for shippable gameplay loop: gameplay framework, gameplay-oriented physics, animation runtime, runtime/editor world split maturity, and world streaming.

---

## Architecture Direction (Applies to All New Phases)
- Make each phases IN ORDER. DO NOT SKIP any steps.
- Keep ECS as source of truth; avoid object-side state duplication.
- Keep frame graph as renderer orchestration layer; gameplay systems only emit render-relevant data/components.
- Use job system for streaming, broadphase rebuilds, animation evaluation, and async scene chunk prep.
- Favor deterministic fixed-step simulation (`SimTick`) decoupled from variable render tick.
- Keep editor world and runtime world isolated with explicit data-copy/snapshot boundaries.

---

## Phase 1: Immediate (Make It Playable)

**Primary Outcome:** a small third-person or first-person prototype is playable in editor (Play/Pause/Step), with character movement, interaction, and basic win/lose gameplay state.

### 1.1 Gameplay Framework (on top of ECS)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Gameplay module split | ✅ Done - added `Engine/Gameplay/` with `GameplayWorld`, `GameplaySystem`, and `GameplaySubsystemRegistry` layered above ECS world/scheduler. | ECS Core, Runtime |
| Input Action Mapping | ✅ Done - added `InputActionMap` definitions + runtime evaluator with contexts, dead zones, and `Pressed/Held/Released` + axis values. | Platform Input, Asset System |
| ECS-friendly event/message bus | ✅ Done - added per-world double-buffered `EventQueue` for frame/fixed/deferred channels with typed `StringId` events. | Core Containers, ECS |
| Gameplay tags | ✅ Done - added compact `GameplayTag` + hierarchical `GameplayTagRegistry` with parent-child checks (`Character.Player` style). | Core Types/Containers |
| Basic gameplay components | ✅ Done - added `CharacterControllerComponent`, `HealthComponent`, `TeamComponent`, `InteractableComponent`, `DamageOnContactComponent`, `LifetimeComponent`. | Gameplay module |

### 1.2 Play Mode / Runtime Loop Maturity

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Play / Pause / Step | ✅ Done - explicit sim clock state machine implemented (`Stopped`, `Playing`, `Paused`, `Stepping`). | Editor Core, Runtime |
| Editor World vs Runtime World | ✅ Done - editor registry remains authoritative; runtime registry clone is created on Play, becomes active for simulation, and is discarded on Stop with editor world restored untouched. | Scene System, ECS |
| Runtime startup pipeline | ✅ Done - deterministic play boot order added: clone registry -> configure gameplay world -> bind action map/context -> run `OnBeginPlay`. | Asset + Scene + Gameplay |

### 1.3 Gameplay-Oriented Physics (Minimum Viable)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Broadphase | ✅ Done - implemented uniform grid broadphase (`UniformGridBroadphase`) with per-tick candidate pair rebuild. | ECS, Job System |
| Narrowphase | ✅ Done - implemented primitive narrowphase contacts for AABB-AABB, sphere-sphere, capsule-AABB, capsule-capsule. | Math, Physics Core |
| Resolution | ✅ Done - implemented kinematic/impulse-lite contact resolution with positional correction and velocity projection. | Narrowphase |
| Queries | ✅ Done - implemented `Raycast`, `OverlapSphere`, `SweepCapsule` with layer-mask and trigger filtering. | Broadphase + Narrowphase |
| Character controller | ✅ Done - implemented gameplay-driven capsule sweep/slide + ground probe + jump integration via `CharacterControllerSystem`. | Queries + Input Actions |

### 1.4 Playable Vertical Slice Unlock

- ✅ Done - runtime play bootstrap now ensures a player entity exists with `CharacterControllerComponent`, `CameraFollowComponent`, and `HealthComponent`.
- ✅ Done - runtime action map drives move/jump/interact (`Move.Forward`, `Move.Right`, `Jump`, `Interact`) in play mode.
- ✅ Done - gameplay contact/interaction path now emits `DamageEvent`, `EnterZoneEvent`, and `InteractEvent` through the gameplay event queue.
- ✅ Done - Pause/Step remains usable in editor play mode for deterministic gameplay debugging.

**Playable Game Unlock (Phase 1):** ✅ YES

---

## Phase 2: Core Gameplay Systems

**Primary Outcome:** gameplay authoring becomes scalable; animation and gameplay logic are production-usable for small games.

### 2.1 Animation Runtime

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Skeleton + joints | Runtime `Skeleton` asset: parent indices, inverse bind poses, joint names hashed to `StringId`. | Asset System |
| Clip format | Compressed clips: per-joint tracks, keyframe time arrays, optional curve compression. | Skeleton |
| Animator component | ✅ Done - `AnimatorComponent` now carries optional controller asset reference (`controllerAssetId`) alongside runtime graph instance state with inspector editing and scene persistence (`AR` suffix token). | ECS, Asset |
| State machine + blend tree (basic) | State nodes, transition conditions, blend by speed/direction; event notifies on state enter/exit. | Gameplay Event Bus |
| GPU skinning integration | Upload final joint matrices to SSBO; skinning in vertex/compute path integrated with existing bindless/descriptor model. | Renderer (Bindless), Frame Graph |

### 2.2 Gameplay Framework Expansion

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Ability/action execution layer | ✅ Done - added `AbilityComponent` + `GameplayTagSetComponent` data model and `AbilitySystem` runtime flow (`CanActivate`, `Activate`, `Tick`, `End`) emitting gameplay events with tag-gated activation. | Gameplay Tags, Event Bus |
| Prefab/archetype gameplay templates | Reusable entity templates with component overrides for rapid content iteration. | Scene + Asset |
| Damage/faction rules | Systems for damage routing, team checks, invulnerability windows, death events. | Event Bus, Tags |

### 2.3 Runtime Iteration / Hot Reload (Pragmatic)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Script-first hot reload | Start with Lua/Wren layer hot reload; C++ gameplay DLL hot reload optional and isolated behind ABI-safe boundary. | Runtime World Split |
| Safe reload points | Reload only at frame boundaries; invalidate script instances via generation IDs. | Main Loop |
| Stateful rebind | Preserve component data, rebuild behavior bindings on reload. | ECS + Scripting bridge |

**Playable Game Unlock (Phase 2):** ✅ Better feel and iteration speed; not first unlock, but first production-feasible gameplay stack.

---

## Phase 3: Scalability & Production Features

**Primary Outcome:** supports larger levels, streaming, and stable frame pacing for longer play sessions.

### 3.1 World Streaming / Large World Support

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Region/chunk model | Partition world into `WorldChunkId` (grid or authored regions). Chunk metadata in lightweight streaming DB. | Scene System |
| Scene streaming | Stream chunk scenes in/out with dependency graph (`terrain`, `props`, `AI`, `audio`). | Asset + Scene |
| Background asset streaming | Integrate with job system: IO jobs -> decode jobs -> GPU upload jobs -> main-thread finalize. | Job System, Asset Loader |
| Distance-based activation | ECS activation states: `Loaded`, `Active`, `Simulating`, `Dormant`. Tick filters by state and camera/player proximity. | ECS Scheduler |
| LOD integration | Mesh/material/animation LOD driven by distance and screen size; tie into renderer resource residency. | Renderer + Asset |

### 3.2 Simulation and Performance Hardening

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Fixed-step budget control | Clamp catch-up steps; expose sim budget warnings in editor overlay. | Main Loop |
| Multi-threaded physics and animation jobs | Parallel broadphase updates, animation sampling batches, culling pre-pass data prep. | Job System |
| Streaming-safe gameplay lifecycle | `OnChunkLoaded`, `OnChunkActivated`, `OnChunkDeactivated`, `OnChunkUnloaded` events to avoid invalid refs. | Event Bus |

### 3.3 Shipping Path Foundation

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Packaging + startup profile | Build runtime-only executable profile, startup map list, and cook manifest. | Build Pipeline |
| Save/load runtime state | Serialize gameplay state deltas separate from authored scene data. | Scene + Gameplay |

**Playable Game Unlock (Phase 3):** ✅ Scales from prototype to small/medium shipped levels.

---

## Phase 4: Advanced / Optional

**Primary Outcome:** extensibility and feature completeness for broader game genres.

### 4.1 Scripting Layer (Optional but High Value)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Lua or C#-like abstraction | Start with Lua (fast integration) or managed host bridge for C#-style API surface. | Gameplay Framework |
| ECS bridge | Expose safe component access wrappers, query iterators, event publish/subscribe API. | ECS + Event Bus |
| Editor tooling | Script inspector, live variable editing, reload diagnostics. | Editor Core |

### 4.2 Audio System (Optional, Recommended)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| 3D audio backend | `miniaudio` integration with listener/source ECS components. | Runtime |
| Streaming clips | Stream large clips via asset loader background IO. | Asset Streaming |
| Gameplay hooks | Trigger audio via gameplay events/tags (`Footstep`, `Explosion`, `UI.Click`). | Event Bus |

### 4.3 AI / Navigation (Optional)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Navigation mesh + queries | Offline navmesh generation + runtime path query API. | Scene + Physics Queries |
| Steering/movement layer | Path-following, simple obstacle avoidance, arrival/seek behaviors. | Character Controller |
| ECS AI components | `NavAgentComponent`, `BehaviorStateComponent`, blackboard-lite data component. | ECS + Gameplay |

### 4.4 Advanced Rendering and Environment (from legacy backlog)

| Feature | Implementation Direction | Depends On |
|---|---|---|
| SSAO/SSR/Bloom/Tonemap/AA | Keep as frame-graph post stack modules with quality tiers for scalability. | Renderer |
| Terrain/sky/fog/water | Integrate with chunk streaming and LOD residency. | World Streaming |
| Game UI stack | Game-facing UI separate from editor ImGui with input action routing. | Input Actions |

**Playable Game Unlock (Phase 4):** Not required for first shipped small 3D game; improves production scope and genre flexibility.

---

## Cross-System Dependencies (Critical Paths)

1. Input Action Mapping -> Character Controller -> Gameplay Events -> Playable Loop.
2. Runtime World Split -> Play/Pause/Step -> Deterministic Fixed Tick -> Reliable Debugging.
3. Physics Queries -> Character/AI/Game Interactions -> Animation State Changes.
4. Asset Streaming + Job System -> World Streaming -> LOD Activation -> Large Level Stability.
5. Animation Graph -> GPU Skinning -> Renderer Bindless/FrameGraph -> Character Visual Fidelity.

---

## Recommended Data Structures and ECS Patterns

- **Action map runtime state:** packed SoA arrays by action ID (`float value`, `u8 flags`, `u8 frameStampDelta`).
- **Event bus:** lock-free MPSC producers per worker, single consumer merge at sync points; double-buffered for deterministic frame boundaries.
- **Broadphase grid:** `HashMap<CellKey, SmallVector<Entity, N>>` with temporal coherence cache for moving bodies.
- **Physics contacts:** transient contact manifolds in frame allocator; persistent pair cache keyed by `(EntityA, EntityB)` generations.
- **Animation:** per-skeleton remap tables (`clipJointIndex -> skeletonJointIndex`) and SIMD-friendly transform arrays.
- **Streaming:** chunk residency table with atomic state transitions and ref-counted asset residency handles.

---

## Milestone Exit Criteria

### M1 (End of Phase 1)
- Editor Play/Pause/Step stable.
- One playable character, one objective loop, one fail state.
- Input actions and gameplay events replace direct raw input in gameplay code.

### M2 (End of Phase 2)
- Animator + blend tree driving gameplay character.
- Gameplay framework supports reusable abilities/components.
- Optional scripting hot reload path operational (script layer at minimum).

### M3 (End of Phase 3)
- Streamed multi-region level with stable frame pacing.
- Background asset streaming and LOD activation verified under stress.
- Runtime packaging path validated for standalone game build.

### M4 (Phase 4 Ongoing)
- Optional systems integrated based on product needs (scripting depth, audio richness, AI complexity, advanced rendering).

---

## Executive Summary

This roadmap keeps all completed rendering/editor infrastructure intact, then pivots execution order toward gameplay viability first, production scalability second. The first hard ship target is a small 3D game vertical slice by end of Phase 1, followed by animation/gameplay depth in Phase 2 and large-world stability in Phase 3.
