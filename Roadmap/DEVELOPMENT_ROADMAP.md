# Genesis Engine — Gameplay-Centric Development Roadmap

> Version: 3.0.0  
> Last Updated: 2026-05-25

---

## Baseline (Already Implemented, Preserved)

All completed systems remain in-place and are treated as a stable platform for further evolution.

| System | Status |
|---|---|
| Foundation, Core, Platform, Job System | ✅ Done |
| Vulkan Bootstrap, Pipeline, Bindless, Frame Graph | ✅ Done |
| ECS Core, Runtime/Main Loop | ✅ Done |
| Asset System, Scene System | ✅ Done |
| Primitives, RT Shadows, CSM, Editor Core | ✅ Done |
| Asset Browser, Import Pipeline, GENA Format | ✅ Done |
| Deferred G-Buffer + Fullscreen Lighting, MSAA, IBL/Skylight | ✅ Done |
| Post-Processing: SSAO, Bloom, FXAA, TAA, SMAA, Fog, Tone Mapping, Color Grading | ✅ Done |
| Skeletal Animation: clips, skeleton assets, GPU skinning, animation player | ✅ Done |
| Animator Graph Runtime: state machine, blend trees (1D/2D), transitions, trigger consumption | ✅ Done |
| Animator Authoring UI: fused Animation System panel, node graph editor, subgraph navigation | ✅ Done |
| Animator State-Enter/Exit events via gameplay event bridge | ✅ Done |
| Gameplay Framework: GameplayWorld, EventQueue, InputActionMap, Tags, Abilities | ✅ Done |
| Physics: broadphase, narrowphase, resolution, raycast/overlap/sweep queries | ✅ Done |
| Character Controller: capsule sweep/slide, ground probe, jump, third-person relative movement | ✅ Done |
| Play/Pause/Step, Editor/Runtime world split | ✅ Done |
| Lua Scripting: entity lifecycle, input/events/world-query, multi-script, public/private channels | ✅ Done |
| Visual Scripting (Flow Graph): event nodes, stateful nodes (Gate/Delay/Timer/Once/Do N), rotation/quaternion math | ✅ Done |
| Terrain: sculpt/paint/auto-placement, chunked meshes, weightmaps, terrain streaming prep | ✅ Done |
| Procedural Grass v1: terrain-driven density, GPU instanced, LOD, radial cull/fade | ✅ Done |
| Particle System: authoring stubs, shape emitters, viewport visualizers (simulation not yet implemented) | ⚠️ Partial |
| Materials: Lit/Unlit/Translucent, PBR scalars, UV animation, refraction, multi-slot | ✅ Done |
| Prefabs, Undo/Redo, Scene Serialization (versioned), Inspector, Hierarchy | ✅ Done |

**Current gaps:** audio, animation notify events, root motion, game UI, particle simulation, damage routing, navigation/AI, world streaming, save/load state, packaging.

---

## Architecture Direction (Applies to All New Phases)
- Implement phases in priority order. Do not skip steps within a phase.
- Keep ECS as source of truth; avoid object-side state duplication.
- Keep frame graph as renderer orchestration layer; gameplay systems only emit render-relevant data/components.
- Use job system for streaming, broadphase rebuilds, animation evaluation, and async scene chunk prep.
- Favor deterministic fixed-step simulation (`SimTick`) decoupled from variable render tick.
- Keep editor world and runtime world isolated with explicit data-copy/snapshot boundaries.

---

## Phase 1: Animation Completions + Audio *(Highest Impact, Lowest Risk)*

**Primary Outcome:** Character animation reacts to gameplay moments; audio gives the world presence. Both are required for a shippable feel regardless of game genre.

### 1.1 Animation Notify Events *(Small effort, very high return)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Clip-level notify tracks | Per-clip authored event list (`AnimationNotify`): normalized time offset, string event name, optional payload float. Stored alongside clip keyframe data. | Animation clip format |
| Notify emission at runtime | `AnimationSystem` samples the active clip range each tick and emits matching notifies as `AnimationNotifyEvent` on the gameplay event bus. Guard against duplicate emission within the same clip loop. | Animation Player, Event Bus |
| Animator graph routing | Route emitted notifies through the active `AnimatorComponent` entity so Lua scripts and ability systems can subscribe. | AnimatorSystem, Gameplay Event Bus |
| Editor authoring | Inspector row under Animation Player showing notify list; add/remove/rename entries with normalized time slider. | Editor Inspector |

