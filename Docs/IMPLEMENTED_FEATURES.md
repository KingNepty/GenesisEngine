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

- **Pipeline**: Asset handles, registry, loader, importer; **GENA** mesh/texture/animation/skeleton format readers, including standalone animation `.gena` generation from mesh imports and animation-only source scenes, per-action clip assets that can be referenced directly from animator blend trees, and standalone skeleton `.gena` outputs with descriptor dependency tagging for imported skeletal artifacts.
- **Animator source assets**: Source-only `.ganimator` assets classified as `Animator` for reusable controller references, with importer-side type detection and descriptor registration through the standard reimport path.
- **Animator source persistence**: Scene save flow now resolves linked animator controller source assets and writes authored animator graph/parameter payloads back to `.ganimator` files.
- **Catalog**: **Asset database** (project scan, persistent `Library/AssetDB.bin`); per-source **`.genasset`** sidecars with **`AssetDescriptor`** metadata (IDs, import settings, dependencies, hashes).
- **Authoring**: Import settings (including sidecar / extraction flags), mesh primitives.

## Platform

- Windowing, input, timers, threading, filesystem, file watcher.

## Renderer (Vulkan)

- **Core**: RHI abstraction, frame graph, swapchain (including present mode / VSync preference), synchronization.
- **Rendering path**: Deferred G-buffer + fullscreen lighting; production deferred path supports hybrid deferred MSAA where safe attachments use fixed-function resolve and packed normal/material metadata use a custom representative-sample resolve driven by multisampled depth, with explicit fallback to 1x when the resolve stage is unavailable (post AA via FXAA/TAA/SMAA); bindless resources; GPU-driven indexed indirect draws with fallbacks; runtime texture registration (RGBA8, mip generation).
- **Lighting & environment**: Multiple lights (directional + bounded point/spot), tiled light culling, skylight IBL (capture scene or cubemap, BRDF LUT).
- **Materials & animation**: Deferred G-buffer targets feeding a fullscreen **deferred lighting** pass (albedo/opacity, normals, metallic, roughness, emissive, explicit material-metadata target for alpha/material classification); **Lit / Unlit / Translucent** material types; **opaque / masked / transparent** alpha; **UV** repeat vs clamp, tiling, offset, and **scroll / rotation** animation; scalar roughness/metallic/specular and base color; first-step screen-space refraction for **Translucent** materials via an opaque HDR scene snapshot and a dedicated forward refraction shader with editor-exposed **Refraction IOR**/**Refraction Thickness** tuning; skeletal GPU skinning; multi-slot mesh materials.
- **Shadows & RT**: Ray-traced acceleration structures; **RT shadows** (default) with **software vs hardware RT** quality tiers, culling, alpha-tested hits, temporal/spatial denoise stack; optional **CSM + PCF raster path** for debug/compare (not the production default).
- **Post-processing**: SSAO, FXAA, TAA (jitter, reprojection, motion vectors), SMAA variants, distance fog, exposure (manual/auto), **bloom** (threshold/intensity), tone mapping, gamma, color grading; skybox (gradient/cubemap).
- **Editor integration**: Selection passes (ID buffer, outlines), bounds overlay, debug buffer views, particle shape visualizers (cone/sphere/box/cylinder/hemisphere), frame pacing / profiler hooks.

## Scene

- **World**: World, scene manager, transforms, cameras, lights (with RT shadow / skylight settings persistence).
- **Content**: Mesh, material, terrain heightmap data, terrain paint layers with explicit named weight-layer mapping and CPU/GPU terrain weightmaps, name, render settings, post-process settings; prefabs; **scene serialization** (versioned format including physics colliders, gameplay data, animator graph authoring payload, terrain heightmap blocks, and terrain paint weightmap blocks).
- **Procedural Grass v1**: Terrain-driven grass system using density maps, terrain layer masks, procedural tiles around the camera, cached instance buffers, and GPU instanced rendering. Brush paint/erase modifies density maps (not instances). Procedural generation uses tile coord + seed, terrain height/normal, density map, layer weights, regular grid candidates with jitter/offset/yaw randomization, radial cull/fade thinning, per-blade LOD distance filtering, per-LOD scale ranges, and triangle-aware terrain surface sampling that matches the rendered terrain mesh split. Includes optional `Grass Surface Offset`, chunk bounds padding, generation-radius margin, chunk unload hysteresis, and radial fade authoring controls. Terrain layer masks support per-entry Include/Exclude modes: Exclude entries hard-reject first, then Include entries use Any, All, or WeightedSum blending. Dirty visible tiles are generated on worker threads through `Genesis::JobSystem` and completed CPU results are applied/uploaded on the main thread with per-frame generation/upload budgets and stale-revision rejection. Dedicated renderer using `vkCmdDrawIndexed`. No permanent blade storage, no per-frame iteration of all grass, cull distance enforcement, dirty-only regeneration/upload. Editor UI exposes all grass type settings. Debug stats included.
- **Effects authoring**: First-pass **particle system component** authoring data with shape emitters (cone/sphere/box/cylinder/hemisphere), renderer modes (billboard/mesh), sprite material slot support, scene persistence, editor inspector controls/entity creation entry, selected-shape viewport visualizers, and basic in-world particle rendering in editor/runtime scene views.
- **Animation**: Skeletons, clips, animation player, skeletal pose; CPU animation system feeding GPU skinning, optional Animation Player standalone animation-asset clip source override with scene persistence, asset-backed animator motions that let compatible standalone clips participate in character blending, standalone skeleton assets that become the authoritative skeleton identity for imported skeletal content while embedded skeleton bytes remain a compatibility fallback, and inspector-side bind-pose restore when Animation Player is removed; header-only GLM helper for direct track sampling, hierarchy evaluation, and final skinning palette generation.
- **Animation graph foundation**: Generic node graph primitives (`NodeGraph`, `GraphNode`, `GraphPin`, `GraphLink`, graph asset/instance) are part of `Scene` and back animator graph authoring/runtime ownership; graph-space node layout (`position`/`size`) and pin owner identity (`nodeId`) are serialized with `.ganimator` NG v3 while older versions get deterministic fallback placement.
- **Animator graph runtime**: ECS `AnimatorSystem` resolves execution from graph-connected `StateGraphNode` roots (via `Output Pose` links) with legacy state-machine parity fallback, while keeping optional controller asset reference (`controllerAssetId`), parameter/condition transitions (including trigger consumption), compiled runtime graph/layer evaluation, and 1D/2D blend-tree clip selection (2D uses multi-sample weighted point aggregation collapsed to dominant dual-clip output) driving `AnimationPlayerComponent`; motion graphs can also resolve their `Output Pose` recursively through nested `StateGraphNode` instances with isolated per-node runtime state. Standalone animation asset references are resolved into the per-entity clip library before evaluation so multiple imported action clips can blend on one character. Shared `Scene::RefreshSkeletalAnimationBindings(...)` now runs in both editor and standalone runtime before simulation, resolves imported skeleton ownership from standalone skeleton asset dependencies, and prevents late render-path rebinding from overwriting animator state. `AnimationSystem` then applies optional layered per-bone masked override/additive composition. Runtime gameplay bridge also emits `Animator.StateEnter` / `Animator.StateExit` events for script/gameplay event consumers.
- **Animator authoring UI**: Unified **Animation System** editor panel with a fused workflow (no subpanel tabs): reusable node-based graph editor framework (infinite grid, pan/zoom, multi-node selection + drag, pin-link authoring, context-menu node creation, subgraph double-click navigation) plus explicit graph/details delimitation, directional transition arrows with click-to-edit details, collapsible state/transition/parameter detail sections for readability, runtime transition progress overlays, inline blend-tree authoring for legacy direct/1D/2D states, root-graph `Output Pose` authoring from direct clip / 1D / 2D graph nodes, state-machine states that open their own nested motion graphs with local `Output Pose` nodes, and motion-graph canvases that can now author nested `StateGraphNode` subgraphs via `Create State Graph`.

## Physics

- **Bodies & colliders**: ECS components; editor authoring, defaults on primitives, scene save/load, and `PhysicsBodyComponent` presentation interpolation authoring/persistence (`None`, `Interpolate`, `Extrapolate`) for smoothing fixed-step body motion in frame-rate camera/render updates.
- **Filtering**: 32-bit layer ownership + interaction masks for collision/query filtering; symmetric pair checks in simulation and mask-based query filtering in raycast/overlap/sweep.
- **Simulation**: Uniform-grid broadphase, narrowphase for box/sphere/capsule/plane-style contacts, fixed-step solver.
- **Queries**: Raycast, overlap sphere, sweep capsule.
- **Gameplay bridge**: Character controller system (including third-person camera-yaw-relative movement with non-strafing smooth rotate-to-move facing); vertical-slice hooks (interact, damage, zones, camera follow, auto-player bootstrap).

## Gameplay

- **World layer**: `GameplayWorld`, subsystem registry, `GameplaySystem` interface.
- **Input**: Action maps and runtime evaluation (pressed/held/released, axes, contexts, dead zones).
- **Events**: Double-buffered gameplay event queue (frame/fixed/deferred).
- **Tags & abilities**: Gameplay tags authored by human-readable names with registry-backed numeric IDs (fast runtime ID comparisons, name<->id lookup for debug/editor), stable scene persistence via tag-name serialization, tag sets on entities, and an **ability system** (activate/tick/end, events) with tag-gated activation; sample components (character controller bridge, camera follow, health, team, interactable, damage-on-contact, lifetime).

## Runtime

- Engine config/context, module manager, main loop.
- **Scripting**: Lua gameplay runtime with entity lifecycle callbacks, input/events/world-query bindings, multi-script-per-entity execution, per-script numeric public/private variable channels (`Script.Get/SetPublicNumber`, `Script.Get/SetPrivateNumber`) with module-table defaults (`Public`/`Private`), per-script public animator-asset variables (`PublicAnimators`) usable from Lua (`Animator.ApplyControllerFromPublic`), animator parameter bindings (`Animator.Set/GetFloat/Int/Bool`, `Animator.SetTrigger`), inspector-visible edit-time variable discovery, scene persistence of script variable state, and character-controller intent submission that keeps fixed-step collision and gravity authoritative.
- **Rendering prep**: Frustum culling (per submesh), render prep system, skeletal submission.
- **Camera & debug**: Fly camera, debug overlay (including RT shadow debug), Tracy CPU/GPU profiling integration.
- **Startup world safety**: startup scene camera backfill to guarantee camera entities have transform ownership when missing in loaded/default scenes.

## Editor

- **Terrain Auto Placement Layers**: Terrain Paint supports explicit Manual Paint and Auto Placement layer types. Auto Placement layers author Bottom/Middle/Top material slots from one height/slope/noise rule set, write into the shared effective terrain weights used by renderer and foliage, debounce slider rebuilds, and rebuild dirty regions for brush-sized sculpt/paint edits.
- **Application**: ImGui-based editor app, preferences (incl. VSync / uncapped FPS), **recent scenes** and **panel layout** persistence, native file dialogs, play mode with runtime world clone and gameplay startup; **per-scene editor camera** save/load (sidecar next to the `.gscene`); editor `Entity -> Camera` creation; play-mode camera activation fallback that auto-activates a scene camera when cameras exist but none is active; optional **scene snapshot** restore (`.editor_snapshot.gscene`) for recovery flows.
- **Editing**: Hierarchy, inspector (components, lights, skybox, mesh slots, colliders, abilities/tags, multi-slot script component with per-script public/private numeric variable views where public values are editable and private values are read-only, plus public animator-variable drag/drop slots for `.ganimator` assignment discovered outside play mode; particle-system basics; animator component controls including parameter editing and trigger arming), animation graph panel (pan/zoom state-node canvas, draggable nodes, context transition authoring, transition links/progress overlays, focused-state details, live parameter controls), animator state-machine panel (parameters/states/transitions), animator blend-tree panel (direct/1D/2D authoring + interactive blend-space canvases + runtime preview), terrain panel (segmented create/import flow when no terrain is selected; selected-terrain Build/Paint/Manage workflow with persistent brush state; Paint-tab brush parameters, selected material-layer editing, auto placement rules from height/slope/noise with manual paint merge modes, debug previews for auto/manual/final layer weights, scrollable paint-layer list, add-layer workflow, visibility/lock/remove controls, explicit per-layer weightmap/channel display, and fixed four-layer RGBA mapping; corner-origin terrain patches that align the gizmo with the terrain footprint corner; viewport terrain brush preview plus Terrain Paint v1 runtime blending (up to 4 layers with one RGBA weightmap texture, per-layer base-color material fallback, missing-weightmap fallback to layer 0, missing-layer skip); static terrain creation; flat or procedural Perlin/Simplex/Value noise base heightmap creation with terrain-local frequency and moderate natural defaults; Manage-tab noise heightmap regeneration controls; PNG/JPG/BMP/TGA heightmap import with bilinear resize plus flip/invert/normalize/scale/offset settings; PNG heightmap export from selected terrain data; signed heightmap-backed TerrainComponent initialization, shared CPU brush editing for sculpt/smooth/flatten/noise, auto-flatten from the stroke's sampled height or authored target height, signed noise modes for raise/lower/both, Build-tab dragging that applies brush falloff directly to heightmap samples, terrain scene persistence, chunked runtime terrain meshes, seam-expanded dirty-region chunk rebuilds with seam-safe generated normals/UVs, brush-dirty rebuild cursor prioritization for responsive sculpt feedback, chunk-budgeted `Auto Rebuild` plus manual `Rebuild Terrain` support, and Build-tab terrain interaction with cursor raycasts, world-to-sample conversion, live brush preview rings aligned to terrain normals, and optional chunk-bounds / hit-point / surface-normal debug overlays), asset browser (default icons + texture thumbnails + cached material sphere previews + folder/file drag-move targets in tree/list/grid + Ctrl multi-selection with bulk delete/duplicate/drag-move + scene-file double-click open + persisted thumbnail size + canonicalized Show in Explorer path handling), console, viewport (picking, box select, submesh proxies/gizmos, tool settings with pivot/space modes, grid toggle, snap toggle/increments, move/rotate/scale tool buttons, camera frustum debug overlay toggle with near/far planes + edge connectors, selected-camera forced frustum visibility in edit mode, simplified selected-camera frustum display, debug views including terrain wireframe and edged-faces topology modes), material editor (`.gmat` — top subpanels: Texture Maps/Settings/Custom; shading type, alpha, PBR scalars, UV animation, albedo/normal/emissive maps, wind controls), render/post-process panels (including bloom), profiler panel, import settings.
- **Animator editor workflow**: Asset Browser supports `Create -> Animator` and animator-source double-click opening of the fused Animation System panel; Animator component inspector now exposes an assignable/clearable Animator asset slot with drag-drop support.
- **Animator standalone asset editing**: Animation System can open `.ganimator` directly from Asset Browser into a standalone editing context (graph + parameters), save authoring changes back to source, and switch back to selected-entity animator editing on demand.
- **UX**: Undo/redo (including component commands), selection system, duplicate, entity naming, overlay stats.

## Tools

- **Genesis Importer**: Mesh import to GENA with materials/textures, submesh metadata, extraction folders and flags, standalone skeleton `.gena` outputs for skeletal sources, and per-action/aggregate animation extraction.

---

*This list reflects the codebase as documented in `FEATURE_LOCATIONS.md` and engine layout; it is not a release roadmap.*


