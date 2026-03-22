# Genesis Engine — Implemented Features

High-level snapshot of **what exists today** in the repository. For file-level mapping, see [FEATURE_LOCATIONS.md](FEATURE_LOCATIONS.md).

---

## Core & foundation

- **Containers & math**: Dynamic/fixed arrays, hash map, sparse set, ring buffer, spans; vectors, matrices, quaternions, AABB, frustum, plane, ray.
- **Memory & strings**: Multiple allocators (frame, linear, pool, stack, system); string, string view, string ID; logging and assertions.
- **Types**: Result-style error handling, shared engine types.

## ECS & jobs

- **ECS**: Archetype storage, entities, registry, queries, command buffer, component metadata, systems, system scheduler.
- **Job system**: Work-stealing queues, worker threads, parallel-for, counters, job submission and dependencies.

## Assets

- **Pipeline**: Asset handles, registry, loader, importer; **GENA** mesh format (reader, submesh bounds/names, primitives).
- **Authoring**: Import settings (including sidecar / extraction flags), mesh primitives.

## Platform

- Windowing, input, timers, threading, filesystem, file watcher.

## Renderer (Vulkan)

- **Core**: RHI abstraction, frame graph, swapchain (including present mode / VSync preference), synchronization.
- **Rendering path**: Deferred G-buffer + fullscreen lighting; optional MSAA on G-buffer/depth; bindless resources; GPU-driven indexed indirect draws with fallbacks; runtime texture registration (RGBA8, mip generation).
- **Lighting & environment**: Multiple lights (directional + bounded point/spot), tiled light culling, skylight IBL (capture scene or cubemap, BRDF LUT).
- **Materials & animation**: PBR-style deferred path; skeletal GPU skinning; multi-slot mesh materials.
- **Shadows & RT**: Ray-traced acceleration structures; RT shadows with culling, alpha-tested hits, temporal/spatial denoise stack.
- **Post-processing**: SSAO, FXAA, TAA (jitter, reprojection, motion vectors), SMAA variants, distance fog, exposure (manual/auto), tone mapping, gamma, color grading; skybox (gradient/cubemap).
- **Editor integration**: Selection passes (ID buffer, outlines), bounds overlay, debug buffer views, frame pacing / profiler hooks.

## Scene

- **World**: World, scene manager, transforms, cameras, lights (with RT shadow / skylight settings persistence).
- **Content**: Mesh, material, name, render settings, post-process settings; prefabs; **scene serialization** (versioned format including physics colliders and gameplay data).
- **Animation**: Skeletons, clips, animation player, skeletal pose; CPU animation system feeding GPU skinning.

## Physics

- **Bodies & colliders**: ECS components; editor authoring, defaults on primitives, scene save/load.
- **Simulation**: Uniform-grid broadphase, narrowphase for box/sphere/capsule/plane-style contacts, fixed-step solver.
- **Queries**: Raycast, overlap sphere, sweep capsule.
- **Gameplay bridge**: Character controller system; vertical-slice hooks (interact, damage, zones, camera follow, auto-player bootstrap).

## Gameplay

- **World layer**: `GameplayWorld`, subsystem registry, `GameplaySystem` interface.
- **Input**: Action maps and runtime evaluation (pressed/held/released, axes, contexts, dead zones).
- **Events**: Double-buffered gameplay event queue (frame/fixed/deferred).
- **Tags & abilities**: Gameplay tags/registry; tag sets on entities; **ability system** (activate/tick/end, events); sample components (character controller bridge, camera follow, health, team, interactable, damage-on-contact, lifetime).

## Runtime

- Engine config/context, module manager, main loop.
- **Rendering prep**: Frustum culling (per submesh), render prep system, skeletal submission.
- **Camera & debug**: Fly camera, debug overlay (including RT shadow debug), Tracy CPU/GPU profiling integration.

## Editor

- **Application**: ImGui-based editor app, preferences (incl. VSync / uncapped FPS), recent scenes, native file dialogs, play mode with runtime world clone and gameplay startup.
- **Editing**: Hierarchy, inspector (components, lights, skybox, mesh slots, colliders, abilities/tags), asset browser, console, viewport (picking, box select, submesh proxies/gizmos), material editor (`.gmat`), render/post-process panels, profiler panel, import settings.
- **UX**: Undo/redo (including component commands), selection system, duplicate, entity naming, overlay stats.

## Tools

- **Genesis Importer**: Mesh import to GENA with materials/textures, submesh metadata, extraction folders and flags.

---

*This list reflects the codebase as documented in `FEATURE_LOCATIONS.md` and engine layout; it is not a release roadmap.*