### 1.2 Root Motion Extraction *(Medium effort, high character fidelity)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Root delta extraction | Per-tick: compute root joint world-delta (position + yaw) from the evaluated pose before applying to skeleton. Store as `RootMotionDelta` on `AnimationPlayerComponent`. | Animation Player, AnimationSystem |
| Character controller integration | `CharacterControllerSystem` reads `RootMotionDelta` and applies it as movement intent in the physics sweep step, respecting collision. Physics remains authoritative for ground/wall response. | Character Controller, Physics Queries |
| Root motion toggle | Per-animator authoring flag `applyRootMotion`; when off, root joint is kept at origin and motion is fully physics/script-driven (current behavior preserved as default). | AnimatorComponent, Inspector |
| Import-side root joint marking | Importer flag to designate which joint is the root motion joint; fall back to skeleton root if not specified. | Asset Importer, GENA format |

### 1.3 Audio System *(Medium effort, required for any shipped game)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Backend integration | Integrate `miniaudio` as the audio backend (vendored, single-header). Wrap in `Engine/Platform/Audio/` following existing platform module conventions. | Platform module |
| ECS components | `AudioSourceComponent` (clip asset ref, volume, pitch, spatial mode, loop, auto-play), `AudioListenerComponent` (entity that drives listener transform). | ECS, Asset |
| 3D spatialization | Listener/source position pulled from `TransformComponent` each tick; `miniaudio` spatial engine handles attenuation and panning. | Scene Transform |
| Asset format | `.gaudio` sidecar produced by importer for WAV/OGG/MP3 sources. Loader streams or fully-decodes depending on clip duration threshold. | Asset Loader, Importer |
| Gameplay event hooks | `AudioSystem` subscribes to gameplay events and maps event names to pre-authored sound cues (`Footstep`, `Explosion`, `UI.Click`) via a simple `AudioCueComponent`. | Gameplay Event Bus |
| Editor authoring | Inspector for `AudioSourceComponent`; play-in-editor preview button; asset browser import integration. | Editor Inspector |

**Phase 1 exit:** Animator-driven footstep/attack sounds fire at correct clip moments; characters move with root motion; audio sources play in 3D space.

---

## Phase 2: Gameplay Completions + Particle Simulation *(Medium effort, core feel)*

**Primary Outcome:** Combat/interaction loops feel complete; VFX are live and reactive to gameplay.

### 2.1 Damage and Faction Routing System *(Small effort — infrastructure exists)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Damage routing system | `DamageSystem` processes `DamageEvent`s: applies faction/team checks via `TeamComponent`, respects invulnerability windows on `HealthComponent`, emits `DeathEvent` when health reaches zero. | Event Bus, HealthComponent, TeamComponent |
| Invulnerability windows | `HealthComponent` gains `invulnerabilityTime` and `lastHitTime`; `DamageSystem` skips entities still in the window. | HealthComponent |
| Death events and cleanup | `DeathEvent` emitted on the event bus; subscribing gameplay systems handle despawn, ability cancellation, and animation state transitions. | Event Bus, Ability System |
| Inspector authoring | Expose invulnerability window, faction flags, and death behavior on `HealthComponent` and `TeamComponent`. | Editor Inspector |

### 2.2 Particle System Simulation *(Medium effort — authoring already exists)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| CPU particle simulation | Per-entity `ParticleSimulationSystem`: spawn particles per emitter rate, integrate velocity + gravity, age each particle and cull at end of lifetime. Fixed-sized per-entity pool (no heap per-tick). | ECS, ParticleSystemComponent |
| Renderer integration | Upload live particle data (position, color, size) to per-entity GPU buffer each frame; existing billboard/mesh renderer modes consume it. | Renderer, Frame Graph |
| Gameplay event trigger | `ParticleEmitterComponent` gains `autoPlay` flag and a Lua/event-bridge `Play()`/`Stop()` API for programmatic burst emission. | Event Bus, Lua bridge |
| Sub-emitters | Optional child emitter spawned on particle death (e.g., spark burst on impact). Single level of nesting only; no recursive sub-emitters. | ParticleSimulationSystem |

### 2.3 Prefab / Archetype Gameplay Templates *(Medium effort)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Prefab overrides for gameplay | Extend prefab instantiation to allow per-instance component value overrides (`HealthComponent.maxHealth`, `TeamComponent.teamId`). | Scene, Prefab system |
| Runtime prefab spawn API | Gameplay/Lua API `World.SpawnPrefab(assetId, position, rotation)` returning a spawned entity handle. | Asset System, Gameplay World |
| Editor prefab override authoring | Inspector shows override delta only (bold = overridden, normal = inherited from prefab). | Editor Inspector |

**Phase 2 exit:** Enemies can take damage and die with death VFX; particle bursts fire on gameplay events; prefabs can be spawned at runtime.

---

## Phase 3: Game UI + World Streaming *(Large effort, scope expansion)*

**Primary Outcome:** HUD/menus are possible without editor ImGui; levels can be larger than a single scene.

### 3.1 Game UI Stack *(Large effort, required for shipped games)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Retained-mode canvas | `UICanvas` component with a flat list of `UIElement` children (rect, anchor, pivot). Separate from editor ImGui; rendered via a dedicated UI render pass at end of frame. | Renderer (UI pass), ECS |
| Primitive elements | `UIImage` (texture slot, tint, alpha), `UIText` (font asset, size, color, alignment), `UIButton` (hover/pressed callbacks routed to event bus). | Asset System, Font rendering |
| Input routing | `UIInputSystem` consumes `InputActionMap` axes/button events and routes hover/click to the focused canvas element before gameplay. | Input Action Map |
| Lua bindings | `UI.SetText(elementId, text)`, `UI.SetVisible(elementId, bool)`, `UI.SetColor(elementId, r,g,b,a)` exposed to Lua scripts for HUD updates. | Lua bridge |
| Editor authoring | Hierarchy shows UI entities under a canvas root; inspector shows anchor/pivot/size/color per element; viewport overlay for canvas bounds. | Editor Inspector, Hierarchy |

### 3.2 World Streaming / Large World Support *(Large effort)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Region/chunk model | Partition world into `WorldChunkId` (grid or authored regions). Chunk metadata in lightweight streaming DB. | Scene System |
| Scene streaming | Stream chunk scenes in/out with dependency graph (`terrain`, `props`, `audio`). | Asset + Scene |
| Background asset streaming | IO jobs -> decode jobs -> GPU upload jobs -> main-thread finalize via job system. | Job System, Asset Loader |
| Distance-based activation | ECS activation states: `Loaded`, `Active`, `Simulating`, `Dormant`. Tick filters by state and camera/player proximity. | ECS Scheduler |
| Streaming-safe lifecycle events | `OnChunkLoaded`, `OnChunkActivated`, `OnChunkDeactivated`, `OnChunkUnloaded` events to prevent stale refs. | Event Bus |
| LOD integration | Mesh/material/animation LOD driven by distance and screen size tied to renderer resource residency. | Renderer + Asset |

### 3.3 Save / Load Runtime State *(Medium effort)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Runtime state serializer | Separate from scene serialization. Captures gameplay-relevant component deltas: entity transforms, health, inventory, flags. Keyed by stable entity GUID. | Scene, ECS |
| Save slots | Platform-side file slots with versioned save format. Save triggered by gameplay event or Lua API. | Platform, Gameplay |
| Load/restore | On load: apply saved deltas on top of the authored scene; skip entities that no longer exist (graceful forward compatibility). | Scene load pipeline |

**Phase 3 exit:** A game with HUD, multi-region level, and a save/load flow is shippable.

---

## Phase 4: AI / Navigation + Performance Hardening + Packaging *(Advanced)*

**Primary Outcome:** NPC behavior, production-scale performance, and a shippable build artifact.

### 4.1 AI / Navigation *(Large effort)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Navigation mesh baking | Offline navmesh generation from scene geometry (Recast or custom). Stored as `.gnavmesh` asset baked in editor. | Scene geometry, Asset System |
| Runtime path queries | `NavMesh.FindPath(start, end)` returning a waypoint list; async query via job system. | Physics Queries, Job System |
| Steering and path-following | `NavAgentComponent` drives `CharacterControllerComponent` intent toward next waypoint; arrival/seek/separation behaviors. | Character Controller |
| Behavior state | `BehaviorStateComponent` + blackboard-lite data component for AI decision-making (patrol/chase/attack state machine). | Gameplay Event Bus, Tags |
| Editor authoring | Navmesh bake button in terrain/scene panel; navmesh debug overlay in viewport. | Editor |

### 4.2 Simulation and Performance Hardening *(Medium effort)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Fixed-step budget control | Clamp catch-up steps; expose sim budget warnings in editor overlay. | Main Loop |
| Multi-threaded physics and animation jobs | Parallel broadphase updates, animation sampling batches, culling pre-pass. | Job System |
| Animation LOD | Distance-based evaluation tiers: full blend-tree at close range, direct clip at mid range, freeze pose at far range. | AnimatorSystem |

### 4.3 Shipping Path Foundation *(Medium effort)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Packaging + startup profile | Runtime-only executable profile (no editor code linked), startup map list, cook manifest that strips editor-only assets. | Build Pipeline, CMake |
| Cook pipeline | Asset cook step: strip source data, validate all asset references, produce deployment-ready asset DB. | Asset System |

### 4.4 Advanced Rendering Additions *(Lower priority — core path already strong)*

| Feature | Implementation Direction | Depends On |
|---|---|---|
| Screen-space reflections (SSR) | Frame-graph SSR pass after G-buffer resolve; quality tier fallback to IBL. | Renderer, Frame Graph |
| Water plane | Dedicated water material with normal animation, foam mask, shallow/deep color, SSR integration. | Renderer, Material System |
| Volumetric fog | Ray-march froxel volume each frame; integrate with directional and point lights. | Renderer, Frame Graph |

**Phase 4 exit:** NPCs navigate and react; the game ships as a standalone executable.

---

## Cross-System Dependencies (Critical Paths)

1. Animation Notify Events -> Audio Cue trigger -> Footstep/attack sounds tied to animation.
2. Root Motion -> Character Controller -> Physics authoritative movement with animation-driven displacement.
3. Damage Routing -> Death Events -> Particle burst VFX + animation state transitions.
4. Particle Simulation -> Renderer integration -> Live VFX on gameplay events.
5. Game UI -> Input routing -> HUD reacts to gameplay state via event bus.
6. Asset Streaming + Job System -> World Streaming -> LOD Activation -> Large level stability.
7. NavMesh + Steering -> CharacterController intent -> NPC movement.

---

## Recommended Data Structures and ECS Patterns

- **Animation notifies:** array of `(f32 normalizedTime, StringId eventName, f32 payload)` per clip; track last-emitted normalized time per player instance to avoid duplicate fires across loop boundaries.
- **Root motion delta:** `Vec3 positionDelta`, `f32 yawDelta` accumulated per tick in `AnimationPlayerComponent`; consumed and zeroed by `CharacterControllerSystem` each fixed step.
- **Audio source state:** packed `(AssetHandle clip, f32 volume, f32 pitch, u8 flags, u32 voiceHandle)` per component; `AudioSystem` syncs to `miniaudio` voice pool each tick.
- **Particle pool:** fixed `SmallVector<ParticleInstance, 256>` per emitter component; no heap allocation per-tick; dead particles compacted by swap-and-pop.
- **UI element tree:** flat `std::vector<UIElement>` under `UICanvas`; parent index stored inline; z-order is vector order; no scene entity per element (canvas is one entity).
- **Broadphase grid:** `HashMap<CellKey, SmallVector<Entity, N>>` with temporal coherence cache for moving bodies.
- **Streaming:** chunk residency table with atomic state transitions and ref-counted asset residency handles.
- **NavMesh queries:** async job returning a `PathResult` handle; caller polls generation ID to avoid stale reads.

---

## Milestone Exit Criteria

### M1 (End of Phase 1)
- Footstep/attack audio fires at the correct animation moment via notify events.
- Root-motion character moves through physics without floating or tunneling.
- `AudioSourceComponent` plays 3D spatialized sound in play mode.

### M2 (End of Phase 2)
- Enemies take damage, trigger death VFX particle burst, and despawn.
- Particle emitters simulate and render in play mode.
- Prefabs can be spawned at runtime from Lua with per-instance overrides.

### M3 (End of Phase 3)
- HUD text/image elements update from Lua during play mode.
- Multi-region level streams in/out without hitches.
- Save/load restores player state across sessions.

### M4 (End of Phase 4)
- NPCs navigate terrain using baked navmesh and react to player proximity.
- Game ships as a standalone runtime executable without editor code.
- Frame pacing stable under multi-region stress with animation LOD active.
- Runtime packaging path validated for standalone game build.

### M4 (Phase 4 Ongoing)
- Optional systems integrated based on product needs (scripting depth, audio richness, AI complexity, advanced rendering).

---

## Executive Summary

This roadmap keeps all completed rendering/editor infrastructure intact, then pivots execution order toward gameplay viability first, production scalability second. The first hard ship target is a small 3D game vertical slice by end of Phase 1, followed by animation/gameplay depth in Phase 2 and large-world stability in Phase 3.
